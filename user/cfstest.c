// cfstest: CFS fairness test (version 2).
//
// Three CPU-bound children with nice 0, 5 and 10 run for the same number of
// clock ticks.  With CFS the CPU time they get must be in proportion to their
// weights 1024 : 335 : 110 (nice 0 gets about 3.06 times the time of nice 5).
//
//   make clean; make qemu SCHEDULER=CFS CPUS=1     (then: cfstest)
//   make clean; make qemu SCHEDULER=RR  CPUS=1     (then: cfstest, shares ~ equal)
//   ./run-xv6.sh CFS                               (deterministic clock, see script)
//
//   cfstest [ticks]                measure for 'ticks' clock ticks (default 200)
//   cfstest ticks n0 n1 n2         use these nice values instead of 0 5 10
//                                  (cfstest 200 0 0 0: equal weights, equal shares)
//   cfstest api                    check the setnice() argument checks (fast)
//
// WHAT IS MEASURED (and what is not)
//   The verdict uses ONLY numbers that come from the kernel's own accounting
//   (getprocs): the timer ticks charged to each child while it was RUNNING
//   (rticks), its vruntime and how often it was switched in.  The number of
//   loop iterations is printed for information but is NOT used: it measures
//   how many instructions the emulated CPU executed per tick, and that
//   depends on how fast the host runs QEMU at that moment.  In a nested
//   VirtualBox -> Ubuntu -> QEMU setup it changed by a factor of 400 between
//   runs, which made the old loop-count test pass or fail at random.
//
// WHY A FAIR START
//   The children first set their nice value, report "ready" and go to sleep
//   on a pipe.  The parent then reads the clock, fixes ONE common deadline and
//   releases all of them with a single write.  Sleeping processes are not
//   charged any ticks, so the measured window starts at the same moment for
//   everybody, and the old problem (the first child forked starts earlier
//   than the last) disappears.
//
// WHY THE TOLERANCE
//   The kernel decides only at timer ticks and a time slice is at least
//   CFS_MIN_GRAN ticks, so every child can be up to about one slice away from
//   its ideal share.  tests/cfs_sim.py (and the kernel's own numbers) show a
//   worst case of about 3 ticks for windows of 100 ticks or more.  TOL below
//   allows 2 * CFS_MIN_GRAN = 4 ticks; this is a bound in TICKS, so it does
//   not get easier to pass when the window is longer.

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

#define NCHILD 3
#define TOL    (2 * CFS_MIN_GRAN) // allowed distance from the ideal, in ticks

static int nices[NCHILD] = {0, 5, 10};
static int weights[NCHILD] = {1024, 335, 110}; // from the project text

// the weight table of the project text (nice -20 .. 19)
static int wtable[40] = {
  88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916,
  9548,  7620,  6100,  4904,  3906,  3121,  2501,  1991,  1586,  1277,
  1024,  820,   655,   526,   423,   335,   272,   215,   172,   137,
  110,   87,    70,    56,    45,    36,    29,    23,    18,    15,
};

// What a child reports to the parent (all values are for the window).
struct result {
  int idx;
  int nice;
  int pid;
  int ok;        // 1 if the child found itself in getprocs()
  long loops;    // information only
  uint64 rticks; // ticks the kernel charged to the child in the window
  uint64 nsw;    // times the child was switched in during the window
  uint64 vr;     // vruntime at the end (absolute)
};

static struct pinfo procs[NPROC]; // too big for the 4 KB user stack
static int failures;

static void
check(int ok, char *msg)
{
  printf("%s: %s\n", ok ? "PASS" : "FAIL", msg);
  if (!ok)
    failures++;
}

// Look at our own entry in the process table.  Returns 0 on success.
static int
self_info(struct pinfo *out)
{
  int i, n, me = getpid();

  n = getprocs(procs, NPROC);
  for (i = 0; i < n; i++) {
    if (procs[i].pid == me) {
      *out = procs[i];
      return 0;
    }
  }
  return -1;
}

// Busy loop until uptime() reaches deadline; returns the iterations done.
// uptime() is a system call, so it is only asked once per 10000 iterations:
// the child spends its time in user mode, like a real CPU-bound process.
static long
spin_until(int deadline)
{
  volatile long count = 0;
  int j;

  while (uptime() < deadline)
    for (j = 0; j < 10000; j++)
      count++;
  return count;
}

