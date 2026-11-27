// cfstest: CFS fairness test.
//
// Three CPU-bound children with nice 0, 5 and 10 run until the same
// deadline (measured with uptime()) and count loop iterations.  With CFS
// the counts must be in proportion to the weights 1024 : 335 : 110, so
// nice 0 does about 3.06 times the work of nice 5.  Run the same test on
// the round robin kernel to compare: there the counts are about equal.
//
//   make clean; make qemu SCHEDULER=CFS CPUS=1     (then: cfstest)
//   make clean; make qemu SCHEDULER=RR  CPUS=1     (then: cfstest)
//
//   cfstest [ticks]                run for 'ticks' clock ticks (default 300)
//   cfstest ticks n0 n1 n2         use these nice values instead of 0 5 10
//                                  (cfstest 300 0 0 0: equal weights, expect equal shares)
//   cfstest api                    check the setnice() argument checks (fast)
//
// After the run the table also shows the kernel's own numbers, read by
// each child with getprocs() just before it exits: its vruntime and the
// ticks that vruntime means (vruntime * weight / 1024000).  With CFS the
// vruntimes of CPU-bound children end up about equal.

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

#define NCHILD 3

static int nices[NCHILD] = {0, 5, 10};
static int weights[NCHILD] = {1024, 335, 110}; // from the project text

// the weight table of the project text (nice -20 .. 19)
static int wtable[40] = {
  88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916,
  9548,  7620,  6100,  4904,  3906,  3121,  2501,  1991,  1586,  1277,
  1024,  820,   655,   526,   423,   335,   272,   215,   172,   137,
  110,   87,    70,    56,    45,    36,    29,    23,    18,    15,
};

struct result {
  int idx;
  int nice;
  long count;
  long vruntime; // from getprocs(), read just before exit
  int pid;
  int pad;
};

static struct pinfo procs[NPROC];

static int failures;

static void
check(int ok, char *msg)
{
  printf("%s: %s\n", ok ? "PASS" : "FAIL", msg);
  if (!ok)
    failures++;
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

// print a/b as a decimal number with two digits after the point
static void
print_ratio(long a, long b)
{
  long r;

  if (b <= 0) {
    printf("n/a");
    return;
  }
  r = a * 100 / b;
  printf("%ld.%d%d", r / 100, (int)((r / 10) % 10), (int)(r % 10));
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

static void
test_share(int ticks)
{
  int fds[2], i, k, deadline = uptime() + ticks;
  struct result r[NCHILD], x;
  long total = 0, exp, got;
  int wsum = 0;

  if (pipe(fds) < 0) {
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
      int j, np;

      if (setnice(getpid(), nices[i]) < 0) {
        printf("setnice failed\n");
        exit(1);
      }
      x.idx = i;
      x.nice = nices[i];
      x.pid = getpid();
      x.pad = 0;
      x.vruntime = -1;
      x.count = spin_until(deadline);
      np = getprocs(procs, NPROC);
      for (j = 0; j < np; j++)
        if (procs[j].pid == x.pid)
          x.vruntime = (long)procs[j].vruntime;
      write(fds[1], &x, sizeof(x));
      exit(0);
    }
  }
  close(fds[1]);
  for (k = 0; k < NCHILD; k++) {
    if (read(fds[0], &x, sizeof(x)) != sizeof(x)) {
      printf("short read from pipe\n");
      exit(1);
    }
    r[x.idx] = x;
  }
  for (i = 0; i < NCHILD; i++)
    wait(0);

  for (i = 0; i < NCHILD; i++) {
    total += r[i].count;
    wsum += weights[i];
  }
  printf("nice  weight  loops        share   expected share (by weight)\n");
  for (i = 0; i < NCHILD; i++) {
    printf("%d", r[i].nice);
    printf("%s", r[i].nice < 10 ? "     " : "    ");
    printf("%d     %ld     ", weights[i], r[i].count);
    print_ratio(r[i].count * 100, total);
    printf("%%   ");
    print_ratio((long)weights[i] * 100, wsum);
    printf("%%\n");
  }
  printf("loops(child 0) / loops(child 1) = ");
  print_ratio(r[0].count, r[1].count);
  printf("   (CFS expects about ");
  print_ratio((long)weights[0], (long)weights[1]);
  printf(", RR about 1.00)\n");
  printf("loops(child 0) / loops(child 2) = ");
  print_ratio(r[0].count, r[2].count);
  printf("   (CFS expects about ");
  print_ratio((long)weights[0], (long)weights[2]);
  printf(", RR about 1.00)\n");

  // what the kernel itself charged (CFS only: vruntime is 0 in other builds)
  printf("kernel view at the end of the run (getprocs):\n");
  printf("nice  vruntime   ticks charged (vruntime * weight / 1024000)\n");
  for (i = 0; i < NCHILD; i++)
    printf("%d     %ld     %ld\n", r[i].nice, r[i].vruntime,
           r[i].vruntime * weights[i] / 1024000);

  // within 20% of w0 / w1
  exp = (long)weights[0] * 100 / weights[1];
  got = r[1].count > 0 ? r[0].count * 100 / r[1].count : 0;
  if (r[1].count > 0 && got >= exp * 80 / 100 && got <= exp * 120 / 100)
    printf("RESULT: work is proportional to the weights (CFS behaviour)\n");
  else
    printf("RESULT: work is NOT proportional to the weights\n");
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
  test_share(argc > 1 ? atoi(argv[1]) : 300);
  exit(0);
}
