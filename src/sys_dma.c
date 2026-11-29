/* Kernel DMA entry: the user passes region IDs and a PID, never a PCB. */

#include "dma.h"
#include "libmem.h"
#include "syscall.h"
#include <errno.h>
#include <stdlib.h>

int
__sys_dma_memcpy (struct krnl_t *krnl, uint32_t pid, struct sc_regs *regs)
{
  struct dma_span *spans = NULL;
  size_t count;
  int status;

  if (krnl == NULL || regs == NULL)
    return -EINVAL;
  if (regs->a1 >= PAGING_MAX_SYMTBL_SZ || regs->a2 >= PAGING_MAX_SYMTBL_SZ
      || regs->a4 == 0 || regs->a4 > UINT32_MAX)
    return -EINVAL;
  if (krnl->dma_map_buffers == NULL)
    return -ENOSYS;

  /* Keep region/frame lifetime stable from translation through reservation.
     The allocator and page replacement must use this same MM lock. */
  pthread_mutex_lock (&mmvm_lock);
  status = krnl->dma_map_buffers (krnl, pid, (uint32_t) regs->a1,
                                  (uint32_t) regs->a2, regs->a3, regs->a4,
                                  &spans, &count);
  if (status == 0)
    status = dma_submit_spans (pid, spans, count);
  if (status != 0)
    free (spans);
  pthread_mutex_unlock (&mmvm_lock);
  return status;
}