// a/b with one decimal digit, e.g. 69.7 (a and b >= 0)
static void
print_pct(long a, long b)
{
  long r;

  if (b <= 0) {
    printf("n/a");
    return;
  }
  r = a * 1000 / b;
  printf("%ld.%d", r / 10, (int)(r % 10));
}

// printf() has no field widths: pad the number written by 'show' by hand.
static void
pad(long v, int width)
{
  int len = 1;
  long t;

  if (v < 0)
    len++;
  for (t = v < 0 ? -v : v; t >= 10; t /= 10)
    len++;
  printf("%ld", v);
  for (; len < width; len++)
    printf(" ");
}

// v100 = value * 100 (may be negative); prints it with one decimal: -1.5
static void
print_dec1(long v100)
{
  long a = v100 < 0 ? -v100 : v100;

  printf("%s%ld.%d", v100 < 0 ? "-" : "", a / 100, (int)((a / 10) % 10));
}

static long
labs_(long x)
{
  return x < 0 ? -x : x;
}

static void
test_api(void)
{
  int me = getpid();

  check(setnice(me, 5) == 0, "setnice(self, 5) succeeds");
  check(setnice(me, -20) == 0, "setnice(self, -20) succeeds");
  check(setnice(me, 19) == 0, "setnice(self, 19) succeeds");
  check(setnice(me, -21) == -1, "nice -21 is rejected");
  check(setnice(me, 20) == -1, "nice 20 is rejected");
  check(setnice(99999, 0) == -1, "unknown pid is rejected");
  check(setnice(me, 0) == 0, "setnice(self, 0) succeeds");
}

// vruntime may differ between CPU-bound processes by at most one time slice
// of the process whose slice is the longest in vruntime terms (+1 tick for
// the clock noise).  This is the CFS invariant "pick the smallest vruntime".
static long
vruntime_tolerance(void)
{
  long wsum = 0, worst = 0, s, v;
  int i;

  for (i = 0; i < NCHILD; i++)
    wsum += weights[i];
  for (i = 0; i < NCHILD; i++) {
    s = (long)CFS_PERIOD * weights[i] / wsum;
    if (s < CFS_MIN_GRAN)
      s = CFS_MIN_GRAN;
    v = (s + 1) * NICE0_WEIGHT * VRUNTIME_SCALE / weights[i];
    if (v > worst)
      worst = v;
  }
  return worst;
}

static void
child(int idx, int ready_w, int go_r, int res_w)
{
  struct pinfo a, b;
  struct result x;
  int deadline;

  if (setnice(getpid(), nices[idx]) < 0) {
    printf("setnice failed\n");
    exit(1);
  }
  memset(&x, 0, sizeof(x));
  x.idx = idx;
  x.nice = nices[idx];
  x.pid = getpid();
  if (self_info(&a) < 0)
    memset(&a, 0, sizeof(a));

  write(ready_w, "r", 1);
  // sleeps (and is charged nothing) until the parent writes the deadline
  if (read(go_r, &deadline, sizeof(deadline)) != sizeof(deadline))
    exit(1);

  x.loops = spin_until(deadline);

  x.ok = (self_info(&b) == 0);
  if (x.ok) {
    x.rticks = b.rticks - a.rticks;
    x.nsw = b.nsw - a.nsw;
    x.vr = b.vruntime;
  }
  write(res_w, &x, sizeof(x));
  exit(0);
}

