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
};

#endif
