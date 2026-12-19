// getcputicks(): ticks rise while the caller computes and stay flat while it sleeps.
#include "kernel/types.h"
#include "user/user.h"

static void
fail(char *what, int a, int b)
{
  printf("tickstest: FAIL %s: %d, %d\n", what, a, b);
  exit(1);
}

int
main(void)
{
  int start = getcputicks();
  int end = uptime() + 20;

  while (uptime() < end)
    ; // busy loop: the timer interrupts this process, so its count rises
  int busy = getcputicks();
  if (busy - start < 10)
    fail("busy loop did not add ticks", start, busy);

  pause(10); // asleep: no timer interrupt lands on this process
  int slept = getcputicks();
  if (slept - busy > 1)
    fail("sleep added ticks", busy, slept);

  printf("tickstest: OK (busy +%d, sleep +%d)\n", busy - start, slept - busy);
  exit(0);
}