static void
test_share(int ticks)
{
  int ready[2], go[2], res[2], i, k, deadline, cfs;
  struct result r[NCHILD], x;
  struct pinfo me;
  long total = 0, wsum = 0, exp100[NCHILD], err, vmin, vmax, vtol;
  int all_ok = 1;
  char c;

  if (pipe(ready) < 0 || pipe(go) < 0 || pipe(res) < 0) {
    printf("pipe failed\n");
    exit(1);
  }
  for (i = 0; i < NCHILD; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      close(ready[0]);
      close(go[1]);
      close(res[0]);
      child(i, ready[1], go[0], res[1]);
    }
  }
  close(ready[1]);
  close(go[0]);
  close(res[1]);

  // wait until every child has set its nice value and is waiting
  for (k = 0; k < NCHILD; k++) {
    if (read(ready[0], &c, 1) != 1) {
      printf("child died before it was ready\n");
      exit(1);
    }
  }
  // ONE deadline, ONE release for all of them
  deadline = uptime() + ticks;
  for (k = 0; k < NCHILD; k++)
    write(go[1], &deadline, sizeof(deadline));

  for (k = 0; k < NCHILD; k++) {
    if (read(res[0], &x, sizeof(x)) != sizeof(x)) {
      printf("short read from pipe\n");
      exit(1);
    }
    r[x.idx] = x;
  }
  for (i = 0; i < NCHILD; i++)
    wait(0);

  cfs = (self_info(&me) == 0 && me.sched == SCHED_CFS);

  for (i = 0; i < NCHILD; i++) {
    total += (long)r[i].rticks;
    wsum += weights[i];
    if (!r[i].ok)
      all_ok = 0;
  }
  for (i = 0; i < NCHILD; i++)
    exp100[i] = total * weights[i] * 100 / wsum; // ideal ticks * 100

  printf("window: %d ticks, kernel charged %ld ticks to the children\n", ticks,
         total);
  printf("nice weight ticks  share%%  ideal%%  ideal-ticks  error  vruntime"
         "   switches  loops(info)\n");
  for (i = 0; i < NCHILD; i++) {
    pad(r[i].nice, 6);
    pad(weights[i], 7);
    pad((long)r[i].rticks, 7);
    print_pct((long)r[i].rticks, total);
    printf("    ");
    print_pct(weights[i], wsum);
    printf("    ");
    print_dec1(exp100[i]);
    printf("        ");
    print_dec1((long)r[i].rticks * 100 - exp100[i]); // signed error
    printf("     ");
    pad((long)r[i].vr, 11);
    pad((long)r[i].nsw, 10);
    printf("%ld\n", r[i].loops);
  }
  printf("(loops are information only: their speed depends on the host)\n");
  if (ticks < 100)
    printf("note: windows shorter than 100 ticks are dominated by the "
           "minimum time slice;\n      use at least 100 ticks for a verdict "
           "you can defend.\n");

  if (!cfs) {
    printf("RESULT: this kernel is not built with SCHEDULER=CFS: the table "
           "above is for information only\n");
    return;
  }

  check(all_ok, "every child found itself in getprocs()");
  // work conservation: three CPU-bound children must receive every tick
  check(labs_(total - ticks) <= 3,
        "the children were charged all the ticks of the window (+-3)");
  if (labs_(total - ticks) > 3)
    printf("      -> %ld of %d ticks were charged to nobody: the timer ticks "
           "did not reach the children.\n"
           "         This is an environment (clock/VM) problem, not the "
           "scheduler.  Press Ctrl+P and read idle_ticks.\n",
           ticks - total, ticks);

  for (i = 0; i < NCHILD; i++) {
    err = labs_((long)r[i].rticks * 100 - exp100[i]);
    printf("      child nice %d: |ticks - ideal| = ", r[i].nice);
    print_dec1(err);
    printf(" (allowed %d)\n", TOL);
    check(err <= (long)TOL * 100, "CPU ticks are proportional to the weight");
  }

  vmin = vmax = (long)r[0].vr;
  for (i = 1; i < NCHILD; i++) {
    if ((long)r[i].vr < vmin)
      vmin = (long)r[i].vr;
    if ((long)r[i].vr > vmax)
      vmax = (long)r[i].vr;
  }
  vtol = vruntime_tolerance();
  printf("      vruntime spread = %ld (allowed %ld)\n", vmax - vmin, vtol);
  check(vmax - vmin <= vtol,
        "the vruntimes of CPU-bound children stay together (CFS invariant)");

  if (failures == 0)
    printf("RESULT: CFS gives CPU time in proportion to the weights\n");
  else
    printf("RESULT: %d check(s) FAILED\n", failures);
}

int
main(int argc, char *argv[])
{
  if (argc > 1 && strcmp(argv[1], "api") == 0) {
    test_api();
    if (failures == 0)
      printf("cfstest api: all passed\n");
    else
      printf("cfstest api: %d FAILED\n", failures);
    exit(failures != 0);
  }
  if (argc > 4) {
    int i;

    for (i = 0; i < NCHILD; i++) {
      nices[i] = atoi(argv[2 + i]);
      if (nices[i] < -20 || nices[i] > 19) {
        printf("cfstest: nice must be -20..19\n");
        exit(1);
      }
      weights[i] = wtable[nices[i] + 20];
    }
  }
  test_share(argc > 1 ? atoi(argv[1]) : 200);
  exit(failures != 0);
}
