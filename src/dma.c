/* Asynchronous driver for the supplied CO2018 DMA model. */

#include "dma.h"
#include "dpi_rtl.h"
#include "sysbus.h"
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

enum channel_state
{
  DMA_IDLE,
  DMA_QUEUED,
  DMA_RUNNING,
  DMA_COMPLETE
};

/* channel_lock bảo vệ descriptor, trạng thái hoàn tất và vòng đời worker thread */
static pthread_mutex_t channel_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t channel_changed = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
static enum channel_state state = DMA_IDLE;
static struct dma_result request;
static struct dma_span *request_spans;
static size_t request_count;
static int started;
static int stopping;
static int ready;
static int init_status;
static void (*notify_completion) (void);

/* Khởi tạo mô phỏng Verilator DMA, xử lý request bất đồng bộ trong worker thread */
static void *
dma_worker (void *unused)
{
  int status;

  (void) unused;
  status = rtl_dma_init_simulation ();
  pthread_mutex_lock (&channel_lock);
  init_status = status;
  ready = 1;
  pthread_cond_broadcast (&channel_changed);
  if (status != 0)
    {
      pthread_mutex_unlock (&channel_lock);
      return NULL;
    }

  for (;;)
    {
      struct dma_result current;

      while (state != DMA_QUEUED && !stopping)
        pthread_cond_wait (&channel_changed, &channel_lock);
      if (state != DMA_QUEUED && stopping)
        break;

      current = request;
      state = DMA_RUNNING;
      pthread_mutex_unlock (&channel_lock);

      /* Only this thread constructs, clocks and destroys the Verilator model.
         Neither the channel mutex nor the RAM mutex spans the simulation. */
      status = 0;
      for (size_t i = 0; i < request_count; i++)
        {
          const struct dma_span *span = &request_spans[i];
          uint32_t bytes;

          sysbus_dma_select_span (i);
          status = dpi_rtl_dma_copy (span->source, span->destination,
                                     span->length);
          bytes = dpi_rtl_dma_bytes_transferred ();
          current.bytes_transferred += bytes;
          if (status != 0)
            break;
          if (bytes != span->length)
            {
              status = -EIO;
              break;
            }
        }

      pthread_mutex_lock (&channel_lock);
      current.interrupts = request.interrupts;
      current.cpu_instructions = request.cpu_instructions;
      if (status == 0
          && (current.interrupts != request_count
              || current.bytes_transferred != current.length))
        status = -EIO;
      current.status = status;
      sysbus_dma_release ();
      free (request_spans);
      request_spans = NULL;
      request_count = 0;
      request = current;
      state = DMA_COMPLETE;
      pthread_mutex_unlock (&channel_lock);
      if (notify_completion != NULL)
        notify_completion ();
      pthread_mutex_lock (&channel_lock);
    }

  pthread_mutex_unlock (&channel_lock);
  rtl_dma_cleanup_simulation ();
  return NULL;
}

int
dma_start (void)
{
  return dma_start_with_notify (NULL);
}

int
dma_start_with_notify (void (*notify) (void))
{
  int status;

  pthread_mutex_lock (&channel_lock);
  if (started || state != DMA_IDLE)
    {
      pthread_mutex_unlock (&channel_lock);
      return -EBUSY;
    }
  if (!memory_bank_is_available ())
    {
      pthread_mutex_unlock (&channel_lock);
      return -ENODEV;
    }
  stopping = 0;
  ready = 0;
  notify_completion = notify;
  status = pthread_create (&worker, NULL, dma_worker, NULL);
  if (status != 0)
    {
      pthread_mutex_unlock (&channel_lock);
      return -status;
    }
  started = 1;
  while (!ready)
    pthread_cond_wait (&channel_changed, &channel_lock);
  status = init_status;
  pthread_mutex_unlock (&channel_lock);
  if (status != 0)
    {
      pthread_join (worker, NULL);
      pthread_mutex_lock (&channel_lock);
      started = 0;
      pthread_mutex_unlock (&channel_lock);
    }
  return status;
}

int
dma_submit (uint32_t pid, uint64_t source, uint64_t destination,
            uint64_t length)
{
  struct dma_span *span;
  int status;

  if (length == 0 || length > UINT32_MAX)
    return -EINVAL;
  span = malloc (sizeof *span);
  if (span == NULL)
    return -ENOMEM;
  *span = (struct dma_span) { source, destination, length };
  status = dma_submit_spans (pid, span, 1);
  if (status != 0)
    free (span);
  return status;
}

int
dma_submit_spans (uint32_t pid, struct dma_span *spans, size_t count)
{
  uint64_t length = 0;
  int status;

  if (spans == NULL || count == 0)
    return -EINVAL;
  for (size_t i = 0; i < count; i++)
    {
      if (spans[i].length == 0 || spans[i].length > UINT32_MAX - length)
        return -EINVAL;
      length += spans[i].length;
    }

  pthread_mutex_lock (&channel_lock);
  if (!started || stopping)
    status = -ENODEV;
  else if (state != DMA_IDLE)
    status = -EBUSY;
  else
    {
      status = sysbus_dma_reserve_spans (spans, count);
      if (status == 0)
        {
          request = (struct dma_result) { .pid = pid,
                                         .source = spans[0].source,
                                         .destination = spans[0].destination,
                                         .length = length };
          request_spans = spans;
          request_count = count;
          state = DMA_QUEUED;
          pthread_cond_signal (&channel_changed);
        }
    }
  pthread_mutex_unlock (&channel_lock);
  return status;
}

/* Callback từ phần cứng Verilator khi DMA hoàn thành, kích hoạt ngắt (interrupt) */
void
dma_done_callback (void)
{
  pthread_mutex_lock (&channel_lock);
  if (state == DMA_RUNNING)
    request.interrupts++;
  pthread_mutex_unlock (&channel_lock);
}

int
dma_take_completion (struct dma_result *result)
{
  int available;

  if (result == NULL)
    return -EINVAL;
  pthread_mutex_lock (&channel_lock);
  available = state == DMA_COMPLETE;
  if (available)
    {
      *result = request;
      state = DMA_IDLE;
    }
  pthread_mutex_unlock (&channel_lock);
  return available;
}

int
dma_pid_busy (uint32_t pid)
{
  int busy;

  pthread_mutex_lock (&channel_lock);
  busy = state != DMA_IDLE && request.pid == pid;
  pthread_mutex_unlock (&channel_lock);
  return busy;
}

int
dma_is_busy (void)
{
  int busy;

  pthread_mutex_lock (&channel_lock);
  busy = state != DMA_IDLE;
  pthread_mutex_unlock (&channel_lock);
  return busy;
}

/* Count completed CPU instructions only before the model reports ch_done.
   QUEUED and COMPLETE (including delayed ACKs) contribute nothing. */
void
dma_record_cpu_instruction (void)
{
  pthread_mutex_lock (&channel_lock);
  if (state == DMA_RUNNING && request.interrupts < request_count)
    request.cpu_instructions++;
  pthread_mutex_unlock (&channel_lock);
}

void
dma_shutdown (void)
{
  pthread_mutex_lock (&channel_lock);
  if (!started)
    {
      pthread_mutex_unlock (&channel_lock);
      return;
    }
  stopping = 1;
  pthread_cond_signal (&channel_changed);
  pthread_mutex_unlock (&channel_lock);

  /* Drain an accepted request before OS RAM can be released. Shutdown is
     performed after the CPU threads finish, not after each DMA instruction. */
  pthread_join (worker, NULL);
  pthread_mutex_lock (&channel_lock);
  started = 0;
  pthread_mutex_unlock (&channel_lock);
}
