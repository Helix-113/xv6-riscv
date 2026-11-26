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

#endif
