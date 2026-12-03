#ifndef LOGGER_H
#define LOGGER_H

/* print one line to stdout in a thread-safe way; format is like printf */
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* free the internal mutex; call this once at program exit */
void logger_destroy(void);

#endif
