// mlfqtest: tests for the MLFQ scheduler.
//
// Build and run (CPUS=1: the expected output assumes one CPU):
//   make clean; make qemu SCHEDULER=MLFQ CPUS=1
//
//   mlfqtest init          initial queues and setsjf()           (fast)
//   mlfqtest fcfs          queue 3 is first come first served    (~10 s)
//   mlfqtest sjf [aging]   aging 3 -> 2 and SJF-with-confidence  (about 1.7 * aging ticks)
//   mlfqtest rr [ticks]    aging 3 -> 2 -> 1 and round robin     (about 2 * aging ticks);
//                          build with SCHED_TRACE=1 to see the pids rotate
//
// "aging" defaults to AGING_TICKS, which is the value the kernel was
// built with when everything is built by the same make command.
//
// MLFQ_PREEMPT is 0 by default: the timer never takes the CPU from a
// queue-3 process.  "init", "fcfs" and "sjf" also work with MLFQ_PREEMPT 1,
// because the "hog" processes stop by themselves a little after the aging
// promotion.  "rr" needs the default 0: with 1 the promoted workers would
// evict the hog as soon as they reach queue 2 and never reach queue 1.

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

#define NHOG  3 // children in the fcfs test; workers (plus a hog) in the rr test
#define NSUBJ 3 // SJF subjects (plus one FCFS hog)

#define FCFS_RUN 30 // ticks each child computes in the fcfs test

static struct pinfo procs[NPROC]; // too big for the 4 KB user stack
static int failures;

// What a child reports to its parent through a pipe.
struct rec {
  int id;
  int qstart; // queue when it first ran
  int qend;   // queue when it finished
  int burst;
  int conf;
  int tstart; // uptime() when it first ran
  int tend;   // uptime() when it finished
  long count; // loop iterations done
};

static void
check(int ok, char *msg)
{
  printf("%s: %s\n", ok ? "PASS" : "FAIL", msg);
  if (!ok)
    failures++;
}

// Take a fresh snapshot of the process table and look pid up in it.
// The result is only valid until the next call.
static struct pinfo *
getinfo(int pid)
{
  int i, n;

  n = getprocs(procs, NPROC);
  for (i = 0; i < n; i++)
    if (procs[i].pid == pid)
      return &procs[i];
  return 0;
}

static int
my_queue(void)
{
  struct pinfo *pi = getinfo(getpid());

  return pi ? pi->queue : -1;
}

// Busy loop until uptime() reaches deadline; returns the iterations done.
static long
spin_until(int deadline)
{
  volatile long count = 0;
  int j;

  while (uptime() < deadline)
    for (j = 0; j < 200; j++)
      count++;
  return count;
}

static void
test_init(void)
{
  int me = getpid();
  struct pinfo *pi;
  int ppid, kid;

  pi = getinfo(me);
  check(pi != 0 && pi->sched == SCHED_MLFQ,
        "kernel was built with SCHEDULER=MLFQ");
  if (pi == 0 || pi->sched != SCHED_MLFQ)
    return;
  check(pi->queue == QUEUE_FCFS, "a new process starts in queue 3");
  check(pi->burst == 2 && pi->confidence == 50,
        "defaults: burst time 2, confidence 50");

  ppid = pi->ppid;
  pi = getinfo(ppid);
  check(pi != 0 && strcmp(pi->name, "sh") == 0 && pi->queue == QUEUE_RR,
        "the shell (our parent) is in queue 1");
  pi = getinfo(1);
  check(pi != 0 && pi->queue == QUEUE_RR, "init (pid 1) is in queue 1");

  kid = fork();
  if (kid == 0) {
    pause(50);
    exit(0);
  }
  pi = getinfo(kid);
  check(pi != 0 && pi->queue == QUEUE_FCFS, "a forked child starts in queue 3");
  kill(kid);
  wait(0);

  check(setsjf(me, 7, 80) == 0, "setsjf(self, 7, 80) succeeds");
  pi = getinfo(me);
  check(pi != 0 && pi->burst == 7 && pi->confidence == 80,
        "getprocs shows burst 7 and confidence 80");
  check(setsjf(me, 0, 50) == -1, "burst time 0 is rejected");
  check(setsjf(me, 5, 101) == -1, "confidence 101 is rejected");
  check(setsjf(me, 5, -1) == -1, "confidence -1 is rejected");
  check(setsjf(99999, 5, 50) == -1, "unknown pid is rejected");
}

