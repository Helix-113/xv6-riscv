#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "pinfo.h"
#include "sched.h"

struct cpu cpus[NCPU];

// defined in trap.c: timer ticks seen while myproc() == 0
extern uint64 idle_ticks;

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// ---------------------------------------------------------------------
// Scheduler support.  The scheduler is chosen when the kernel is built:
//   make clean; make qemu SCHEDULER=RR|MLFQ|CFS   (default RR = stock xv6)
// ---------------------------------------------------------------------

// Read the tick counter without tickslock.  wakeup() runs with tickslock
// held (from clockintr), so code reached from there must not take it
// again.  An aligned 4-byte load is atomic on RISC-V.
static uint
curticks(void)
{
  return __atomic_load_n(&ticks, __ATOMIC_RELAXED);
}

#if defined(SCHEDULER_MLFQ)
static int rr_last;                  // proc[] index last picked in queue 1
static struct spinlock lcg_lock;     // protects lcg_state
static uint64 lcg_state = LCG_SEED;
#elif defined(SCHEDULER_CFS)
// min_vruntime: smallest vruntime of the RUNNABLE and RUNNING processes,
// seen at the last timer tick; it never goes down.  vr_lock protects it.
// Lock order: p->lock, then vr_lock.  Nothing is taken while holding vr_lock.
static struct spinlock vr_lock;
static uint64 min_vruntime;

static uint64
cfs_min_vruntime(void)
{
  uint64 v;

  acquire(&vr_lock);
  v = min_vruntime;
  release(&vr_lock);
  return v;
}

static void
cfs_raise_min_vruntime(uint64 v)
{
  acquire(&vr_lock);
  if (v > min_vruntime)
    min_vruntime = v;
  release(&vr_lock);
}
#endif

