// tickrate: how long does one clock tick take on this machine?
//
// Prints a line every 10 ticks. Start a stopwatch at the first line.
// If a tick is 0.1 s (the xv6 design), the lines come once per second.
// If they come every 5 or 10 seconds, ticks are slow on this VM: then every
// "about N seconds" in the test messages must be multiplied by that factor.
#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int i;

  printf("tickrate: start, tick counter = %d (a line every 10 ticks)\n",
         uptime());
  for (i = 1; i <= 6; i++) {
    pause(10);
    printf("tickrate: +%d ticks, tick counter = %d\n", i * 10, uptime());
  }
  exit(0);
}
