#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include "shm.h"
#include "dispatcher.h"

// Check if the given source is in the high-priority list
static int is_priority_source(const char *source) {
    for (int i = 0; i < g_num_priority_sources; i++) {
        if (strcmp(g_priority_sources[i], source) == 0) {
            return 1; // It is a high-priority source
        }
    }
    return 0; // Not a high-priority source
}

// The main dispatcher process function
// It reads from Region A and routes messages to Region B and Region D
void run_dispatcher(void) {
    printf("[PID:%d] Dispatcher started.\n", getpid());
    fflush(stdout);

    int eof_rcvd[NUM_LEVELS]  = {0}; // Count of EOF markers received for each level
    int eof_fwded[NUM_LEVELS] = {0}; // Flag to track if we already forwarded the EOF for a level
    int levels_done           = 0;   // Count of levels that are completely finished

    // Keep running until all 4 levels are finished
    while (levels_done < NUM_LEVELS) {
        log_entry_t entry;
        
        // Try to get an entry from Region A (with a timeout)
        int rc = pop_region_a(&entry, g_args.timeout_sec);

        // If we waited too long without getting anything
        if (rc == ETIMEDOUT) {
            // Check if we actually received all the EOFs we need
            int all_done = 1;
            for (int l = 0; l < NUM_LEVELS; l++) {
                if (eof_rcvd[l] < g_region_a->total_readers) { 
                    all_done = 0; 
                    break; 
                }
            }
            if (all_done) {
                break; // Everything is done, exit the loop
            }
            continue; // Keep waiting
        }

        // Handle EOF markers sent by the reader processes
        if (entry.is_eof) {
            int l = entry.level_index;
            eof_rcvd[l]++;

            // Update the shared EOF count safely
            pthread_mutex_lock(&g_region_a->input_mutex);
            g_region_a->eof_count_per_level[l]++;
            pthread_mutex_unlock(&g_region_a->input_mutex);

            // If we have received an EOF from EVERY reader for this level
            if (eof_rcvd[l] == g_region_a->total_readers && !eof_fwded[l]) {
                // Create a single EOF marker to send to the Analyzer
                log_entry_t eof_fwd;
                memset(&eof_fwd, 0, sizeof(eof_fwd));
                eof_fwd.is_eof      = 1;
                eof_fwd.level_index = l;

                // Send the EOF marker to Region B
                push_region_b(l, &eof_fwd);

                // Tell the Analyzer workers that this level is finished
                pthread_mutex_lock(&g_region_b[l]->level_mutex);
                g_region_b[l]->eof_posted = 1;
                pthread_cond_broadcast(&g_region_b[l]->not_empty_b); // Wake up everyone
                pthread_mutex_unlock(&g_region_b[l]->level_mutex);

                eof_fwded[l] = 1;
                levels_done++; // One more level is completely done
            }
            continue; // Move to the next entry
        }

        // If it is a normal log entry, check if it is high-priority
        int high_priority = is_priority_source(entry.source);
        if (high_priority) {
            // Send a copy to the high-priority buffer (Region D)
            push_region_d(&entry);
        }

        // Route the entry to its correct severity buffer in Region B
        push_region_b(entry.level_index, &entry);

        printf("[PID:%d] Routed entry to %s buffer. High-priority: %s (source: %s)\n",
               getpid(), level_name[entry.level_index],
               high_priority ? "YES" : "NO", entry.source);
        fflush(stdout);
    }

    // Tell the Aggregator that no more high-priority messages are coming
    pthread_mutex_lock(&g_region_d->priority_mutex);
    g_region_d->dispatcher_done = 1;
    pthread_cond_broadcast(&g_region_d->not_empty_d);
    pthread_mutex_unlock(&g_region_d->priority_mutex);

    printf("[PID:%d] All EOF markers forwarded to Region B. Exiting.\n", getpid());
    fflush(stdout);
}
