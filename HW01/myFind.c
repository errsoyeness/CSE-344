#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#include <signal.h>
#include <limits.h>
#include <ctype.h>

/* Signal handling */
static volatile sig_atomic_t g_interrupted = 0;

static void sigint_handler(int sig) {
    (void)sig;
    g_interrupted = 1;
}

/* Search criteria */
typedef struct {
    char *search_path;
    char *filename;
    long  filesize;
    char  filetype;
    char *permissions;
    long  num_links;
} Criteria;

/* + regexp matching - case insensitive, no library */
static int match_pattern(const char *pattern, const char *text) {
    char req;
    if (*pattern == '\0')
        return (*text == '\0');

    if (*(pattern + 1) == '+') {
        req = (char)tolower((unsigned char)*pattern);
        if (tolower((unsigned char)*text) != req)
            return 0;
        ++text;
        while (tolower((unsigned char)*text) == req) {
            if (match_pattern(pattern + 2, text))
                return 1;
            ++text;
        }
        return match_pattern(pattern + 2, text);
    } else {
        if (tolower((unsigned char)*pattern) != tolower((unsigned char)*text))
            return 0;
        return match_pattern(pattern + 1, text + 1);
    }
}

/* Permission string helper */
static void mode_to_str(mode_t mode, char *buf) {
    buf[0] = (mode & S_IRUSR) ? 'r' : '-';
    buf[1] = (mode & S_IWUSR) ? 'w' : '-';
    buf[2] = (mode & S_IXUSR) ? 'x' : '-';
    buf[3] = (mode & S_IRGRP) ? 'r' : '-';
    buf[4] = (mode & S_IWGRP) ? 'w' : '-';
    buf[5] = (mode & S_IXGRP) ? 'x' : '-';
    buf[6] = (mode & S_IROTH) ? 'r' : '-';
    buf[7] = (mode & S_IWOTH) ? 'w' : '-';
    buf[8] = (mode & S_IXOTH) ? 'x' : '-';
    buf[9] = '\0';
}

/* File type helper */
static char stat_to_type(mode_t mode) {
    if (S_ISDIR(mode))  return 'd';
    if (S_ISSOCK(mode)) return 's';
    if (S_ISBLK(mode))  return 'b';
    if (S_ISCHR(mode))  return 'c';
    if (S_ISREG(mode))  return 'f';
    if (S_ISFIFO(mode)) return 'p';
    if (S_ISLNK(mode))  return 'l';
    return '?';
}

/* Check if a file matches all criteria */
static int matches(const char *name, const struct stat *st, const Criteria *cr) {
    char buf[10];

    if (cr->filename && !match_pattern(cr->filename, name))
        return 0;

    if (cr->filesize >= 0 && st->st_size != (off_t)cr->filesize)
        return 0;

    if (cr->filetype != 0 && stat_to_type(st->st_mode) != cr->filetype)
        return 0;

    if (cr->permissions) {
        mode_to_str(st->st_mode, buf);
        if (strcmp(buf, cr->permissions) != 0)
            return 0;
    }

    if (cr->num_links >= 0 && (long)st->st_nlink != cr->num_links)
        return 0;

    return 1;
}

/* Tree-formatted output */
static void print_entry(const char *name, int prefix_len) {
    int i;
    putchar('|');
    for (i = 0; i < prefix_len; i++) putchar('-');
    printf("%s\n", name);
}

/* Recursive directory search */
static void search(const char *path, int depth, int *found, const Criteria *cr) {
    DIR *dir;
    struct dirent *entry;
    struct stat st;
    char full[PATH_MAX];
    int n;

    if (g_interrupted) return;

    dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "Cannot open directory '%s': %s\n", path, strerror(errno));
        return;
    }

    errno = 0;
    while (!g_interrupted && (entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        n = snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        if (n < 0 || n >= (int)sizeof(full)) {
            fprintf(stderr, "Path too long, skipping: %s/%s\n", path, entry->d_name);
            continue;
        }

        if (lstat(full, &st) < 0) {
            fprintf(stderr, "Cannot stat '%s': %s\n", full, strerror(errno));
            continue;
        }

        if (matches(entry->d_name, &st, cr)) {
            print_entry(entry->d_name, (depth + 1) * 6);
            (*found)++;
        }

        if (S_ISDIR(st.st_mode)) {
            search(full, depth + 1, found, cr);
        }

        errno = 0;
    }

    if (errno != 0) {
        fprintf(stderr, "Error reading directory '%s': %s\n", path, strerror(errno));
    }

    if (closedir(dir) < 0) {
        fprintf(stderr, "Error closing directory '%s': %s\n", path, strerror(errno));
    }
}