// Called with p->lock held when p becomes RUNNABLE after it was created or
// after it slept (not when it is only preempted).
static void
sched_wake(struct proc *p)
{
#if defined(SCHEDULER_MLFQ)
  p->q_enter = curticks(); // it re-enters its queue now (FCFS order)
#elif defined(SCHEDULER_CFS)
  // A new or woken process must not start far behind the others, or it
  // would keep the CPU for a long time: vruntime = max(own, min_vruntime).
  uint64 mv = cfs_min_vruntime();

  if (p->vruntime < mv)
    p->vruntime = mv;
#else
  (void)p;
#endif
}

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if (pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int)(p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;

  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
#if defined(SCHEDULER_MLFQ)
  initlock(&lcg_lock, "lcg");
#elif defined(SCHEDULER_CFS)
  initlock(&vr_lock, "vruntime");
#endif
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
    p->state = UNUSED;
    p->kstack = KSTACK((int)(p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu *
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;

  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(void)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // scheduler fields: new processes start in the last MLFQ queue (FCFS).
  p->queue = QUEUE_FCFS;
  p->q_enter = curticks();
  p->wait = 0;
  p->qticks = 0;
  p->burst = DEFAULT_BURST;
  p->confidence = DEFAULT_CONF;
  p->nice = 0;
  p->weight = NICE0_WEIGHT;
  p->vruntime = 0;
  p->rticks = 0;
  p->nsw = 0;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if (p->pagetable == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if (mappages(pagetable, TRAPFRAME, PGSIZE, (uint64)(p->trapframe),
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  p->queue = QUEUE_RR; // init runs in the first MLFQ queue

  p->cwd = namei("/");

  p->state = RUNNABLE;

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if (n > 0) {
    if (sz + n > TRAPFRAME) {
      return -1;
    }
    if ((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if (n < 0) {
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid, nice, weight;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if ((np = allocproc()) == 0) {
    return -1;
  }

  // Copy user memory from parent to child.
  if (uvmcopy(p->pagetable, np->pagetable, p->sz) < 0) {
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for (i = 0; i < NOFILE; i++)
    if (p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  // init only forks the shell, so "child of init" = shell (also after
  // the shell is restarted).  It runs in the first MLFQ queue.
  if (p == initproc)
    np->queue = QUEUE_RR;

  pid = np->pid;

  release(&np->lock);

  // CFS: like Linux, a child inherits the nice value (and so the weight) of
  // its parent; allocproc() had set nice 0.  Its vruntime is NOT inherited:
  // sched_wake() below starts it at min_vruntime.  The parent's fields are
  // read under the parent's lock (setnice() may change them from another
  // CPU); never two p->locks at the same time.
  acquire(&p->lock);
  nice = p->nice;
  weight = p->weight;
  release(&p->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  np->nice = nice;
  np->weight = weight;
  np->state = RUNNABLE;
  sched_wake(np);
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for (pp = proc; pp < &proc[NPROC]; pp++) {
    if (pp->parent == p) {
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if (p == initproc)
    panic("init exiting");

  // Close all open files.
  for (int fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd]) {
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);

  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    // Scan through table looking for exited children.
    havekids = 0;
    for (pp = proc; pp < &proc[NPROC]; pp++) {
      if (pp->parent == p) {
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if (pp->state == ZOMBIE) {
          // Found one.
          pid = pp->pid;
          if (addr != 0 &&
              copyout(p->pagetable, p->sz, addr, (char *)&pp->xstate,
                      sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          pp->parent = 0;
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if (!havekids || killed(p)) {
      release(&wait_lock);
      return -1;
    }

    // Wait for a child to exit.
    sleep_prepare(p); //DOC: wait-sleep
    release(&wait_lock);
    sleep();
    acquire(&wait_lock);
  }
}

#if defined(SCHEDULER_MLFQ)
// ---------------------------------------------------------------------
// MLFQ: queue 1 = round robin, queue 2 = SJF with confidence,
//       queue 3 = FCFS.  Processes only move up (aging), never down.
//
// Locking rule used by every function below: at most ONE p->lock is held
// at a time while scanning the table.  A candidate is chosen without
// holding its lock, then locked and re-validated (still RUNNABLE, still
// in the same queue) before it is used.  If another CPU took it first,
// the scan is simply repeated.
// ---------------------------------------------------------------------

// Linear congruential generator, x' = (a*x + c) mod 2^31.
//  * c is odd and a-1 is divisible by 4 and m = 2^31 is a power of two,
//    so the Hull-Dobell theorem gives the full period 2^31.
//  * The low bits of a power-of-two-modulus LCG have short periods, so
//    the number 0..99 is taken from bits 16..30 (x >> 16), not x % 100.
//  * 64-bit arithmetic: a * x < 2^31 * 2^31 = 2^62, no overflow.
//  * lcg_lock makes it safe with several CPUs.
static int
lcg_rand100(void)
{
  uint64 x;

  acquire(&lcg_lock);
  lcg_state = lcg_next(lcg_state);
  x = lcg_state;
  release(&lcg_lock);
  return lcg_to100(x);
}

// Queue 1: round robin.  Start the scan after the process that was picked
// last, so every process gets its turn.  rr_last is only a hint: any value
// is valid, so it needs no lock.
static struct proc *
pick_rr(void)
{
  int start = (__atomic_load_n(&rr_last, __ATOMIC_RELAXED) + 1) % NPROC;
  int i, ok;
  struct proc *p;

  for (i = 0; i < NPROC; i++) {
    p = &proc[(start + i) % NPROC];
    acquire(&p->lock);
    ok = (p->state == RUNNABLE && p->queue == QUEUE_RR);
    release(&p->lock);
    if (ok)
      return p;
  }
  return 0;
}

// Queue 3: FCFS.  The process that entered the queue first (smallest
// q_enter, ties broken by smaller pid) runs.
static struct proc *
pick_fcfs(void)
{
  struct proc *p, *best = 0;
  uint best_enter = 0;
  int best_pid = 0;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->queue == QUEUE_FCFS) {
      if (best == 0 || p->q_enter < best_enter ||
          (p->q_enter == best_enter && p->pid < best_pid)) {
        best = p;
        best_enter = p->q_enter;
        best_pid = p->pid;
      }
    }
    release(&p->lock);
  }
  return best;
}

// Queue 2: SJF with confidence.  Look at the RUNNABLE processes in order
// of burst time (ties: smaller pid).  For each one draw a number 0..99;
// if it is <= the process's confidence, run it, otherwise go on to the
// next one.  The last one runs whatever the draw is.
struct sjf_cand {
  int burst;
  int pid;
  uchar idx;  // index in proc[]
  uchar conf; // confidence 0..100
};
_Static_assert(NPROC <= 255, "sjf_cand.idx is a uchar");

static struct proc *
pick_sjf(void)
{
  struct sjf_cand cand[NPROC]; // 12 bytes * 64: fits the 4 KB scheduler stack
  struct sjf_cand c;
  struct proc *p;
  int n = 0, i, j;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->queue == QUEUE_SJF) {
      c.burst = p->burst;
      c.pid = p->pid;
      c.idx = (uchar)(p - proc);
      c.conf = (uchar)p->confidence;
      // insertion sort by (burst, pid)
      for (j = n; j > 0; j--) {
        if (cand[j - 1].burst < c.burst ||
            (cand[j - 1].burst == c.burst && cand[j - 1].pid < c.pid))
          break;
        cand[j] = cand[j - 1];
      }
      cand[j] = c;
      n++;
    }
    release(&p->lock);
  }
  if (n == 0)
    return 0;
  for (i = 0; i < n - 1; i++) {
    if (lcg_rand100() <= cand[i].conf)
      return &proc[cand[i].idx];
  }
  return &proc[cand[n - 1].idx];
}

// Choose the next process: highest non-empty queue first.  Returns with
// p->lock held and p->state already RUNNING, or 0 if nothing is RUNNABLE.
static struct proc *
pick_next(void)
{
  struct proc *p;
  int q;

  for (q = QUEUE_RR; q <= QUEUE_FCFS; q++) {
    for (;;) {
      if (q == QUEUE_RR)
        p = pick_rr();
      else if (q == QUEUE_SJF)
        p = pick_sjf();
      else
        p = pick_fcfs();
      if (p == 0)
        break; // queue q is empty, try the next one

      acquire(&p->lock);
      if (p->state == RUNNABLE && p->queue == q) { // re-validate
        p->state = RUNNING;
        p->wait = 0;   // it got the CPU: waiting time restarts
        p->qticks = 0; // fresh time slice
        if (q == QUEUE_RR)
          __atomic_store_n(&rr_last, (int)(p - proc), __ATOMIC_RELAXED);
        return p;
      }
      release(&p->lock); // another CPU was faster: scan again
    }
  }
  return 0;
}

// Is some process in a queue with higher priority than q RUNNABLE?
static int
higher_runnable(int q)
{
  struct proc *p;
  int found = 0;

  for (p = proc; p < &proc[NPROC] && !found; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->queue < q)
      found = 1;
    release(&p->lock);
  }
  return found;
}

// Timer interrupt on THIS cpu, called from usertrap()/kerneltrap() with
// interrupts off and the interrupted process in myproc().  Counts the
// time slice and decides whether to give up the CPU.  Runs on every CPU.
void
sched_tick(void)
{
  struct proc *p = myproc();
  int q, qt, over = 0;

  if (p == 0)
    return;
  acquire(&p->lock);
  p->qticks++;
  p->rticks++;
  q = p->queue;
  qt = p->qticks;
  if (q == QUEUE_RR && qt >= RR_QUANTUM)
    over = 1;
  else if (q == QUEUE_SJF && qt >= SJF_QUANTUM)
    over = 1;
  // QUEUE_FCFS: the timer never takes the CPU away.
  release(&p->lock);

#ifdef SCHED_TRACE
  printk("[%u] cpu%d pid %d q%d slice-tick %d\n", curticks(), cpuid(), p->pid,
         q, qt);
#endif

  if (!over && MLFQ_PREEMPT && q > QUEUE_RR)
    over = higher_runnable(q);
  if (over)
    yield();
}

// Once per clock tick (hart 0 only, from clockintr): aging.  A RUNNABLE
// process that has waited AGING_TICKS ticks moves up one queue.  Waiting
// time counts only while RUNNABLE; it is reset when the process runs and
// when it is promoted.
void
sched_clock(void)
{
  struct proc *p;
  uint now = curticks();

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      p->wait++;
      if (p->wait >= AGING_TICKS && p->queue > QUEUE_RR) {
        p->queue--;
        p->wait = 0;
        p->q_enter = now; // new queue: FCFS arrival time is updated
        p->qticks = 0;
      }
    }
    release(&p->lock);
  }
}
#elif defined(SCHEDULER_CFS)
// ---------------------------------------------------------------------
// CFS (simplified).  Every process has a virtual run time vruntime that
// grows by  ticks_run * 1024 / weight  (times VRUNTIME_SCALE, so integer
// division does not lose the fraction).  The CPU always goes to the
// RUNNABLE process with the smallest vruntime.  A running process keeps
// the CPU for its time slice:
//     slice = max(CFS_MIN_GRAN, CFS_PERIOD * weight / sum of weights)
// where the sum is over all RUNNABLE and RUNNING processes.
// Same locking rule as MLFQ: only one p->lock is held at a time while
// scanning, and the chosen process is re-validated after locking it.
// ---------------------------------------------------------------------

// Choose the RUNNABLE process with the smallest vruntime (ties: smaller
// pid).  Returns with p->lock held and p->state already RUNNING, or 0 if
// nothing is RUNNABLE.
static struct proc *
pick_next(void)
{
  struct proc *p, *best;
  uint64 best_vr = 0;
  int best_pid = 0;

  for (;;) {
    best = 0;
    for (p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->state == RUNNABLE &&
          (best == 0 || p->vruntime < best_vr ||
           (p->vruntime == best_vr && p->pid < best_pid))) {
        best = p;
        best_vr = p->vruntime;
        best_pid = p->pid;
      }
      release(&p->lock);
    }
    if (best == 0)
      return 0;

    acquire(&best->lock);
    if (best->state == RUNNABLE) { // re-validate
      best->state = RUNNING;
      best->qticks = 0; // fresh time slice
      return best;
    }
    release(&best->lock); // another CPU was faster: scan again
  }
}

// Timer interrupt on THIS cpu (from usertrap()/kerneltrap(), interrupts
// off, interrupted process in myproc()).  Charges one tick to the running
// process and gives up the CPU when its time slice is used up.
void
sched_tick(void)
{
  struct proc *p = myproc();
  struct proc *q;
  uint64 total = 0, minv = 0;
  int any = 0, w, used, slice;

  if (p == 0)
    return;

  acquire(&p->lock);
  p->vruntime += vruntime_delta(1, p->weight);
  p->qticks++;
  p->rticks++;
  w = p->weight;
  used = p->qticks;
  release(&p->lock);

  // sum of weights and smallest vruntime of all RUNNABLE and RUNNING
  // processes (p itself is RUNNING, so total >= w)
  for (q = proc; q < &proc[NPROC]; q++) {
    acquire(&q->lock);
    if (q->state == RUNNABLE || q->state == RUNNING) {
      total += q->weight;
      if (!any || q->vruntime < minv) {
        minv = q->vruntime;
        any = 1;
      }
    }
    release(&q->lock);
  }
  cfs_raise_min_vruntime(minv);

  slice = cfs_slice(w, total);

#ifdef SCHED_TRACE
  printk("[%u] cpu%d pid %d vruntime %lu slice-tick %d/%d\n", curticks(),
         cpuid(), p->pid, p->vruntime, used, slice);
#endif

  if (used >= slice)
    yield();
}

void
sched_clock(void)
{
}
#else
// Round robin (stock xv6): give up the CPU at every timer tick.
void
sched_tick(void)
{
  struct proc *p = myproc();

  if (p == 0)
    return;
  acquire(&p->lock);
  p->rticks++;
  release(&p->lock);
  yield();
}

void
sched_clock(void)
{
}
#endif

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for (;;) {
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

#if defined(SCHEDULER_MLFQ) || defined(SCHEDULER_CFS)
    p = pick_next();
    if (p) {
      // p->lock is held and p->state is RUNNING (set by pick_next).
      p->nsw++;
      c->proc = p;
      swtch(&c->context, &p->context);

      // Don't re-enable interrupts on release.
      mycpu()->intena = 0;

      // Process is done running for now.
      // It should have changed its p->state before coming back.
      c->proc = 0;
      release(&p->lock);
    } else {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
    }
#else
    int found = 0;
    for (p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->state == RUNNABLE) {
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        p->nsw++;
        c->proc = p;
        swtch(&c->context, &p->context);

        // Don't re-enable interrupts on release.
        mycpu()->intena = 0;

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
    if (found == 0) {
      // nothing to run; stop running on this core until an interrupt.
      asm volatile("wfi");
    }
#endif
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if (!holding(&p->lock))
    panic("sched p->lock");
  if (mycpu()->noff != 1)
    panic("sched locks");
  if (p->state == RUNNING)
    panic("sched RUNNING");
  if (intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    first = 0;

    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){"/init", 0});
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Register current process as waiting for wakeups on chan.
void
sleep_prepare(void *chan)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (chan == 0)
    panic("sleep_prepare: zero chan");
  p->chan = chan;
  release(&p->lock);
}

// Put the thread to sleep.  Assumes sleep_prepare() was called before.
// If the channel registered by sleep_prepare() has been woken up in
// the meantime, do not go to sleep, and instead return immediately.
void
sleep(void)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (p->chan != 0) {
    p->state = SLEEPING;
    sched();
  }
  release(&p->lock);
}

// Wake up all processes sleeping on channel chan.
void
wakeup(void *chan)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->chan == chan) {
      // If the process is waiting for wakeups on this channel,
      // signal that the wakeup happened by clearing p->chan.
      p->chan = 0;

      // If this waiting process has gotten so far as to actually
      // go to sleep, also set it back to RUNNING.
      if (p->state == SLEEPING) {
        p->state = RUNNABLE;
        sched_wake(p);
      }
    }
    release(&p->lock);
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  if (pid == 0)
    return -1;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->pid == pid) {
      p->killed = 1;
      if (p->state == SLEEPING) {
        // Wake process from sleep().
        p->state = RUNNABLE;
        sched_wake(p);
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;

  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if (user_dst) {
    return copyout(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if (user_src) {
    return copyin(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove(dst, (char *)src, len);
    return 0;
  }
}

// number of struct pinfo entries copied to user space per copyout()
#define GETPROCS_CHUNK 8

// Copy information about at most max processes (all states except UNUSED)
// to the user buffer at addr.  Returns the number of entries written,
// or -1 if max <= 0 or the user buffer is bad.
int
kgetprocs(uint64 addr, int max)
{
  struct proc *p;
  struct proc *me = myproc();
  struct pinfo tmp[GETPROCS_CHUNK]; // small chunk: kernel stack is 1 page
  int n = 0;     // entries waiting in tmp
  int total = 0; // entries already copied to user space

  if (max <= 0)
    return -1;

  for (p = proc; p < &proc[NPROC] && total + n < max; p++) {
    // same order as kwait(): wait_lock first, then p->lock.
    acquire(&wait_lock);
    acquire(&p->lock);
    if (p->state != UNUSED) {
      struct pinfo *pi = &tmp[n++];
      memset(pi, 0, sizeof(*pi)); // do not leak stack bytes via padding
      pi->pid = p->pid;
      pi->ppid = p->parent ? p->parent->pid : 0;
      pi->state = p->state;
      pi->sz = p->sz;
      pi->rticks = p->rticks;
      pi->nsw = p->nsw;
      safestrcpy(pi->name, p->name, sizeof(pi->name));
#if defined(SCHEDULER_MLFQ)
      pi->sched = SCHED_MLFQ;
      pi->queue = p->queue;
      pi->wait = p->wait;
      pi->burst = p->burst;
      pi->confidence = p->confidence;
#elif defined(SCHEDULER_CFS)
      pi->sched = SCHED_CFS;
      pi->nice = p->nice;
      pi->vruntime = p->vruntime;
#else
      pi->sched = SCHED_RR;
#endif
    }
    release(&p->lock);
    release(&wait_lock);

    // copyout() may fault pages in, so no locks may be held here.
    if (n == GETPROCS_CHUNK) {
      if (copyout(me->pagetable, me->sz, addr + total * sizeof(struct pinfo),
                  (char *)tmp, n * sizeof(struct pinfo)) < 0)
        return -1;
      total += n;
      n = 0;
    }
  }

  if (n > 0) {
    if (copyout(me->pagetable, me->sz, addr + total * sizeof(struct pinfo),
                (char *)tmp, n * sizeof(struct pinfo)) < 0)
      return -1;
    total += n;
  }
  return total;
}

// Set the SJF burst time (> 0) and confidence (0..100) of process pid.
// Used by tests.  Returns 0 on success, -1 on bad arguments or unknown pid.
int
ksetsjf(int pid, int burst, int conf)
{
  struct proc *p;

  if (burst <= 0 || conf < 0 || conf > 100)
    return -1;
  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->pid == pid) {
      p->burst = burst;
      p->confidence = conf;
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

// Set the nice value (-20..19) of process pid and the weight that goes
// with it.  Returns 0 on success, -1 if nice is out of range or pid is
// unknown.  Only the weight used for FUTURE vruntime growth changes.
int
ksetnice(int pid, int nice)
{
  struct proc *p;

  if (nice < NICE_MIN || nice > NICE_MAX)
    return -1;
  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->pid == pid) {
      p->nice = nice;
      p->weight = nice_to_weight(nice);
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printk("%d %s %s", p->pid, state, p->name);
#if defined(SCHEDULER_MLFQ)
    printk(" q=%d wait=%d burst=%d conf=%d", p->queue, p->wait, p->burst,
           p->confidence);
#elif defined(SCHEDULER_CFS)
    printk(" nice=%d vruntime=%lu", p->nice, p->vruntime);
#endif
    printk(" rticks=%lu nsw=%lu", p->rticks, p->nsw);
    printk("\n");
  }
  // timer ticks that arrived while no process was running on a CPU
  // (they are counted in ticks but charged to nobody)
  printk("ticks=%u idle_ticks=%lu\n", ticks, idle_ticks);
}
