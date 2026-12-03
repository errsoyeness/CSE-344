#include "procSearch.h"

void pipe_write(const char *msg, int mlen) {
    ssize_t done = 0;                                      /* bytes sent so far */
    while (done < (ssize_t)mlen) {                         /* loop until all bytes sent */
        ssize_t r = write(pipe_fd[1], msg + done, (size_t)(mlen - done)); /* write remaining */
        if (r <= 0) break;  /* pipe broken or error — stop trying */
        done += r;          /* advance by however many bytes were written */
    }
}

int worker_scan(const char *dir, const char *pattern, long min_size,
                int worker_idx, pid_t wpid, int *scanned_out) {
    int matches = 0;
    DIR *dp = opendir(dir);      /* open this directory */
    if (!dp) return 0;           /* skip if we cannot open it */

    { /* log directory entry with a single atomic write */
        char _buf[PATH_MAX + 64]; int _len;
        _len = snprintf(_buf, sizeof(_buf), "[Worker PID:%d] Scanning: %s\n", (int)wpid, dir);
        write(STDERR_FILENO, _buf, (size_t)_len);
    }

    struct dirent *ent;
    while (!g_worker_sigterm && (ent = readdir(dp)) != NULL) { /* read entries until SIGTERM or done */
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue; /* skip . and .. */

        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name); /* build absolute path */

        struct stat st;
        if (lstat(full, &st) < 0) continue; /* skip if stat fails */

        if (S_ISDIR(st.st_mode)) {
            matches += worker_scan(full, pattern, min_size, /* recurse into subdir */
                                   worker_idx, wpid, scanned_out);
        } else if (S_ISREG(st.st_mode)) {
            (*scanned_out)++;                               /* count this file as scanned */
            if (pattern_match(pattern, ent->d_name) &&     /* check filename pattern */
                (min_size < 0 || st.st_size >= min_size)) { /* check size constraint */
                printf("[Worker PID:%d] MATCH: %s (%ld bytes)\n",
                       (int)wpid, full, (long)st.st_size); /* real-time print */
                fflush(stdout);                             /* force output immediately */

                { /* log match with a single atomic write */
                    char _buf[PATH_MAX + 64]; int _len;
                    _len = snprintf(_buf, sizeof(_buf), "[Worker PID:%d] MATCH: %s (%ld bytes)\n",
                                    (int)wpid, full, (long)st.st_size);
                    write(STDERR_FILENO, _buf, (size_t)_len);
                }

                char msg[PATH_MAX + 64];
                int  mlen = snprintf(msg, sizeof(msg), "%ld|%s|%d\n",
                                     (long)st.st_size, full, worker_idx); /* build pipe message */
                pipe_write(msg, mlen); /* send match to parent */
                matches++;             /* increment match counter */
            }
        }
    }
    closedir(dp); /* release directory handle */
    return matches;
}
