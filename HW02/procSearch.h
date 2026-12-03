#ifndef PROCSEARCH_H
#define PROCSEARCH_H

#define _POSIX_C_SOURCE 200809L  /* enable POSIX.1-2008 features */
#define _DEFAULT_SOURCE          /* enable BSD extensions like usleep */

#include <stdio.h>      /* printf, fprintf, fflush, perror */
#include <stdlib.h>     /* malloc, free, exit, atoi, atol  */
#include <string.h>     /* strcmp, strncpy, memcpy, strchr  */
#include <unistd.h>     /* fork, pipe, close, write, getpid, kill */
#include <signal.h>     /* sigaction, sigset_t, SIGUSR1, etc. */
#include <sys/types.h>  /* pid_t, ssize_t */
#include <sys/stat.h>   /* stat, lstat, S_ISDIR, S_ISREG */
#include <sys/wait.h>   /* waitpid, WIFEXITED, WEXITSTATUS, WNOHANG */
#include <dirent.h>     /* opendir, readdir, closedir */
#include <fcntl.h>      /* fcntl, O_NONBLOCK */
#include <ctype.h>      /* tolower */
#include <limits.h>     /* PATH_MAX, NAME_MAX */

#define MAX_WORKERS 8     /* max number of worker processes allowed */
#define MAX_SUBDIRS 4096  /* max number of subdirs we can store */

/* one node per matched file, linked list built by parent */
typedef struct MatchNode {
    char path[PATH_MAX];    /* absolute path of the matched file */
    long size;              /* file size in bytes */
    int  worker_idx;        /* which worker found this file */
    struct MatchNode *next; /* pointer to next node in the list */
} MatchNode;

/* signal counters — written only by signal handlers, must be volatile sig_atomic_t */
extern volatile sig_atomic_t g_sigusr1_count;   /* number of workers that sent SIGUSR1 */
extern volatile sig_atomic_t g_sigchld_reaped;  /* number of workers reaped so far */
extern volatile sig_atomic_t g_sigint_received; /* set to 1 when Ctrl+C is pressed */

/* worker's SIGTERM flag — set to 1 when worker receives SIGTERM */
extern volatile sig_atomic_t g_worker_sigterm;

/* parent keeps track of all forked workers */
extern pid_t worker_pids[MAX_WORKERS];    /* PID of each worker */
extern int   worker_matches[MAX_WORKERS]; /* match count from exit status */
extern int   worker_scanned[MAX_WORKERS]; /* files scanned, from pipe */
extern volatile sig_atomic_t workers_launched; /* how many workers forked so far */
extern int   sigterm_sent; /* 1 after parent sends SIGTERM, to suppress log */

/* pipe used by workers to send results to parent */
extern int pipe_fd[2]; /* [0] = read end, [1] = write end */

/* head of the match linked list */
extern MatchNode *match_head;

/* function prototypes — one group per source file */

/* utils.c */
int  itos(char *buf, long v);
int  get_subdirs(const char *root, char subdirs[][PATH_MAX], int maxn);
void drain_pipe(void);
void usage(const char *prog);

/* pattern.c */
int  pattern_match(const char *pattern, const char *text);

/* worker.c */
void pipe_write(const char *msg, int mlen);
int  worker_scan(const char *dir, const char *pattern, long min_size,
                 int worker_idx, pid_t wpid, int *scanned_out);

/* signals.c */
void handler_sigusr1(int sig);
void handler_sigint(int sig);
void handler_sigchld(int sig);
void worker_handler_sigterm(int sig);
void sigint_cleanup(void);

/* tree.c */
void print_tree(const char *root);

#endif /* PROCSEARCH_H */
