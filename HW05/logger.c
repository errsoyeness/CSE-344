#include "logger.h"

#include <stdio.h>
#include <stdarg.h>
#include <pthread.h>

/* this mutex makes sure only one thread writes to stdout at a time */
static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;

void log_line(const char *fmt, ...) {
    /* take the lock so other threads cannot mix their output into ours */
    pthread_mutex_lock(&g_log_mutex);

    /* print the formatted message */
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);

    /* every log line ends with a newline */
    fputc('\n', stdout);

    /* flush so the line appears immediately, even if stdout is a pipe */
    fflush(stdout);

    /* release the lock so the next thread can log */
    pthread_mutex_unlock(&g_log_mutex);
}

void logger_destroy(void) {
    /* clean up the mutex (so valgrind shows no leaks) */
    pthread_mutex_destroy(&g_log_mutex);
}
