#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>
#include "shm.h"
#include "aggregator.h"

// Helper function used to sort the levels from highest score to lowest score
static int cmp_desc(const void *a, const void *b) {
    const level_result_t *la = (const level_result_t *)a;
    const level_result_t *lb = (const level_result_t *)b;
    if (lb->total_weighted_score > la->total_weighted_score) return  1;
    if (lb->total_weighted_score < la->total_weighted_score) return -1;
    return 0;
}

// Global variable to hold the final high-priority score
static double g_hp_score = 0.0;

// This thread runs in the background and constantly empties Region D
// We do this so the Dispatcher doesn't get stuck if Region D fills up quickly
static void *drain_thread_fn(void *arg) {
    (void)arg; // Prevent unused parameter warning
    double hp_score = 0.0;
    log_entry_t e;

    pthread_mutex_lock(&g_region_d->priority_mutex);
    
    // Keep reading until the Dispatcher says it is finished
    while (1) {
        while (g_region_d->count == 0) {
            // If empty and dispatcher is done, we can exit
            if (g_region_d->dispatcher_done) {
                pthread_mutex_unlock(&g_region_d->priority_mutex);
                g_hp_score = hp_score; // Save the final score
                return NULL;
            }
            pthread_cond_wait(&g_region_d->not_empty_d, &g_region_d->priority_mutex);
        }
        
        // Take an entry from Region D
        e = g_region_d->entries[g_region_d->head];
        g_region_d->head = (g_region_d->head + 1) % g_region_d->capacity;
        g_region_d->count--;
        
        // Wake up the Dispatcher
        pthread_cond_signal(&g_region_d->not_full_d);
        pthread_mutex_unlock(&g_region_d->priority_mutex);

        // Calculate the score for this high-priority message
        int wt = level_weight[e.level_index];
        for (int k = 0; k < g_args.num_keywords; k++) {
            int raw = 0;
            int klen = (int)strlen(g_args.keywords[k]);
            if (klen > 0) {
                for (int i = 0; e.message[i] != '\0'; i++) {
                    if (strncmp(e.message + i, g_args.keywords[k], (size_t)klen) == 0) {
                        raw++;
                    }
                }
            }
            hp_score += (double)raw * wt;
        }

        pthread_mutex_lock(&g_region_d->priority_mutex);
    }
}

// Create the human-readable text output file
static void write_text_output(const char *path,
                               level_result_t *sorted,
                               double total_weighted,
                               double hp_score,
                               int    num_files) {
    FILE *f = fopen(path, "w");
    if (!f) { 
        perror("Failed to open text output file"); 
        return; 
    }

    // Print the list of keywords
    fprintf(f, "KEYWORD_LIST: ");
    for (int k = 0; k < g_args.num_keywords; k++) {
        fprintf(f, "%s%s", g_args.keywords[k],
                k < g_args.num_keywords - 1 ? "," : "");
    }
    fprintf(f, "\n");
    
    // Print general summary
    fprintf(f, "FILES: %d\n", num_files);
    fprintf(f, "TOTAL_WEIGHTED_SCORE: %.1f\n", total_weighted);
    fprintf(f, "HIGH_PRIORITY_SCORE: %.1f\n\n", hp_score);

    // Print the table header for severity levels
    fprintf(f, "# Levels sorted by total_weighted_score DESC\n");
    fprintf(f, "%-7s  %7s  %14s", "LEVEL", "ENTRIES", "WEIGHTED_SCORE");
    for (int k = 0; k < g_args.num_keywords; k++) {
        fprintf(f, "  %10s", g_args.keywords[k]);
    }
    fprintf(f, "\n");

    // Print the data for each level
    for (int i = 0; i < NUM_LEVELS; i++) {
        fprintf(f, "%-7s  %7ld  %14.1f",
                sorted[i].level,
                sorted[i].total_entries,
                sorted[i].total_weighted_score);
        for (int k = 0; k < g_args.num_keywords; k++) {
            fprintf(f, "  %10.1f", sorted[i].per_keyword_score[k]);
        }
        fprintf(f, "\n");
    }

    // Print the top 3 sources for each level
    fprintf(f, "\n# Top-3 sources per level\n");
    for (int i = 0; i < NUM_LEVELS; i++) {
        fprintf(f, "%-7s", sorted[i].level);
        for (int t = 0; t < 3; t++) {
            if (sorted[i].top_source[t][0] != '\0') {
                fprintf(f, "  %s:%ld", sorted[i].top_source[t],
                        sorted[i].top_source_hits[t]);
            }
        }
        fprintf(f, "\n");
    }

    // Print how much each worker thread contributed
    fprintf(f, "\n# Per-thread contributions (weighted score)\n");
    for (int i = 0; i < NUM_LEVELS; i++) {
        fprintf(f, "%-7s", sorted[i].level);
        for (int w = 0; w < g_args.worker_threads; w++) {
            fprintf(f, "  thread_%d:%.1f", w,
                    sorted[i].per_thread_score[w]);
        }
        fprintf(f, "\n");
    }

    fclose(f);
}

