#define NPROC       64                // maximum number of processes
#define NCPU        8                 // maximum number of CPUs
#define NOFILE      16                // open files per process
#define NFILE       100               // open files per system
#define NINODE      50                // maximum number of active i-nodes
#define NDEV        10                // maximum major device number
#define ROOTDEV     1                 // device number of file system root disk
#define MAXARG      32                // max exec arguments
#define MAXOPBLOCKS 10                // max # of blocks any FS op writes
#define LOGBLOCKS   (MAXOPBLOCKS * 3) // max data blocks in on-disk log
#define NBUF        (MAXOPBLOCKS * 3) // size of disk block cache
#define FSSIZE      2000              // size of file system in blocks
#define MAXPATH     128               // maximum file path name
#define USERSTACK   1                 // user stack pages

// ---- scheduler selection: make qemu SCHEDULER=RR|MLFQ|CFS ----
#if !defined(SCHEDULER_RR) && !defined(SCHEDULER_MLFQ) && !defined(SCHEDULER_CFS)
#define SCHEDULER_RR // default: stock xv6 round robin
#endif
#if defined(SCHEDULER_MLFQ) && defined(SCHEDULER_CFS)
#error "choose only one scheduler"
#endif

// ---- MLFQ scheduler (make qemu SCHEDULER=MLFQ) ----
#define QUEUE_RR      1   // highest priority: round robin
#define QUEUE_SJF     2   // middle: shortest job first (with confidence)
#define QUEUE_FCFS    3   // lowest: first come first served
#ifndef MLFQ_PREEMPT
#define MLFQ_PREEMPT  0   // 0: the timer never takes the CPU from a queue-3
                          //    (FCFS) process (the project text, section 3-4).
                          // 1: a RUNNABLE process in a higher queue preempts
                          //    it at the next timer tick (not in the text).
#endif
#define RR_QUANTUM    5   // queue 1 (round robin): time slice in ticks
#define SJF_QUANTUM   1   // queue 2 (SJF): a new decision is made every tick
#ifndef AGING_TICKS
#define AGING_TICKS   800 // ticks a RUNNABLE process waits before moving up
#endif
#define DEFAULT_BURST 2   // default "burst time" guess of a new process
#define DEFAULT_CONF  50  // default confidence (0..100) of that guess
// Linear congruential generator: x' = (LCG_A * x + LCG_C) mod 2^31
#define LCG_A         1103515245UL
#define LCG_C         12345UL
#define LCG_MASK      0x7fffffffUL // mod 2^31
#define LCG_SEED       2024UL       // fixed seed: runs are reproducible

// ---- CFS scheduler (make qemu SCHEDULER=CFS) ----
#define NICE_MIN       -20   // smallest nice value = most important
#define NICE_MAX       19
#define NICE0_WEIGHT   1024  // weight of nice 0
#define CFS_PERIOD     12    // scheduling period L, in ticks
#define CFS_MIN_GRAN   2     // smallest time slice, in ticks
#define VRUNTIME_SCALE 1000  // vruntime is kept multiplied by this (no floats)