// Three children each compute for FCFS_RUN ticks.  In queue 3 nothing
// takes the CPU away from a running process, so their run intervals must
// follow each other without overlapping, in creation order.
static void
test_fcfs(void)
{
  int fds[2], i, k;
  struct rec r[NHOG], x;

  if (pipe(fds) < 0) {
    printf("pipe failed\n");
    exit(1);
  }
  for (i = 0; i < NHOG; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      x.id = i;
      x.qstart = my_queue();
      x.burst = x.conf = 0;
      x.tstart = uptime();
      x.count = spin_until(x.tstart + FCFS_RUN);
      x.tend = uptime();
      x.qend = my_queue();
      write(fds[1], &x, sizeof(x));
      exit(0);
    }
  }
  close(fds[1]);
  for (k = 0; k < NHOG; k++) {
    if (read(fds[0], &x, sizeof(x)) != sizeof(x)) {
      printf("short read from pipe\n");
      exit(1);
    }
    r[x.id] = x;
  }
  for (i = 0; i < NHOG; i++)
    wait(0);

  printf("child  queue  first-ran  finished\n");
  for (i = 0; i < NHOG; i++)
    printf("%d      %d      %d         %d\n", r[i].id, r[i].qstart, r[i].tstart,
           r[i].tend);
  for (i = 1; i < NHOG; i++)
    check(r[i].tstart >= r[i - 1].tend,
          "child started only after the previous child finished (no overlap)");
}

// One FCFS hog and NSUBJ SJF subjects with burst times 5, 10, 20 and
// confidence 80.  All are created in queue 3; the parent sets the SJF
// values before any child runs (it is itself in queue 3 and is not
// preempted).  The hog runs first and the others wait RUNNABLE.  After
// 'aging' ticks the subjects move to queue 2.  The hog stops 20 ticks
// later (so the test does not depend on MLFQ_PREEMPT), and the subjects
// share the CPU by the SJF-with-confidence rule until a common deadline.
//
// With confidence 80 the lottery picks the subjects with probability
// about 81%, 15% and 4% per decision, so the shares are about 75/20/4.
// The deadline is before 2 * aging, so nobody is promoted a second time.
static void
test_sjf(int aging)
{
  static int bursts[NSUBJ] = {5, 10, 20};
  int window;
  int fds[2], pid[NSUBJ + 1], i, k, start, hog_end, deadline;
  long total;
  struct rec r[NSUBJ + 1], x;
  struct pinfo *pi;

  if (aging < 100) {
    printf("mlfqtest sjf: aging must be at least 100 (try AGING_TICKS=100)\n");
    exit(1);
  }
  window = aging * 2 / 3;
  if (window > 300)
    window = 300;
  start = uptime();
  hog_end = start + aging + 20;
  deadline = hog_end + window;
  printf("aging=%d window=%d: this takes about %d seconds\n", aging, window,
         (aging + 20 + window) / 10);

  if (pipe(fds) < 0) {
    printf("pipe failed\n");
    exit(1);
  }
  for (i = 0; i <= NSUBJ; i++) {
    pid[i] = fork();
    if (pid[i] < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid[i] == 0) {
      x.id = i;
      pi = getinfo(getpid());
      x.qstart = pi ? pi->queue : -1;
      x.burst = pi ? pi->burst : -1;
      x.conf = pi ? pi->confidence : -1;
      x.tstart = uptime();
      x.count = spin_until(i == 0 ? hog_end : deadline);
      x.tend = uptime();
      x.qend = my_queue();
      write(fds[1], &x, sizeof(x));
      exit(0);
    }
    if (i > 0)
      setsjf(pid[i], bursts[i - 1], 80);
  }

  printf("just after fork (nobody has run yet):\n");
  for (i = 0; i <= NSUBJ; i++) {
    pi = getinfo(pid[i]);
    if (pi)
      printf("  child %d pid %d queue %d burst %d conf %d\n", i, pid[i],
             pi->queue, pi->burst, pi->confidence);
    check(pi != 0 && pi->queue == QUEUE_FCFS, "child created in queue 3");
  }

  close(fds[1]);
  for (k = 0; k <= NSUBJ; k++) {
    if (read(fds[0], &x, sizeof(x)) != sizeof(x)) {
      printf("short read from pipe\n");
      exit(1);
    }
    r[x.id] = x;
  }
  for (i = 0; i <= NSUBJ; i++)
    wait(0);

  total = r[1].count + r[2].count + r[3].count;
  printf("child  burst  conf  queue(first/last)  first-ran-after  loops\n");
  for (i = 0; i <= NSUBJ; i++)
    printf("%d      %d      %d    %d/%d                %d             %ld\n",
           r[i].id, r[i].burst, r[i].conf, r[i].qstart, r[i].qend,
           r[i].tstart - start, r[i].count);
  if (total > 0)
    for (i = 1; i <= NSUBJ; i++)
      printf("SJF share of child %d (burst %d): %ld%%\n", i, r[i].burst,
             r[i].count * 100 / total);

  check(r[0].qstart == QUEUE_FCFS, "the first child ran in queue 3 (FCFS)");
  for (i = 1; i <= NSUBJ; i++) {
    check(r[i].qstart == QUEUE_SJF,
          "subject was promoted from queue 3 to queue 2 before it first ran");
    check(r[i].tstart - start >= aging - 2,
          "subject did not run before it had waited 'aging' ticks");
  }
  // The subject with the shortest burst is chosen with probability 81% at
  // every decision, so it runs soon after the hog stops.  (The others may
  // wait longer: that is the lottery, so they are not checked.)
  check(r[1].tstart - start <= aging + 40,
        "the subject with the shortest burst ran soon after the hog stopped");
  check(r[1].count > r[2].count && r[2].count > r[3].count,
        "shorter burst time got more CPU (probabilistic, see the shares)");
}

