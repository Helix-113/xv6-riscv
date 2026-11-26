#ifndef PINFO_H
#define PINFO_H

// Per-process information returned by the getprocs() system call.
// Shared by the kernel and by user programs (user programs include
// kernel/types.h before this file, so uint64 is already defined).
struct pinfo {
  int pid;
  int ppid;     // parent pid, 0 for init
  int state;    // value of enum procstate (see kernel/proc.h)
  uint64 sz;    // size of process memory in bytes
  char name[16];
  int sched;      // which scheduler the kernel was built with (SCHED_*)
  // MLFQ only (0 with the other schedulers)
  int queue;      // 1..3
  int wait;       // ticks waited while RUNNABLE
  int burst;      // SJF burst time guess
  int confidence; // SJF confidence 0..100
  // CFS only (0 with the other schedulers)
  int nice;       // -20..19
  uint64 vruntime;
};

#define SCHED_RR   0
#define SCHED_MLFQ 1
#define SCHED_CFS  2

#endif
