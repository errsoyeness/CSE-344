#ifndef SHARED_MEMORY_H
#define SHARED_MEMORY_H

// Include the common definitions file
#include "common.h"

// Create new shared memory section and get its pointer
SysState *shm_create(size_t *out_size);
// Clean up and completely remove shared memory
void      shm_destroy(SysState *st, size_t sz);
// Initialize all synchronization primitives like mutexes and conditions
void      shm_init_sync(SysState *st);

#endif /* SHARED_MEMORY_H */
