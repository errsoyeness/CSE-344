#include "procSearch.h"

static void sort_names(char names[][NAME_MAX + 1], int nc) {
    for (int i = 0; i < nc - 1; i++)
        for (int j = i + 1; j < nc; j++)
            if (strcmp(names[i], names[j]) > 0) { /* swap if out of order */
                char tmp[NAME_MAX + 1];
                strcpy(tmp, names[i]);
                strcpy(names[i], names[j]);
                strcpy(names[j], tmp);
            }
}

static void make_indent(char *buf, int depth) {
    int dashes = 2 + (depth - 1) * 6 + 6; /* root-level=8, each deeper level +6 */
    buf[0] = '|';                          /* always starts with | */
    for (int i = 0; i < dashes; i++)
        buf[i + 1] = '-';
    buf[dashes + 1] = '\0';
}

static int subtree_has_match(const char *dirpath) {
    size_t dlen = strlen(dirpath);
    for (MatchNode *m = match_head; m; m = m->next)
        if (strncmp(m->path, dirpath, dlen) == 0 && m->path[dlen] == '/')
            return 1; /* found a match whose path starts with dirpath/ */
    return 0;
}

static void print_subtree(const char *dir, int depth) {
    DIR *dp = opendir(dir);
    if (!dp) return;

    char names[4096][NAME_MAX + 1];
    int  nc = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL && nc < 4096) { /* collect all entry names */
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        strncpy(names[nc], ent->d_name, NAME_MAX);
        names[nc++][NAME_MAX] = '\0';
    }
    closedir(dp);
    sort_names(names, nc); /* sort alphabetically */

    char indent[256];
    for (int i = 0; i < nc; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir, names[i]); /* build full path */
        struct stat st;
        if (stat(full, &st) < 0) continue; /* skip unreadable entries */
        make_indent(indent, depth);         /* build indent string for this depth */

        if (S_ISDIR(st.st_mode)) {
            if (subtree_has_match(full)) {          /* only print dirs that have matches */
                printf("%s %s\n", indent, names[i]);
                print_subtree(full, depth + 1);     /* recurse one level deeper */
            }
        } else if (S_ISREG(st.st_mode)) {
            for (MatchNode *m = match_head; m; m = m->next)
                if (strcmp(m->path, full) == 0) {   /* check if this file matched */
                    printf("%s %s (%ld bytes) [Worker %d]\n",
                           indent, names[i], m->size,
                           (int)worker_pids[m->worker_idx]);
                    break; /* each path appears at most once */
                }
        }
    }
}

void print_tree(const char *root) {
    printf("%s\n", root); /* first line is always the root path */

    DIR *dp = opendir(root);
    if (!dp) return;
    char names[4096][NAME_MAX + 1];
    int  nc = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL && nc < 4096) { /* collect root entries */
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        strncpy(names[nc], ent->d_name, NAME_MAX);
        names[nc++][NAME_MAX] = '\0';
    }
    closedir(dp);
    sort_names(names, nc);

    for (int i = 0; i < nc; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", root, names[i]);
        struct stat st;
        if (stat(full, &st) < 0) continue;
        if (!S_ISDIR(st.st_mode)) continue;         /* skip non-directories at root level */
        if (!subtree_has_match(full)) continue;     /* skip dirs with no matches */
        printf("|-- %s\n", names[i]);               /* root-level dirs use |-- prefix */
        print_subtree(full, 1);                     /* depth starts at 1 inside them */
    }
}
