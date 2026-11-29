/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * Shared RAM bus for CPU memory accesses and the supplied DMA model.
 */

#include "common.h"
#include "dma.h"
#include "sysbus.h"
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* memory_lock bảo vệ truy cập vật lý vào RAM bus và các dải địa chỉ đang dành cho DMA */
static pthread_mutex_t memory_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *storage;
static size_t capacity;
static struct memphy_struct *bound_ram;
static int owns_storage;
static struct dma_span single_span;
static const struct dma_span *dma_spans;
static size_t dma_span_count;
static size_t active_span;
static int bus_error;

/* Test a bus range without overflowing address + length. */
static int
range_valid (uint64_t address, uint64_t length)
{
  return storage != NULL && address <= capacity
         && length <= capacity - address;
}

/* Test two half-open ranges without adding either pair of endpoints. */
static int
overlaps (uint64_t a, uint64_t n, uint64_t b, uint64_t m)
{
  if (n == 0 || m == 0)
    return 0;
  return a <= b ? b - a < n : a - b < m;
}

/* Caller holds memory_lock. CPU reads only conflict with destinations. */
static int
dma_overlaps (uint64_t address, uint64_t length, int include_source)
{
  for (size_t i = 0; i < dma_span_count; i++)
    {
      const struct dma_span *span = &dma_spans[i];

      if (overlaps (address, length, span->destination, span->length)
          || (include_source
              && overlaps (address, length, span->source, span->length)))
        return 1;
    }
  return 0;
}

memory_bank_t
memory_bank_init (size_t size_bytes)
{
  unsigned char *data;

  if (size_bytes == 0)
    return MEMORY_BANK_INVALID;
  data = calloc (size_bytes, 1);
  if (data == NULL)
    return MEMORY_BANK_INVALID;
  pthread_mutex_lock (&memory_lock);
  if (storage != NULL)
    {
      pthread_mutex_unlock (&memory_lock);
      free (data);
      return MEMORY_BANK_INVALID;
    }
  storage = data;
  capacity = size_bytes;
  owns_storage = 1;
  pthread_mutex_unlock (&memory_lock);
  return 0;
}

int
sysbus_bind_ram (struct memphy_struct *ram)
{
  int status = 0;

  if (ram == NULL || ram->storage == NULL || ram->maxsz <= 0 || !ram->rdmflg)
    return -EINVAL;
  pthread_mutex_lock (&memory_lock);
  if (storage != NULL)
    status = -EBUSY;
  else
    {
      storage = (unsigned char *) ram->storage;
      capacity = (size_t) ram->maxsz;
      bound_ram = ram;
      owns_storage = 0;
    }
  pthread_mutex_unlock (&memory_lock);
  return status;
}

int
memory_bank_cleanup (void)
{
  pthread_mutex_lock (&memory_lock);
  if (dma_span_count != 0)
    {
      pthread_mutex_unlock (&memory_lock);
      return -EBUSY;
    }
  if (owns_storage)
    free (storage);
  storage = NULL;
  capacity = 0;
  bound_ram = NULL;
  owns_storage = 0;
  pthread_mutex_unlock (&memory_lock);
  return 0;
}

int
memory_bank_is_available (void)
{
  int available;

  pthread_mutex_lock (&memory_lock);
  available = storage != NULL;
  pthread_mutex_unlock (&memory_lock);
  return available;
}

size_t
memory_bank_get_size (void)
{
  size_t size;

  pthread_mutex_lock (&memory_lock);
  size = capacity;
  pthread_mutex_unlock (&memory_lock);
  return size;
}

void *
memory_bank_get_ptr (uint64_t offset)
{
  void *pointer = NULL;

  pthread_mutex_lock (&memory_lock);
  if (range_valid (offset, 1) && dma_span_count == 0)
    pointer = storage + offset;
  pthread_mutex_unlock (&memory_lock);
  return pointer;
}

/* Caller holds memory_lock. The MM supplies non-overlapping source and
   destination regions. Validate every descriptor before reserving any. */
static int
reserve_spans (const struct dma_span *spans, size_t count)
{
  if (dma_span_count != 0)
    return -EBUSY;
  if (spans == NULL || count == 0)
    return -EFAULT;
  for (size_t i = 0; i < count; i++)
    {
      const struct dma_span *span = &spans[i];

      if (span->length == 0 || !range_valid (span->source, span->length)
          || !range_valid (span->destination, span->length))
        return -EFAULT;
      if (overlaps (span->source, span->length, span->destination, span->length))
        return -EINVAL;
    }
  dma_spans = spans;
  dma_span_count = count;
  active_span = 0;
  bus_error = 0;
  return 0;
}

