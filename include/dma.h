/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#ifndef DMA_H
#define DMA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

  /* One physically contiguous descriptor for the supplied engine. */
  struct dma_span
  {
    uint64_t source;
    uint64_t destination;
    uint64_t length;
  };

  struct dma_result
  {
    uint32_t pid;
    uint64_t source;
    uint64_t destination;
    uint64_t length;
    uint32_t bytes_transferred;
    unsigned int interrupts;
    uint64_t cpu_instructions;
    int status;
  };

  /* One channel, with one completion slot. Errors are negative errno values.
     Start/stop belong to the OS main thread. Bind RAM before starting. */
  int dma_start (void);
  int dma_start_with_notify (void (*notify) (void));
  void dma_shutdown (void);

  /* Kernel interface: addresses are RAM bus offsets, never VA or host
     pointers. Return immediately after accepting the request, or -EBUSY.
     Buffers must remain allocated until completion.  Length is measured in
     bytes and must be between 1 and UINT32_MAX. */
  int dma_submit (uint32_t pid, uint64_t source, uint64_t destination,
                  uint64_t length);
  /* Accept an array of disjoint bus spans from the MM. On success the
     worker owns the array until completion. On error the caller owns it. */
  int dma_submit_spans (uint32_t pid, struct dma_span *spans, size_t count);
  int dma_pid_busy (uint32_t pid);
  int dma_is_busy (void);
  void dma_record_cpu_instruction (void);

  /* Bottom-half completion handling: 1 = consumed, 0 = none, negative = error.
     Consuming the result acknowledges it and makes the channel available. */
  int dma_take_completion (struct dma_result *result);

  /* Called by the supplied model on the rising edge of ch_done. */
  void dma_done_callback (void);

#ifdef __cplusplus
}
#endif

#endif
