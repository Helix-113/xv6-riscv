// getprocstest: test the getprocs() system call.
//
// Creates children (three sleeping, one that exits at once and stays a
// zombie until we wait for it), then checks what getprocs() reports.

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

#define NCHILD 4
#define ST_SLEEPING 2 // enum procstate: SLEEPING
#define ST_RUNNING  4 // enum procstate: RUNNING
#define ST_ZOMBIE   5 // enum procstate: ZOMBIE

static struct pinfo procs[NPROC]; // static: too big for the user stack
static int failures;

static void
check(int ok, char *msg)
{
  printf("%s: %s\n", ok ? "PASS" : "FAIL", msg);
  if (!ok)
    failures++;
}

static struct pinfo *
find(int n, int pid)
{
  int i;

  for (i = 0; i < n; i++)
    if (procs[i].pid == pid)
      return &procs[i];
  return 0;
}

int
main(void)
{
  int kids[NCHILD];
  int me = getpid();
  int i, n, n2;
  struct pinfo *pi;

  for (i = 0; i < NCHILD; i++) {
    kids[i] = fork();
    if (kids[i] < 0) {
      printf("getprocstest: fork failed\n");
      exit(1);
    }
    if (kids[i] == 0) {
      if (i == NCHILD - 1)
        exit(0); // becomes a zombie: parent has not called wait yet
      pause(300); // sleeps ~30 s unless killed
      exit(0);
    }
  }

  pause(10); // let the children run and go to sleep / exit

  n = getprocs(procs, NPROC);
  printf("getprocs returned %d entries\n", n);
  check(n >= NCHILD + 2, "table has init, shell, us and our children");

  pi = find(n, 1);
  check(pi != 0 && pi->ppid == 0, "init has pid 1 and ppid 0");

  pi = find(n, me);
  check(pi != 0 && pi->state == ST_RUNNING, "we are RUNNING");

  for (i = 0; i < NCHILD; i++) {
    pi = find(n, kids[i]);
    printf("  child pid=%d ppid=%d state=%d\n", kids[i],
           pi ? pi->ppid : -1, pi ? pi->state : -1);
    check(pi != 0 && pi->ppid == me, "child has the right ppid");
    if (i == NCHILD - 1)
      check(pi != 0 && pi->state == ST_ZOMBIE, "exited child is ZOMBIE");
    else
      check(pi != 0 && pi->state == ST_SLEEPING, "sleeping child is SLEEPING");
  }

  // max smaller than the number of processes
  n2 = getprocs(procs, 2);
  check(n2 == 2, "max=2 returns exactly 2 entries");

  // max larger than the number of processes
  n2 = getprocs(procs, NPROC + 10);
  check(n2 == n, "max=NPROC+10 returns every process, no more");

  // invalid arguments
  check(getprocs(procs, 0) == -1, "max=0 returns -1");
  check(getprocs(procs, -5) == -1, "max=-5 returns -1");
  check(getprocs((struct pinfo *)0x10000000, 4) == -1,
        "pointer outside the process returns -1");
  check(getprocs((struct pinfo *)0, 4) == -1,
        "pointer to read-only text returns -1");

  for (i = 0; i < NCHILD - 1; i++)
    kill(kids[i]);
  for (i = 0; i < NCHILD; i++)
    wait(0);

  if (failures == 0)
    printf("getprocstest: ALL PASSED\n");
  else
    printf("getprocstest: %d FAILED\n", failures);
  exit(failures != 0);
}