int
sysbus_dma_reserve (uint64_t source, uint64_t destination, uint64_t length)
{
  int status;

  pthread_mutex_lock (&memory_lock);
  if (dma_span_count != 0)
    status = -EBUSY;
  else
    {
      single_span = (struct dma_span) { source, destination, length };
      status = reserve_spans (&single_span, 1);
    }
  pthread_mutex_unlock (&memory_lock);
  return status;
}

int
sysbus_dma_reserve_spans (const struct dma_span *spans, size_t count)
{
  int status;

  pthread_mutex_lock (&memory_lock);
  status = reserve_spans (spans, count);
  pthread_mutex_unlock (&memory_lock);
  return status;
}

void
sysbus_dma_select_span (size_t index)
{
  pthread_mutex_lock (&memory_lock);
  active_span = index;
  pthread_mutex_unlock (&memory_lock);
}

void
sysbus_dma_release (void)
{
  pthread_mutex_lock (&memory_lock);
  dma_spans = NULL;
  dma_span_count = 0;
  pthread_mutex_unlock (&memory_lock);
}

int
sysbus_dma_error (void)
{
  int status;

  pthread_mutex_lock (&memory_lock);
  status = bus_error;
  pthread_mutex_unlock (&memory_lock);
  return status;
}

int
sysbus_range_pinned (struct memphy_struct *ram, uint64_t address,
                     uint64_t length)
{
  int pinned;

  pthread_mutex_lock (&memory_lock);
  pinned = ram == bound_ram && dma_overlaps (address, length, 1);
  pthread_mutex_unlock (&memory_lock);
  return pinned;
}

int
sysbus_cpu_read (struct memphy_struct *ram, uint64_t address,
                 unsigned char *value)
{
  int status = 0;

  if (ram == NULL || value == NULL || ram->storage == NULL || ram->maxsz <= 0
      || address >= (uint64_t) ram->maxsz)
    return -EFAULT;
  pthread_mutex_lock (&memory_lock);
  if (ram == bound_ram && dma_overlaps (address, 1, 0))
    status = -EBUSY;
  else
    *value = (unsigned char) ram->storage[address];
  pthread_mutex_unlock (&memory_lock);
  return status;
}

int
sysbus_cpu_write (struct memphy_struct *ram, uint64_t address,
                  unsigned char value)
{
  int status = 0;

  if (ram == NULL || ram->storage == NULL || ram->maxsz <= 0
      || address >= (uint64_t) ram->maxsz)
    return -EFAULT;
  pthread_mutex_lock (&memory_lock);
  if (ram == bound_ram && dma_overlaps (address, 1, 1))
    status = -EBUSY;
  else
    ram->storage[address] = (char) value;
  pthread_mutex_unlock (&memory_lock);
  return status;
}

/* The model uses a 32-bit bus even for its last, partial word. */
static unsigned int
dma_word_bytes (uint64_t address, uint64_t start, uint64_t length)
{
  uint64_t remaining;

  if (address < start || address - start >= length)
    return 0;
  remaining = length - (address - start);
  return remaining < 4 ? (unsigned int) remaining : 4;
}

int
dpi_bank_read32_legacy (long long offset)
{
  uint64_t address = (uint64_t) offset;
  uint32_t word = 0;
  unsigned int count = 4;
  int result;

  pthread_mutex_lock (&memory_lock);
  if (dma_span_count != 0)
    {
      const struct dma_span *span = &dma_spans[active_span];

      count = dma_word_bytes (address, span->source, span->length);
      if (count == 0)
        count = dma_word_bytes (address, span->destination, span->length);
    }
  if (offset < 0 || count == 0 || !range_valid (address, count))
    bus_error = -EFAULT;
  else
    for (unsigned int i = 0; i < count; i++)
      word |= (uint32_t) storage[address + i] << (8 * i);
  pthread_mutex_unlock (&memory_lock);
  /* Preserve the DPI int bit pattern without aliasing or unaligned casts. */
  memcpy (&result, &word, sizeof result);
  return result;
}

int
dpi_bank_write32_legacy (long long offset, int value)
{
  uint64_t address = (uint64_t) offset;
  unsigned int count = 4;
  int status = 0;
  uint32_t word = (uint32_t) value;

  pthread_mutex_lock (&memory_lock);
  if (dma_span_count != 0)
    {
      const struct dma_span *span = &dma_spans[active_span];

      count = dma_word_bytes (address, span->destination, span->length);
    }
  if (offset < 0 || count == 0 || !range_valid (address, count))
    status = bus_error = -EFAULT;
  else
    for (unsigned int i = 0; i < count; i++)
      storage[address + i] = (unsigned char) (word >> (8 * i));
  pthread_mutex_unlock (&memory_lock);
  return status;
}