// The round robin queue.  A hog and NHOG workers are created in queue 3.
// The hog keeps the CPU (nothing takes it away in queue 3) until just after
// the workers have been promoted twice, 3 -> 2 -> 1.  Then the workers
// run round robin in queue 1 until the deadline.  Build with
// AGING_TICKS=20 SCHED_TRACE=1 and read the kernel trace: the pids rotate
// every RR_QUANTUM ticks.
static void
test_rr(int dur)
{
  int aging = AGING_TICKS;
#if MLFQ_PREEMPT
  printf("mlfqtest rr: needs MLFQ_PREEMPT 0 (the default); rebuild without it\n");
  exit(1);
#endif
  int fds[2], i, k, start, hog_end, deadline;
  long min, max;
  struct rec r[NHOG + 1], x;

  start = uptime();
  hog_end = start + 2 * aging + 10;
  deadline = hog_end + dur;
  printf("aging=%d: this takes about %d seconds\n", aging,
         (2 * aging + 10 + dur) / 10);
  if (pipe(fds) < 0) {
    printf("pipe failed\n");
    exit(1);
  }
  for (i = 0; i <= NHOG; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      x.id = i;
      x.burst = x.conf = 0;
      x.qstart = my_queue();
      x.tstart = uptime();
      x.count = spin_until(i == 0 ? hog_end : deadline);
      x.tend = uptime();
      x.qend = my_queue();
      write(fds[1], &x, sizeof(x));
      exit(0);
    }
  }
  close(fds[1]);
  for (k = 0; k <= NHOG; k++) {
    if (read(fds[0], &x, sizeof(x)) != sizeof(x)) {
      printf("short read from pipe\n");
      exit(1);
    }
    r[x.id] = x;
  }
  for (i = 0; i <= NHOG; i++)
    wait(0);

  printf("RR_QUANTUM=%d.  child  queue(first/last)  first-ran-after  loops\n",
         RR_QUANTUM);
  for (i = 0; i <= NHOG; i++)
    printf("                %d      %d/%d                %d             %ld\n",
           r[i].id, r[i].qstart, r[i].qend, r[i].tstart - start, r[i].count);

  check(r[0].qstart == QUEUE_FCFS, "the hog ran in queue 3 (FCFS)");
  min = max = r[1].count;
  for (i = 1; i <= NHOG; i++) {
    check(r[i].qstart == QUEUE_RR,
          "worker was promoted 3 -> 2 -> 1 before it first ran");
    if (r[i].count < min)
      min = r[i].count;
    if (r[i].count > max)
      max = r[i].count;
  }
  check(min > 0 && max * 100 <= min * 140,
        "round robin: the workers got about the same CPU time");
}

static void
usage(void)
{
  printf("usage: mlfqtest init | fcfs | sjf [aging] | rr [ticks]\n");
  exit(1);
}

int
main(int argc, char *argv[])
{
  if (argc < 2)
    usage();
  if (strcmp(argv[1], "init") == 0)
    test_init();
  else if (strcmp(argv[1], "fcfs") == 0)
    test_fcfs();
  else if (strcmp(argv[1], "sjf") == 0)
    test_sjf(argc > 2 ? atoi(argv[2]) : AGING_TICKS);
  else if (strcmp(argv[1], "rr") == 0)
    test_rr(argc > 2 ? atoi(argv[2]) : 150);
  else
    usage();

  if (failures == 0)
    printf("mlfqtest: done, no failures\n");
  else
    printf("mlfqtest: %d FAILED\n", failures);
  exit(failures != 0);
}
