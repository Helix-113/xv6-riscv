#!/bin/bash
# run-xv6.sh: build xv6 for ONE cpu and run it in QEMU with a DETERMINISTIC
# virtual clock (-icount), so that a slow or frozen Ubuntu VM cannot change
# what xv6 sees.  Everything xv6 prints is also saved in run-SCHED.log.
#
#   ./run-xv6.sh CFS            # or MLFQ or RR
#   ./run-xv6.sh CFS 5          # 2nd argument: icount shift (default 5)
#   (leave QEMU with Ctrl+A, then X)
#
# Environment variables (all optional):
#   XV6_DIR=...     xv6 directory            (default: the directory of this script)
#   MAXSECS=900     kill QEMU after this many real seconds.  A runaway test can
#                   never keep the VM busy for more than this.  0 = no limit.
#   PIN=1           run QEMU on host CPU number 1 only (taskset) and with a low
#                   priority (nice 10), so the other CPUs of the VM stay free for
#                   the desktop.  Needs the `taskset` command (util-linux).
#   SLEEP=off|on    icount sleep mode (default off).  off: when xv6 is idle the
#                   virtual clock jumps ahead instead of waiting, so tests that
#                   sleep finish quickly, but QEMU uses 100% of one CPU even at
#                   the shell prompt.  on: QEMU sleeps when xv6 is idle.
#
# With -icount shift=N the virtual CPU runs one instruction per 2^N ns of
# VIRTUAL time, so 1 xv6 tick (0.1 s virtual) is 1e8 / 2^N instructions:
# shift=5 -> 3.1 million instructions per tick.  The number of instructions per
# tick is therefore the SAME in every run, whatever the host is doing; this is
# what makes "loops per tick" (and every scheduling decision) reproducible.
#
# The log is written by QEMU itself (chardev logfile), not by `script`, so
# the typed characters are not echoed twice and the file holds exactly what
# xv6 printed.
set -e
S=${1:-CFS}
SHIFT=${2:-5}
SLEEP=${SLEEP:-off}
MAXSECS=${MAXSECS:-900}
DIR=${XV6_DIR:-$(cd "$(dirname "$0")" && pwd)}
case "$S" in
  RR|MLFQ|CFS) ;;
  *) echo "usage: $0 RR|MLFQ|CFS [shift]"; exit 1 ;;
esac
case "$SLEEP" in
  on|off) ;;
  *) echo "SLEEP must be on or off"; exit 1 ;;
esac
cd "$DIR"
make clean > /dev/null            # make does not notice a changed SCHEDULER
make kernel/kernel fs.img SCHEDULER=$S CPUS=1 > /dev/null
LOG="run-$S.log"
: > "$LOG"

PREFIX=""
if [ "${PIN:-0}" != "0" ] && command -v taskset > /dev/null; then
  PREFIX="nice -n 10 taskset -c ${PIN}"
fi
LIMIT=""
if [ "$MAXSECS" != "0" ]; then
  LIMIT="timeout --foreground -s TERM -k 5 $MAXSECS"
fi

echo "running SCHEDULER=$S CPUS=1 icount shift=$SHIFT,sleep=$SLEEP"
echo "log: $DIR/$LOG   limit: ${MAXSECS}s   leave with Ctrl+A X"
# shellcheck disable=SC2086
$LIMIT $PREFIX qemu-system-riscv64 \
  -machine virt -bios none -kernel kernel/kernel -m 128M -smp 1 \
  -display none \
  -chardev stdio,id=con0,mux=on,logfile="$LOG" \
  -serial chardev:con0 -mon chardev=con0,mode=readline \
  -icount shift=$SHIFT,sleep=$SLEEP \
  -global virtio-mmio.force-legacy=false \
  -drive file=fs.img,if=none,format=raw,id=x0 \
  -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