// Create the binary output file
static void write_binary_output(const char *path,
                                 level_result_t *sorted,
                                 double total_weighted,
                                 double hp_score) {
    // Write to a temporary file first to prevent corruption
    char tmp_path[MAX_PATH_LEN + 8];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    FILE *f = fopen(tmp_path, "wb");
    if (!f) { 
        perror("Failed to open binary temporary file"); 
        return; 
    }

    // Create the required binary header
    bin_header_t hdr = {
        .magic                  = 0xC5E3440B, // Required magic number
        .version                = 1,
        .num_levels             = NUM_LEVELS,
        .num_keywords           = (uint32_t)g_args.num_keywords,
        .total_weighted         = total_weighted,
        .high_priority_weighted = hp_score
    };

    // Write header
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1) {
        fprintf(stderr, "Failed to write binary header\n");
        fclose(f); 
        return;
    }
    
    // Write the level results array
    for (int i = 0; i < NUM_LEVELS; i++) {
        if (fwrite(&sorted[i], sizeof(level_result_t), 1, f) != 1) {
            fprintf(stderr, "Failed to write binary level %d\n", i);
            fclose(f); 
            return;
        }
    }
    fclose(f);

    // Atomically rename the temporary file to the final file name
    if (rename(tmp_path, path) != 0) {
        perror("Failed to rename binary file");
    }
}

// The main aggregator process function
void run_aggregator(void) {
    printf("[PID:%d] Aggregator started. Waiting for %d levels...\n",
           getpid(), NUM_LEVELS);
    fflush(stdout);

    // Start draining Region D immediately in the background
    pthread_t drain_tid;
    pthread_create(&drain_tid, NULL, drain_thread_fn, NULL);

    // Wait for all 4 Analyzer processes to signal that they are done
    for (int i = 0; i < NUM_LEVELS; i++) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += g_args.timeout_sec;
        
        // Wait with a timeout
        int rc = sem_timedwait(&g_region_c->level_sem[i], &ts);
        if (rc != 0) {
            fprintf(stderr, "[PID:%d] Aggregator: timeout waiting for level %s\n",
                    getpid(), level_name[i]);
        } else {
            printf("[PID:%d] %s result received.\n", getpid(), level_name[i]);
            fflush(stdout);
        }
    }

    // Wait for the background drain thread to finish and get its score
    pthread_join(drain_tid, NULL);
    double hp_score = g_hp_score;

    // Copy the results from Region C so we can safely sort them
    level_result_t sorted[NUM_LEVELS];
    pthread_mutex_lock(&g_region_c->result_mutex);
    for (int i = 0; i < NUM_LEVELS; i++) {
        sorted[i] = g_region_c->results[i];
    }
    g_region_c->high_priority_score = hp_score;
    pthread_mutex_unlock(&g_region_c->result_mutex);

    // Sort the levels from highest score to lowest score
    qsort(sorted, NUM_LEVELS, sizeof(level_result_t), cmp_desc);

    // Calculate the total score across all levels
    double total_weighted = 0.0;
    for (int i = 0; i < NUM_LEVELS; i++) {
        total_weighted += sorted[i].total_weighted_score;
    }

    printf("[PID:%d] All results received. Writing output files...\n", getpid());
    fflush(stdout);

    // Create the final output files
    write_text_output(g_args.output_file, sorted, total_weighted, hp_score, g_num_files);
    write_binary_output(g_args.binary_file, sorted, total_weighted, hp_score);

    printf("[PID:%d] Output files written: %s, %s\n",
           getpid(), g_args.output_file, g_args.binary_file);
    printf("[PID:%d] Aggregator exiting.\n", getpid());
    fflush(stdout);
}
