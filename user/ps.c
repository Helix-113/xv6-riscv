// ps: print the process table using the getprocs() system call.
// With the MLFQ scheduler the queue, waiting time, burst time and
// confidence of every process are printed as well; with CFS the nice
// value and vruntime.

#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

// Must be in the same order as enum procstate in kernel/proc.h.
static char *states[] = {"UNUSED",   "USED",    "SLEEPING",
                         "RUNNABLE", "RUNNING", "ZOMBIE"};
#define NSTATES ((int)(sizeof(states) / sizeof(states[0])))

// 4 KB user stack is too small for NPROC * sizeof(struct pinfo), so the
// array lives in .bss.
static struct pinfo procs[NPROC];

// user printf() has no field widths, so pad columns by hand.
static void
padnum(uint64 v, int width)
{
  int len = 1;
  uint64 t;

  for (t = v; t >= 10; t /= 10)
    len++;
  printf("%lu", v);
  for (; len < width; len++)
    printf(" ");
}

// like padnum() for a number that may be negative (nice values)
static void
padint(int v, int width)
{
  int len = 0, t;

  printf("%d", v);
  if (v <= 0)
    len = 1;
  for (t = v; t != 0; t /= 10)
    len++;
  for (; len < width; len++)
    printf(" ");
}

static void
padstr(const char *s, int width)
{
  int len = (int)strlen(s);

  printf("%s", s);
  for (; len < width; len++)
    printf(" ");
}

int
main(void)
{
  int n, i, mlfq, cfs;

  n = getprocs(procs, NPROC);
  if (n < 0) {
    fprintf(2, "ps: getprocs failed\n");
    exit(1);
  }
  mlfq = (n > 0 && procs[0].sched == SCHED_MLFQ);
  cfs = (n > 0 && procs[0].sched == SCHED_CFS);

  printf("PID   PPID  STATE     SIZE    NAME");
  if (mlfq)
    printf("      QUEUE WAIT  BURST CONF");
  if (cfs)
    printf("      NICE  VRUNTIME");
  printf("\n");

  for (i = 0; i < n; i++) {
    struct pinfo *pi = &procs[i];
    char *st = "???";

    if (pi->state >= 0 && pi->state < NSTATES)
      st = states[pi->state];
    padnum(pi->pid, 6);
    padnum(pi->ppid, 6);
    padstr(st, 10);
    padnum(pi->sz, 8);
    if (mlfq) {
      padstr(pi->name, 10);
      padnum(pi->queue, 6);
      padnum(pi->wait, 6);
      padnum(pi->burst, 6);
      padnum(pi->confidence, 6);
      printf("\n");
    } else if (cfs) {
      padstr(pi->name, 10);
      padint(pi->nice, 6);
      printf("%lu\n", pi->vruntime);
    } else {
      printf("%s\n", pi->name);
    }
  }
  exit(0);
}
