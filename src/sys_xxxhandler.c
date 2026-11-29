/* Example system call from section 1.6.3 of the CO2018 assignment. */

#include "syscall.h"
#include <inttypes.h>

int
__sys_xxxhandler (struct krnl_t *krnl, uint32_t pid, struct sc_regs *regs)
{
  (void) krnl;
  (void) pid;
  printf ("The first system call parameter %" PRIu64 "\n",
          (uint64_t) regs->a1);
  return 0;
}
