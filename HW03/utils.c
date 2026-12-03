#include "utils.h"
#include <getopt.h>

// Helper that ensures multiple processes prints lines effectively without tearing characters
void log_msg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    // Lock stdout object guaranteeing exclusively assigned writing windows
    flockfile(stdout);
    fprintf(stdout, "[PID:%d] ", getpid());
    vfprintf(stdout, fmt, ap);
    fprintf(stdout, "\n");
    fflush(stdout);
    funlockfile(stdout);
    va_end(ap);
}

// Map user inputs from bash command physically loading config structures internally
int parse_args(int argc, char **argv, Config *cfg) {
    int opt;
    // Track 9 distinct setup parameters resolving exactly 0x1FF 
    int flags = 0; 

    memset(cfg, 0, sizeof(Config));

    while ((opt = getopt(argc, argv, "f:w:l:s:c:d:r:i:o:")) != -1) {
        switch (opt) {
        case 'f': cfg->num_floors    = atoi(optarg); flags |= (1 << 0); break;
        case 'w': cfg->wc_per_floor  = atoi(optarg); flags |= (1 << 1); break;
        case 'l': cfg->lc_per_floor  = atoi(optarg); flags |= (1 << 2); break;
        case 's': cfg->sp_per_floor  = atoi(optarg); flags |= (1 << 3); break;
        case 'c': cfg->floor_cap     = atoi(optarg); flags |= (1 << 4); break;
        case 'd': cfg->deliv_cap     = atoi(optarg); flags |= (1 << 5); break;
        case 'r': cfg->repos_cap     = atoi(optarg); flags |= (1 << 6); break;
        case 'i': strncpy(cfg->infile,  optarg, 255); flags |= (1 << 7); break;
        case 'o': strncpy(cfg->outfile, optarg, 255); flags |= (1 << 8); break;
        default:
            fprintf(stderr,
                "Usage: %s -f N -w N -l N -s N -c N -d N -r N -i file -o file\n",
                argv[0]);
            return -1;
        }
    }

    if (flags != 0x1FF) {
        fprintf(stderr, "Error: All 9 parameters (-f -w -l -s -c -d -r -i -o) are mandatory.\n");
        return -1;
    }

    // Catch absurd boundaries safely avoiding segmentation faults subsequently
    if (cfg->num_floors < 1)    { fprintf(stderr, "Error: num_floors >= 1\n");            return -1; }
    if (cfg->wc_per_floor < 1)  { fprintf(stderr, "Error: word_carriers >= 1\n");          return -1; }
    if (cfg->lc_per_floor < 1)  { fprintf(stderr, "Error: letter_carriers >= 1\n");        return -1; }
    if (cfg->sp_per_floor < 1)  { fprintf(stderr, "Error: sorting_processes >= 1\n");      return -1; }
    if (cfg->floor_cap < 1)     { fprintf(stderr, "Error: floor_capacity >= 1\n");         return -1; }
    if (cfg->deliv_cap < 1)     { fprintf(stderr, "Error: delivery_capacity > 0\n");       return -1; }
    if (cfg->repos_cap < 1)     { fprintf(stderr, "Error: reposition_capacity > 0\n");     return -1; }
    if (cfg->num_floors > MAX_FLOORS) { fprintf(stderr, "Error: too many floors\n");       return -1; }
    if (access(cfg->infile, R_OK) != 0) {
        fprintf(stderr, "Error: Input file '%s' not readable\n", cfg->infile);
        return -1;
    }
    return 0;
}

// Convert input files directly generating word objects within memory
int read_input(const char *path, Word *words, int *count) {
    FILE *f = fopen(path, "r");
    if (!f) { perror("fopen input"); return -1; }

    *count = 0;
    char line[512];
    
    // Process text documents completely filtering empty inputs
    while (fgets(line, sizeof(line), f)) {
        int blank = 1;
        for (int i = 0; line[i]; i++) {
            if (line[i] != ' ' && line[i] != '\t' && line[i] != '\n' && line[i] != '\r') {
                blank = 0; break;
            }
        }
        if (blank) continue;

        Word *w = &words[*count];
        memset(w, 0, sizeof(Word));

        if (sscanf(line, "%d %63s %d", &w->word_id, w->original, &w->sorting_floor) != 3) {
            fprintf(stderr, "Error: Invalid input line: %s", line);
            fclose(f);
            return -1;
        }

        w->len = (int)strlen(w->original);
        w->arrival_floor = -1;

        // Propagate metadata into sub-characters seamlessly
        for (int i = 0; i < w->len; i++) {
            w->chars[i].word_id        = w->word_id;
            w->chars[i].character      = w->original[i];
            w->chars[i].original_index = i;
            w->chars[i].source_floor   = -1;
            w->chars[i].dest_floor     = w->sorting_floor;
            w->chars[i].claimed        = 0;
            w->chars[i].delivered      = 0;
            w->chars[i].carrier_idx    = -1;
        }

        (*count)++;
        if (*count >= MAX_WORDS) break;
    }
    fclose(f);
    return 0;
}

// Store results locally utilizing structural ordering defined inherently by constraints
int write_output(const char *path, Word *words, int count) {
    int idx[MAX_WORDS];
    for (int i = 0; i < count; i++) idx[i] = i;

    // Apply basic Insertion Sort handling ID formatting smoothly
    for (int i = 1; i < count; i++) {
        int key = idx[i];
        int j = i - 1;
        while (j >= 0) {
            Word *a = &words[idx[j]];
            Word *b = &words[key];
            if (a->sorting_floor > b->sorting_floor ||
                (a->sorting_floor == b->sorting_floor && a->word_id > b->word_id)) {
                idx[j + 1] = idx[j];
                j--;
            } else {
                break;
            }
        }
        idx[j + 1] = key;
    }

    // Write output
    FILE *f = fopen(path, "w");
    if (!f) { perror("fopen output"); return -1; }

    for (int i = 0; i < count; i++) {
        Word *w = &words[idx[i]];
        fprintf(f, "%d %s %d\n", w->word_id, w->original, w->sorting_floor);
    }
    
    fclose(f);
    return 0;
}