/* Usage info */
static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s -w <path> [-f <pattern>] [-b <bytes>] [-t <type>] [-p <perms>] [-l <links>]\n"
        "  -w <path>    : directory to search (mandatory)\n"
        "  -f <pattern> : filename pattern (case-insensitive, supports '+' quantifier)\n"
        "  -b <bytes>   : exact file size in bytes\n"
        "  -t <type>    : file type: d=dir, f=regular, s=socket, b=block, c=char, p=pipe, l=symlink\n"
        "  -p <perms>   : permissions string, e.g. rwxr-xr--\n"
        "  -l <n>       : exact number of hard links\n",
        prog);
}

/* Main */
int main(int argc, char *argv[]) {
    struct sigaction sa;
    Criteria cr;
    int opt;
    int criteria_count;
    int found;
    struct stat root_st;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) < 0) {
        fprintf(stderr, "Failed to set SIGINT handler: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    memset(&cr, 0, sizeof(cr));
    cr.filesize    = -1;
    cr.num_links   = -1;
    cr.filetype    = 0;
    criteria_count = 0;

    while ((opt = getopt(argc, argv, "w:f:b:t:p:l:")) != -1) {
        switch (opt) {
            case 'w':
                cr.search_path = optarg;
                break;
            case 'f':
                cr.filename = optarg;
                criteria_count++;
                break;
            case 'b': {
                char *end;
                errno = 0;
                cr.filesize = strtol(optarg, &end, 10);
                if (errno != 0 || *end != '\0' || cr.filesize < 0) {
                    fprintf(stderr, "Invalid file size: %s\n", optarg);
                    usage(argv[0]);
                    return EXIT_FAILURE;
                }
                criteria_count++;
                break;
            }
            case 't':
                if (strlen(optarg) != 1 || !strchr("dsbcfpl", optarg[0])) {
                    fprintf(stderr, "Invalid file type: %s (use one of d,s,b,c,f,p,l)\n", optarg);
                    usage(argv[0]);
                    return EXIT_FAILURE;
                }
                cr.filetype = optarg[0];
                criteria_count++;
                break;
            case 'p':
                if (strlen(optarg) != 9) {
                    fprintf(stderr, "Permissions must be exactly 9 characters (e.g. rwxr-xr--)\n");
                    usage(argv[0]);
                    return EXIT_FAILURE;
                }
                cr.permissions = optarg;
                criteria_count++;
                break;
            case 'l': {
                char *end;
                errno = 0;
                cr.num_links = strtol(optarg, &end, 10);
                if (errno != 0 || *end != '\0' || cr.num_links < 0) {
                    fprintf(stderr, "Invalid link count: %s\n", optarg);
                    usage(argv[0]);
                    return EXIT_FAILURE;
                }
                criteria_count++;
                break;
            }
            default:
                usage(argv[0]);
                return EXIT_FAILURE;
        }
    }

    if (!cr.search_path) {
        fprintf(stderr, "Error: -w <path> is mandatory.\n");
        usage(argv[0]);
        return EXIT_FAILURE;
    }
    if (criteria_count == 0) {
        fprintf(stderr, "Error: at least one search criterion must be specified.\n");
        usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (stat(cr.search_path, &root_st) < 0) {
        fprintf(stderr, "Cannot access path '%s': %s\n", cr.search_path, strerror(errno));
        return EXIT_FAILURE;
    }
    if (!S_ISDIR(root_st.st_mode)) {
        fprintf(stderr, "'%s' is not a directory.\n", cr.search_path);
        return EXIT_FAILURE;
    }

    printf("%s\n", cr.search_path);

    found = 0;
    search(cr.search_path, 0, &found, &cr);

    if (g_interrupted) {
        fprintf(stderr, "\nSearch interrupted by user (CTRL-C). Exiting.\n");
        return EXIT_FAILURE;
    }

    if (found == 0) {
        printf("No file found\n");
    }

    return EXIT_SUCCESS;
}