#ifndef SCHED_H
#define SCHED_H

// Pure helper functions for the schedulers: no locks, no global state.
// Keeping them here lets them be tested on a normal computer.
// Needs kernel/types.h and kernel/param.h to be included first.

// ---- MLFQ: linear congruential generator ----
// x' = (LCG_A * x + LCG_C) mod 2^31   (constants in param.h)
// 64-bit arithmetic: LCG_A * x < 2^31 * 2^31 = 2^62, so it cannot overflow.
static inline uint64
lcg_next(uint64 x)
{
  return (LCG_A * x + LCG_C) & LCG_MASK;
}

// Number 0..99 from bits 16..30 of the state.  The low bits of a
// power-of-two-modulus LCG have very short periods, so x % 100 directly
// would be a bad choice.
static inline int
lcg_to100(uint64 x)
{
  return (int)((x >> 16) % 100);
}

// ---- CFS ----

// Weight of a nice value (-20..19): the Linux table.  Each step changes
// the weight by about 25% (1.25x), nice 0 = 1024.
static inline int
nice_to_weight(int nice)
{
  static const int w[40] = {
    /* -20 */ 88761, 71755, 56483, 46273, 36291,
    /* -15 */ 29154, 23254, 18705, 14949, 11916,
    /* -10 */ 9548,  7620,  6100,  4904,  3906,
    /*  -5 */ 3121,  2501,  1991,  1586,  1277,
    /*   0 */ 1024,  820,   655,   526,   423,
    /*   5 */ 335,   272,   215,   172,   137,
    /*  10 */ 110,   87,    70,    56,    45,
    /*  15 */ 36,    29,    23,    18,    15,
  };

  if (nice < NICE_MIN)
    nice = NICE_MIN;
  if (nice > NICE_MAX)
    nice = NICE_MAX;
  return w[nice - NICE_MIN];
}

// vruntime growth for dt ticks of running with the given weight:
//   dt * 1024 / weight, multiplied by VRUNTIME_SCALE first so that the
//   integer division keeps three decimal digits.
static inline uint64
vruntime_delta(uint64 dt, int weight)
{
  return dt * NICE0_WEIGHT * VRUNTIME_SCALE / weight;
}

// Time slice in ticks: max(CFS_MIN_GRAN, CFS_PERIOD * weight / total),
// where total is the sum of the weights of all RUNNABLE and RUNNING
// processes.
static inline int
cfs_slice(int weight, uint64 total)
{
  uint64 s;

  if (total == 0)
    return CFS_MIN_GRAN;
  s = (uint64)CFS_PERIOD * weight / total;
  return s < CFS_MIN_GRAN ? CFS_MIN_GRAN : (int)s;
}

#endif
