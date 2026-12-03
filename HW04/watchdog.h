#ifndef WATCHDOG_H
#define WATCHDOG_H

#include <pthread.h>

// Arguments passed to the watchdog thread
typedef struct {
    int   num_readers;             // Total number of reader processes
    int  *pipe_read_fds;           // Array of pipe file descriptors to read from
    char (*log_filenames)[512];    // Names of the log files being read
} watchdog_args_t;

// The main watchdog thread function
void *watchdog_thread(void *arg);

#endif
