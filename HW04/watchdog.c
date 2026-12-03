#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/select.h>
#include <time.h>
#include <errno.h>
#include "shm.h"
#include "watchdog.h"

// Variables from main.c to track child processes
extern pid_t g_all_child_pids[];
extern int   g_num_child_pids;

// The Watchdog Thread runs inside the main parent process.
// It uses select() to wait for heartbeat messages from the reader processes.
// It prints a status update to stderr every 3 seconds.
// It stops when the global shutdown flag is set.
void *watchdog_thread(void *arg) {
    watchdog_args_t *wa = (watchdog_args_t *)arg;
    int n = wa->num_readers;
    long lines[MAX_FILES];
    memset(lines, 0, sizeof(lines));

    // Make all pipe read ends non-blocking so we don't get stuck waiting
    for (int i = 0; i < n; i++) {
        if (wa->pipe_read_fds[i] >= 0) {
            int flags = fcntl(wa->pipe_read_fds[i], F_GETFL, 0);
            if (flags >= 0) {
                fcntl(wa->pipe_read_fds[i], F_SETFL, flags | O_NONBLOCK);
            }
        }
    }

    time_t t_start = time(NULL);
    time_t t_last_log = t_start;

    // Keep running until we are told to stop
    while (!g_shutdown_watchdog) {
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        
        // Add all valid pipes to the select set
        for (int i = 0; i < n; i++) {
            if (wa->pipe_read_fds[i] >= 0) {
                FD_SET(wa->pipe_read_fds[i], &rfds);
                if (wa->pipe_read_fds[i] > maxfd) {
                    maxfd = wa->pipe_read_fds[i];
                }
            }
        }

        // Wait for up to 3 seconds for new data
        struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
        int ret = -1;
        if (maxfd >= 0) {
            ret = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        } else {
            sleep(3);
            ret = 0;
        }

        if (ret < 0) {
            // Ignore interruption by signals like Ctrl+C
            if (errno == EINTR) continue;
            perror("Watchdog select failed");
            break;
        }

        // If we have data, read it from the ready pipes
        if (ret > 0) {
            for (int i = 0; i < n; i++) {
                if (wa->pipe_read_fds[i] >= 0 && FD_ISSET(wa->pipe_read_fds[i], &rfds)) {
                    char buf[256];
                    ssize_t r;
                    // Read everything available in the non-blocking pipe
                    while ((r = read(wa->pipe_read_fds[i], buf, sizeof(buf)-1)) > 0) {
                        buf[r] = '\0';
                        long nl = 0;
                        char *line = buf;
                        
                        // Parse all the heartbeat lines we just read
                        while (line && *line) {
                            if (sscanf(line, "[R%*d] %ld lines processed", &nl) == 1) {
                                lines[i] = nl;
                            }
                            line = strchr(line, '\n');
                            if (line) line++; // Move to next line
                        }
                    }
                }
            }
        }

        time_t now = time(NULL);
        long elapsed = (long)(now - t_start);

        // Only print the status update if 3 seconds have passed or select timed out
        if (now - t_last_log >= 3 || ret == 0) {
            t_last_log = now;

            // Count how many child processes are still running
            int alive = 0;
            for (int i = 0; i < g_num_child_pids; i++) {
                if (g_all_child_pids[i] > 0 && kill(g_all_child_pids[i], 0) == 0) {
                    alive++;
                }
            }

            // Print the progress to stderr so it doesn't mix with regular output
            fprintf(stderr, "[WATCHDOG] Progress snapshot at T+%lds:\n", elapsed);
            for (int i = 0; i < n; i++) {
                fprintf(stderr, "  Reader %d (%-20s): %ld lines processed\n",
                        i, wa->log_filenames[i], lines[i]);
            }
            fprintf(stderr, "  Active child processes : %d\n", alive);
            fflush(stderr);
        }
    }

    return NULL;
}
