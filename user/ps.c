// ps: print the process table using the getprocs() system call.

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
  int n, i;

  n = getprocs(procs, NPROC);
  if (n < 0) {
    fprintf(2, "ps: getprocs failed\n");
    exit(1);
  }

  printf("PID   PPID  STATE     SIZE    NAME\n");
  for (i = 0; i < n; i++) {
    struct pinfo *pi = &procs[i];
    char *st = "???";

    if (pi->state >= 0 && pi->state < NSTATES)
      st = states[pi->state];
    padnum(pi->pid, 6);
    padnum(pi->ppid, 6);
    padstr(st, 10);
    padnum(pi->sz, 8);
    printf("%s\n", pi->name);
  }
  exit(0);
}
