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
//   cfstest [ticks]   run for 'ticks' clock ticks (default 300)
//   cfstest api       check the setnice() argument checks (fast)

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

#define NCHILD 3

static int nices[NCHILD] = {0, 5, 10};
static int weights[NCHILD] = {1024, 335, 110}; // from the project text

struct result {
  int nice;
  long count;
};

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
  long total = 0;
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
      if (setnice(getpid(), nices[i]) < 0) {
        printf("setnice failed\n");
        exit(1);
      }
      x.nice = nices[i];
      x.count = spin_until(deadline);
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
    for (i = 0; i < NCHILD; i++)
      if (nices[i] == x.nice)
        r[i] = x;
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
  printf("loops(nice 0) / loops(nice 5)  = ");
  print_ratio(r[0].count, r[1].count);
  printf("   (CFS expects about 3.06, RR about 1.00)\n");
  printf("loops(nice 0) / loops(nice 10) = ");
  print_ratio(r[0].count, r[2].count);
  printf("   (CFS expects about 9.31, RR about 1.00)\n");

  // within 20% of 1024/335 = 3.057
  if (r[1].count > 0 && r[0].count * 100 / r[1].count >= 245 &&
      r[0].count * 100 / r[1].count <= 367)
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
  test_share(argc > 1 ? atoi(argv[1]) : 300);
  exit(0);
}
