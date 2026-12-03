#include "procSearch.h"

int itos(char *buf, long v) {
    if (v == 0) { buf[0] = '0'; return 1; } /* handle zero separately */
    char tmp[32]; int len = 0;
    while (v > 0) {
        tmp[len++] = (char)('0' + v % 10); /* extract last digit */
        v /= 10;                            /* drop last digit */
    }
    for (int i = 0; i < len; i++)
        buf[i] = tmp[len - 1 - i]; /* reverse digits into buf */
    return len;
}

int get_subdirs(const char *root, char subdirs[][PATH_MAX], int maxn) {
    DIR *dp = opendir(root);
    if (!dp) { perror("opendir"); return -1; } /* cannot open root */
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL && count < maxn) { /* read entries */
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue; /* skip . and .. */
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", root, ent->d_name); /* build full path */
        struct stat st;
        if (stat(full, &st) < 0) continue;    /* skip unreadable entries */
        if (S_ISDIR(st.st_mode)) {             /* only collect directories */
            strncpy(subdirs[count], full, PATH_MAX - 1); /* store the path */
            subdirs[count++][PATH_MAX - 1] = '\0';       /* ensure null termination */
        }
    }
    closedir(dp);
    return count; /* total subdirectories found */
}

void drain_pipe(void) {
    int fl = fcntl(pipe_fd[0], F_GETFL, 0);
    fcntl(pipe_fd[0], F_SETFL, fl | O_NONBLOCK); /* switch to non-blocking so we stop when empty */

    char    buf[4096];            /* raw read buffer */
    char    line[PATH_MAX + 128]; /* buffer to accumulate one line */
    int     lpos = 0;             /* current write position in line */
    ssize_t r;

    while ((r = read(pipe_fd[0], buf, sizeof(buf) - 1)) > 0) { /* read until pipe is empty */
        buf[r] = '\0';
        for (int i = 0; i < (int)r; i++) {
            if (buf[i] == '\n') {        /* newline = end of one message */
                line[lpos] = '\0';
                lpos = 0;               /* reset for next line */

                if (strncmp(line, "SCAN|", 5) == 0) { /* SCAN message */
                    char *p1 = line + 5;               /* points to count */
                    char *p2 = strrchr(p1, '|');       /* last | separates worker index */
                    if (p2) {
                        *p2 = '\0';
                        int cnt  = atoi(p1);           /* scanned count */
                        int widx = atoi(p2 + 1);       /* worker index */
                        if (widx >= 0 && widx < (int)workers_launched)
                            worker_scanned[widx] = cnt; /* store scanned count */
                    }
                    continue;
                }

                /* match message: "size|path|worker_idx" */
                char *p1 = strchr(line, '|'); /* first | separates size */
                if (!p1) continue;
                *p1 = '\0';
                long  sz   = atol(line);       /* file size */
                char *rest = p1 + 1;           /* rest is "path|worker_idx" */
                char *p2   = strrchr(rest, '|'); /* last | separates worker index */
                if (!p2) continue;
                *p2 = '\0';
                int widx = atoi(p2 + 1); /* worker index */

                MatchNode *n = (MatchNode *)malloc(sizeof(MatchNode)); /* allocate new node */
                if (!n) continue;                                       /* skip on OOM */
                strncpy(n->path, rest, PATH_MAX - 1);
                n->path[PATH_MAX - 1] = '\0';
                n->size       = sz;
                n->worker_idx = widx;
                n->next       = match_head; /* prepend to list */
                match_head    = n;
            } else {
                if (lpos < (int)(sizeof(line) - 2))
                    line[lpos++] = buf[i]; /* accumulate character */
            }
        }
    }
}

void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s -d <root_dir> -n <num_workers> -f <pattern> "
        "[-s <min_size_bytes>]\n", prog);
    fprintf(stderr, "  -d  Root directory to search (must exist)\n");
    fprintf(stderr, "  -n  Number of worker processes (2-8)\n");
    fprintf(stderr, "  -f  Filename pattern (+ = one or more of preceding char)\n");
    fprintf(stderr, "  -s  Optional: match files >= min_size bytes\n");
}
