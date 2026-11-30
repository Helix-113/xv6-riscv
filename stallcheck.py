#!/usr/bin/env python3
# stallcheck: does THIS machine (the Ubuntu VM) freeze for a while?
#
# A busy loop reads the monotonic clock all the time. On a healthy machine the
# gap between two reads is microseconds. If the VM is frozen by its host (or
# starved), one gap is suddenly 0.5 s, 5 s or minutes. xv6 inside QEMU lives on
# this clock, so every freeze here shows up as lost clock ticks there.
#
#   python3 stallcheck.py 60        # run for 60 seconds (default 60)
#
# Run it twice: once with nothing else running, once while xv6 runs in QEMU
# in another terminal. Send both outputs.
import sys
import time

dur = float(sys.argv[1]) if len(sys.argv) > 1 else 60.0
t0 = last = time.monotonic()
stalls = 0
worst = 0.0
total_lost = 0.0
while True:
    now = time.monotonic()
    gap = now - last
    if gap > worst:
        worst = gap
    if gap > 0.2:
        stalls += 1
        total_lost += gap
        print("stall of %.2f s at +%.1f s" % (gap, now - t0), flush=True)
    last = now
    if now - t0 >= dur:
        break
print("done after %.0f s: %d stalls longer than 0.2 s, worst gap %.3f s, "
      "time lost %.1f s" % (now - t0, stalls, worst, total_lost))
