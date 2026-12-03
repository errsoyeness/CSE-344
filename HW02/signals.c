#include "procSearch.h"

void handler_sigusr1(int sig) {
    (void)sig;            /* suppress unused-parameter warning */
    g_sigusr1_count++;    /* one more worker finished normally */
}

void handler_sigint(int sig) {
    (void)sig;
    g_sigint_received = 1; /* tell the main loop to start shutdown */
}

void handler_sigchld(int sig) {
    (void)sig;
    int   status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) { /* reap all ready children */
        int idx = -1;
        for (int i = 0; i < (int)workers_launched; i++)
            if (worker_pids[i] == pid) { idx = i; break; } /* find which worker died */

        int code = WIFEXITED(status) ? WEXITSTATUS(status) : 0; /* get exit code */
        if (idx >= 0)
            worker_matches[idx] = code; /* save exit code for summary */

        g_sigchld_reaped++; /* count this reap — wait loop checks this */

        if (!sigterm_sent && idx >= 0 && !WIFEXITED(status)) { /* unexpected death */
            char buf[256];
            int  pos = 0, n;
            n = (int)sizeof("[Parent] Worker PID:") - 1;
            memcpy(buf + pos, "[Parent] Worker PID:", (size_t)n); pos += n; /* copy prefix */
            pos += itos(buf + pos, (long)pid);                              /* append PID */
            n = (int)sizeof(" terminated unexpectedly (exit status: ") - 1;
            memcpy(buf + pos, " terminated unexpectedly (exit status: ", (size_t)n); pos += n;
            pos += itos(buf + pos, (long)code);   /* append exit code */
            memcpy(buf + pos, ").\n", 3); pos += 3;
            write(STDERR_FILENO, buf, (size_t)pos); /* write() is async-signal-safe */
        }
    }
}

void worker_handler_sigterm(int sig) {
    (void)sig;
    g_worker_sigterm = 1; /* tell worker_scan to stop at next loop iteration */
}

void sigint_cleanup(void) {
    fprintf(stderr, "[Parent] SIGINT received. Terminating all workers...\n");
    fflush(stderr);

    sigterm_sent = 1; /* suppress "unexpected" logs for workers we are about to kill */

    for (int i = 0; i < (int)workers_launched; i++)
        if (worker_pids[i] > 0)
            kill(worker_pids[i], SIGTERM); /* ask each worker to stop gracefully */

    for (int t = 0; t < 30; t++) { /* poll for up to 3 seconds (30 x 100ms) */
        usleep(100000);             /* wait 100 ms */
        int alive = 0;
        for (int i = 0; i < (int)workers_launched; i++)
            if (worker_pids[i] > 0 && kill(worker_pids[i], 0) == 0)
                alive++; /* kill(pid, 0) checks existence without sending a real signal */
        if (!alive) break; /* all workers gone, stop waiting */
    }

    for (int i = 0; i < (int)workers_launched; i++)
        if (worker_pids[i] > 0 && kill(worker_pids[i], 0) == 0) {
            kill(worker_pids[i], SIGKILL); /* force kill any worker still alive */
            fprintf(stderr, "[Parent] Worker PID:%d: SIGKILL sent.\n",
                    (int)worker_pids[i]);
        }

    { int status; pid_t pid;
      while ((pid = waitpid(-1, &status, WNOHANG)) > 0) /* reap remaining zombies */
          for (int i = 0; i < (int)workers_launched; i++)
              if (worker_pids[i] == pid && WIFEXITED(status))
                  worker_matches[i] = WEXITSTATUS(status); }

    int total = 0;
    for (int i = 0; i < (int)workers_launched; i++) total += worker_matches[i];
    printf("\n--- Partial Summary (interrupted) ---\n");
    printf("Workers launched    : %d\n", (int)workers_launched);
    printf("Partial matches     : %d\n", total);
    for (int i = 0; i < (int)workers_launched; i++)
        printf("Worker PID %-7d : %d match%s\n",
               (int)worker_pids[i], worker_matches[i],
               worker_matches[i] == 1 ? "" : "es");
    exit(1); /* non-zero exit signals abnormal termination */
}
