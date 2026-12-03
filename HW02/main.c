#include "procSearch.h"

/* define all global variables here — declared extern in procSearch.h */
volatile sig_atomic_t g_sigusr1_count   = 0; /* workers that finished normally */
volatile sig_atomic_t g_sigchld_reaped  = 0; /* total workers reaped so far */
volatile sig_atomic_t g_sigint_received = 0; /* 1 if Ctrl+C was pressed */
volatile sig_atomic_t g_worker_sigterm  = 0; /* 1 if this worker got SIGTERM */

pid_t worker_pids[MAX_WORKERS];    /* PID of each forked worker */
int   worker_matches[MAX_WORKERS]; /* match count per worker from exit status */
int   worker_scanned[MAX_WORKERS]; /* files scanned per worker from pipe */
volatile sig_atomic_t workers_launched = 0; /* how many workers we forked */
int   sigterm_sent = 0;            /* set before we send SIGTERM ourselves */

int pipe_fd[2];           /* pipe: workers write [1], parent reads [0] */
MatchNode *match_head = NULL; /* head of matched-file linked list */

int main(int argc, char *argv[]) {
    char *root_dir  = NULL; /* value of -d argument */
    char *pattern   = NULL; /* value of -f argument */
    int   n_workers = 0;    /* value of -n argument */
    long  min_size  = -1;   /* value of -s argument; -1 means no size filter */

    int opt;
    while ((opt = getopt(argc, argv, "d:n:f:s:")) != -1) { /* parse flags one by one */
        switch (opt) {
        case 'd': root_dir  = optarg;       break; /* store root directory path */
        case 'n': n_workers = atoi(optarg); break; /* convert string to int */
        case 'f': pattern   = optarg;       break; /* store pattern string */
        case 's': min_size  = atol(optarg); break; /* convert string to long */
        default:  usage(argv[0]); return 1;        /* unknown flag → print usage and exit */
        }
    }

    if (!root_dir || !pattern || n_workers < 2 || n_workers > 8) { /* check required args */
        usage(argv[0]); return 1; /* missing or out-of-range argument */
    }

    struct stat rst;
    if (stat(root_dir, &rst) < 0 || !S_ISDIR(rst.st_mode)) { /* verify root_dir exists */
        fprintf(stderr, "Error: '%s' is not a valid directory.\n", root_dir);
        return 1;
    }

    static char subdirs[MAX_SUBDIRS][PATH_MAX]; /* array to hold subdir paths */
    int nsub = get_subdirs(root_dir, subdirs, MAX_SUBDIRS); /* collect immediate subdirs */
    if (nsub < 0) return 1; /* get_subdirs already printed the error */

    if (nsub == 0) { /* no subdirs → parent searches root directly, no fork */
        printf("Notice: no subdirectories found; parent will search root directly.\n");
        int scanned = 0, matches = 0;
        DIR *dp = opendir(root_dir); /* open root directory */
        if (dp) {
            struct dirent *e;
            while ((e = readdir(dp)) != NULL) { /* read each entry */
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                    continue; /* skip . and .. */
                char full[PATH_MAX];
                snprintf(full, sizeof(full), "%s/%s", root_dir, e->d_name); /* build full path */
                struct stat st;
                if (lstat(full, &st) < 0 || !S_ISREG(st.st_mode)) continue; /* skip non-files */
                scanned++;
                if (pattern_match(pattern, e->d_name) &&
                    (min_size < 0 || st.st_size >= min_size)) { /* check pattern and size */
                    printf("MATCH: %s (%ld bytes)\n", full, (long)st.st_size);
                    matches++;
                }
            }
            closedir(dp);
        }
        if (matches == 0) printf("No matching files found.\n");
        printf("--- Summary ---\n");
        printf("Total workers used  : 0 (parent only)\n");
        printf("Total files scanned : %d\n", scanned);
        printf("Total matches found : %d\n", matches);
        return 0;
    }

    if (nsub < n_workers) { /* fewer subdirs than requested workers */
        printf("Notice: only %d subdirector%s found; using %d worker%s instead of %d.\n",
               nsub, nsub == 1 ? "y" : "ies",
               nsub, nsub == 1 ? "" : "s",
               n_workers);
        n_workers = nsub; /* reduce worker count to match available subdirs */
    }

    fflush(stdout); /* flush before fork so buffered output is not duplicated in children */

    if (pipe(pipe_fd) < 0) { perror("pipe"); return 1; } /* create pipe before forking */

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));  /* zero all fields */
    sigemptyset(&sa.sa_mask);    /* no extra signals blocked during handler */

    sa.sa_handler = handler_sigusr1; /* worker sends SIGUSR1 when it finishes */
    sa.sa_flags   = SA_RESTART;      /* restart interrupted system calls */
    sigaction(SIGUSR1, &sa, NULL);

    sa.sa_handler = handler_sigint;  /* Ctrl+C handler */
    sa.sa_flags   = 0;               /* no SA_RESTART so sigsuspend wakes on SIGINT */
    sigaction(SIGINT, &sa, NULL);

    sa.sa_handler = handler_sigchld; /* child state change handler */
    sa.sa_flags   = SA_RESTART | SA_NOCLDSTOP; /* don't wake on SIGSTOP */
    sigaction(SIGCHLD, &sa, NULL);

    pid_t parent_pid = getpid(); /* save parent PID so workers can send SIGUSR1 to it */

    for (int i = 0; i < n_workers; i++) { /* fork one worker per iteration */
        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 1; } /* fork failed */

        if (pid == 0) { /* inside worker process */
            close(pipe_fd[0]);         /* worker does not read from pipe */
            signal(SIGINT,  SIG_IGN);  /* ignore Ctrl+C in worker */
            signal(SIGUSR1, SIG_DFL);  /* reset SIGUSR1 to default */
            signal(SIGCHLD, SIG_DFL);  /* reset SIGCHLD to default */

            /* log startup: list assigned subdirs — built into one buffer for atomic write */
            {
                char _buf[4096]; int _pos = 0;
                _pos += snprintf(_buf + _pos, sizeof(_buf) - _pos,
                                 "[Worker PID:%d] Started. Assigned subdirs:", (int)getpid());
                for (int d = i; d < nsub && _pos < (int)sizeof(_buf) - 2; d += n_workers)
                    _pos += snprintf(_buf + _pos, sizeof(_buf) - _pos, " %s", subdirs[d]);
                _buf[_pos++] = '\n';
                write(STDERR_FILENO, _buf, (size_t)_pos); /* single atomic write */
            }

            struct sigaction wsa;
            memset(&wsa, 0, sizeof(wsa));
            sigemptyset(&wsa.sa_mask);
            wsa.sa_handler = worker_handler_sigterm; /* install SIGTERM handler */
            wsa.sa_flags   = 0;
            sigaction(SIGTERM, &wsa, NULL);

            int total_matches = 0;
            int scanned       = 0;

            for (int d = i; d < nsub; d += n_workers) { /* round-robin: worker i gets subdirs i, i+n, i+2n... */
                if (g_worker_sigterm) break; /* stop if SIGTERM received */
                total_matches += worker_scan(subdirs[d], pattern, min_size,
                                             i, getpid(), &scanned);
            }

            char scan_msg[64];
            int slen = snprintf(scan_msg, sizeof(scan_msg),
                                "SCAN|%d|%d\n", scanned, i); /* build scanned count message */
            pipe_write(scan_msg, slen); /* send scanned count to parent */
            close(pipe_fd[1]);          /* close write end; signals EOF to parent */

            if (g_worker_sigterm) { /* SIGTERM arrived during scan */
                char _buf[128]; int _len;
                _len = snprintf(_buf, sizeof(_buf),
                                "[Worker PID:%d] SIGTERM received. Partial matches: %d. Exiting.\n",
                                (int)getpid(), total_matches);
                write(STDERR_FILENO, _buf, (size_t)_len);
                exit(total_matches % 256); /* exit status encodes match count */
            }

            /* log completion summary — single atomic write */
            {
                char _buf[128]; int _len;
                _len = snprintf(_buf, sizeof(_buf),
                                "[Worker PID:%d] Finished. Scanned: %d files, %d match%s.\n",
                                (int)getpid(), scanned, total_matches,
                                total_matches == 1 ? "" : "es");
                write(STDERR_FILENO, _buf, (size_t)_len);
            }

            kill(parent_pid, SIGUSR1);    /* notify parent we finished normally */
            exit(total_matches % 256);    /* exit with match count mod 256 */
        }

        worker_pids[workers_launched++] = pid; /* save child PID in parent */
    }

    close(pipe_fd[1]); /* parent does not write to pipe */

    sigset_t wait_mask;
    sigfillset(&wait_mask);         /* start with all signals blocked */
    sigdelset(&wait_mask, SIGUSR1); /* allow SIGUSR1 to wake sigsuspend */
    sigdelset(&wait_mask, SIGINT);  /* allow SIGINT  to wake sigsuspend */
    sigdelset(&wait_mask, SIGCHLD); /* allow SIGCHLD to wake sigsuspend */

    while (g_sigchld_reaped < workers_launched) { /* wait until every worker is reaped */
        if (g_sigint_received) sigint_cleanup(); /* handle Ctrl+C if it arrived */
        sigsuspend(&wait_mask); /* sleep until a signal wakes us */
    }
    if (g_sigint_received) sigint_cleanup(); /* handle Ctrl+C if it arrived after loop */

    drain_pipe();      /* read all match and scan messages workers sent */
    close(pipe_fd[0]); /* done reading from pipe */

    sigterm_sent = 1; /* suppress "unexpected" log in SIGCHLD from here */
    for (int i = 0; i < (int)workers_launched; i++) {
        int   status;
        pid_t r = waitpid(worker_pids[i], &status, WNOHANG); /* try non-blocking first */
        if (r > 0 && WIFEXITED(status)) {
            worker_matches[i] = WEXITSTATUS(status); /* save exit code */
        } else if (r == 0) {
            if (waitpid(worker_pids[i], &status, 0) > 0 && WIFEXITED(status))
                worker_matches[i] = WEXITSTATUS(status); /* blocking wait if not done yet */
        }
        /* r == -1 means SIGCHLD handler already reaped this worker */
    }

    printf("\n");
    if (!match_head) {
        printf("No matching files found.\n"); /* no files matched the pattern */
    } else {
        print_tree(root_dir); /* print tree-formatted output */
    }

    int wcount[MAX_WORKERS] = {0}; /* per-worker match count from the linked list */
    for (MatchNode *m = match_head; m; m = m->next) /* walk the list */
        if (m->worker_idx >= 0 && m->worker_idx < (int)workers_launched)
            wcount[m->worker_idx]++; /* increment the owning worker's count */

    int grand_total   = 0;
    int grand_scanned = 0;
    for (int i = 0; i < (int)workers_launched; i++) {
        grand_total   += wcount[i];         /* sum all match counts */
        grand_scanned += worker_scanned[i]; /* sum all scanned counts */
    }

    printf("\n--- Summary ---\n");
    printf("Total workers used  : %d\n", (int)workers_launched);
    printf("Total files scanned : %d\n", grand_scanned);
    printf("Total matches found : %d\n", grand_total);
    for (int i = 0; i < (int)workers_launched; i++)
        printf("Worker PID %-7d : %d match%s\n",
               (int)worker_pids[i], wcount[i],
               wcount[i] == 1 ? "" : "es"); /* "match" for 1, "matches" otherwise */

    MatchNode *cur = match_head;
    while (cur) {
        MatchNode *nx = cur->next; /* save next before freeing current */
        free(cur);                 /* release memory */
        cur = nx;
    }

    return 0;
}
