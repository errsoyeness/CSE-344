#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/syscall.h>
#include <errno.h>
#include "shm.h"
#include "analyzer.h"

// Global variables for this specific Analyzer process
static int            g_level_idx;        // Severity level index (0-3)
static int            g_num_workers;      // Number of worker threads
static pthread_key_t  g_tls_key;          // Key for Thread-Local Storage
static pthread_barrier_t g_barrier;       // Barrier to synchronize threads at the end

// Keep track of how many times each source appears in the logs
#define MAX_UNIQUE_SOURCES 1024
typedef struct { char src[MAX_SOURCE_LEN]; long hits; } src_hit_t;
static src_hit_t      g_src_hits[MAX_UNIQUE_SOURCES];
static int            g_src_count = 0;
static pthread_mutex_t g_src_mtx  = PTHREAD_MUTEX_INITIALIZER;

// Global counters for all threads in this Analyzer process
static long   g_total_entries   = 0;
static double g_total_wscore    = 0.0;
static pthread_mutex_t g_total_mtx = PTHREAD_MUTEX_INITIALIZER;

// Keep track of the OS Thread IDs (TID) to find the one with the lowest TID
static pid_t g_worker_tids[MAX_WORKERS];
static int   g_worker_count = 0;
static pthread_mutex_t g_tid_mtx = PTHREAD_MUTEX_INITIALIZER;

// Save a thread's TID and give it an index number
static int register_worker_tid(pid_t tid) {
    pthread_mutex_lock(&g_tid_mtx);
    int idx = g_worker_count++;
    g_worker_tids[idx] = tid;
    pthread_mutex_unlock(&g_tid_mtx);
    return idx;
}

// Find how many times a keyword appears in a message, even if they overlap
static int count_overlapping(const char *msg, const char *kw) {
    int count = 0;
    int klen  = (int)strlen(kw);
    if (klen == 0) return 0;
    
    // Move forward 1 character at a time to find overlapping words
    for (int i = 0; msg[i] != '\0'; i++) {
        if (strncmp(msg + i, kw, (size_t)klen) == 0) {
            count++;
        }
    }
    return count;
}

// Add hits to a specific source in our tracker
static void update_source_hits(const char *src, long hits) {
    pthread_mutex_lock(&g_src_mtx);
    
    // If we already saw this source, just add the hits
    for (int i = 0; i < g_src_count; i++) {
        if (strcmp(g_src_hits[i].src, src) == 0) {
            g_src_hits[i].hits += hits;
            pthread_mutex_unlock(&g_src_mtx);
            return;
        }
    }
    
    // If it is a new source, add it to the list
    if (g_src_count < MAX_UNIQUE_SOURCES) {
        strncpy(g_src_hits[g_src_count].src, src, MAX_SOURCE_LEN - 1);
        g_src_hits[g_src_count].hits = hits;
        g_src_count++;
    }
    pthread_mutex_unlock(&g_src_mtx);
}

// This function runs automatically when a worker thread finishes.
// It transfers the thread's private scores into the shared Region C.
static void tls_destructor(void *data) {
    if (!data) return;
    double *my_scores = (double *)data;

    // Find this thread's index using its TID
    pid_t my_tid = (pid_t)syscall(SYS_gettid);
    int   my_idx = -1;
    pthread_mutex_lock(&g_tid_mtx);
    for (int i = 0; i < g_worker_count; i++) {
        if (g_worker_tids[i] == my_tid) { 
            my_idx = i; 
            break; 
        }
    }
    pthread_mutex_unlock(&g_tid_mtx);

    // Safely write the scores to Region C
    pthread_mutex_lock(&g_region_c->result_mutex);
    for (int k = 0; k < g_args.num_keywords; k++) {
        g_region_c->results[g_level_idx].per_keyword_score[k] += my_scores[k];
        if (my_idx >= 0) {
            g_region_c->results[g_level_idx].per_thread_score[my_idx] += my_scores[k];
        }
    }
    pthread_mutex_unlock(&g_region_c->result_mutex);

    // Free the private memory
    free(my_scores);
}

// Arguments given to each worker thread
typedef struct { int worker_idx; } worker_arg_t;

// The main function for each worker thread
static void *worker_fn(void *arg) {
    worker_arg_t *wa  = (worker_arg_t *)arg;
    int           idx = wa->worker_idx;
    free(wa);

    // Get and register the OS Thread ID
    pid_t my_tid = (pid_t)syscall(SYS_gettid);
    register_worker_tid(my_tid);

    printf("[PID:%d][TID:%d] Worker %d started.\n",
           getpid(), (int)my_tid, idx);
    fflush(stdout);

    // Allocate private memory for this thread's scores
    double *my_scores = calloc((size_t)g_args.num_keywords, sizeof(double));
    if (!my_scores) { 
        perror("calloc failed"); 
        return NULL; 
    }
    pthread_setspecific(g_tls_key, my_scores);

    long   entries_done = 0;
    double wscore       = 0.0;
    int    wt           = level_weight[g_level_idx];

    log_entry_t entry;
    
    // Read from Region B until we see the EOF marker
    while (pop_region_b(g_level_idx, &entry) == 0) {
        if (entry.is_eof) break;

        entries_done++;
        long entry_hits = 0;

        // Search for all keywords in the message
        for (int k = 0; k < g_args.num_keywords; k++) {
            int raw = count_overlapping(entry.message, g_args.keywords[k]);
            double score_k = (double)raw * wt; // Multiply by the severity weight
            my_scores[k] += score_k;
            wscore       += score_k;
            entry_hits   += raw;
        }

        // If we found any keywords, update the source counter
        if (entry_hits > 0) {
            update_source_hits(entry.source, entry_hits);
        }
    }

    // Add this thread's totals to the global counters
    pthread_mutex_lock(&g_total_mtx);
    g_total_entries += entries_done;
    g_total_wscore  += wscore;
    pthread_mutex_unlock(&g_total_mtx);

    printf("[PID:%d][TID:%d] Worker %d done. Entries: %ld, Weighted score: %.1f\n",
           getpid(), (int)my_tid, idx, entries_done, wscore);
    fflush(stdout);

    // Wait here until all worker threads finish processing their entries
    pthread_barrier_wait(&g_barrier);

    // Only the thread with the lowest TID will write the final summary
    pid_t lowest_tid = my_tid;
    pthread_mutex_lock(&g_tid_mtx);
    for (int i = 0; i < g_worker_count; i++) {
        if (g_worker_tids[i] < lowest_tid) {
            lowest_tid = g_worker_tids[i];
        }
    }
    pthread_mutex_unlock(&g_tid_mtx);

    if (my_tid == lowest_tid) {
        printf("[PID:%d][TID:%d] ** Reporting thread (lowest TID). Level: %s **\n",
               getpid(), (int)my_tid, level_name[g_level_idx]);
        printf("[PID:%d][TID:%d]    Total entries: %ld | Total weighted score: %.1f\n",
               getpid(), (int)my_tid, g_total_entries, g_total_wscore);
        fflush(stdout);

        // Write the final summary to Region C
        pthread_mutex_lock(&g_region_c->result_mutex);
        level_result_t *res = &g_region_c->results[g_level_idx];
        res->total_entries        = g_total_entries;
        res->total_weighted_score = g_total_wscore;

        // Find the top 3 sources that had the most hits
        for (int t = 0; t < 3 && t < g_src_count; t++) {
            int best = t;
            for (int j = t + 1; j < g_src_count; j++) {
                if (g_src_hits[j].hits > g_src_hits[best].hits) {
                    best = j;
                }
            }
            
            // Swap the best one into the current position
            src_hit_t tmp = g_src_hits[t];
            g_src_hits[t] = g_src_hits[best];
            g_src_hits[best] = tmp;

            strncpy(res->top_source[t], g_src_hits[t].src, MAX_SOURCE_LEN - 1);
            res->top_source_hits[t] = g_src_hits[t].hits;
        }
        res->ready = 1;
        pthread_mutex_unlock(&g_region_c->result_mutex);
    }

    // When the thread exits, the TLS destructor will automatically run
    return NULL;
}

// Start the Analyzer process
void run_analyzer(int level_index) {
    g_level_idx   = level_index;
    g_num_workers = g_args.worker_threads;

    printf("[PID:%d] Analyzer %s started. Workers: %d\n",
           getpid(), level_name[level_index], g_num_workers);
    fflush(stdout);

    // Create the Thread-Local Storage key and tell it to use our destructor
    pthread_key_create(&g_tls_key, tls_destructor);

    // Initialize the barrier for the workers
    pthread_barrier_init(&g_barrier, NULL, (unsigned)g_num_workers);

    // Create the worker threads
    pthread_t *tids = malloc((size_t)g_num_workers * sizeof(pthread_t));
    if (!tids) { 
        perror("malloc failed"); 
        exit(1); 
    }

    for (int i = 0; i < g_num_workers; i++) {
        worker_arg_t *wa = malloc(sizeof(worker_arg_t));
        if (!wa) { 
            perror("malloc failed"); 
            exit(1); 
        }
        wa->worker_idx = i;
        pthread_create(&tids[i], NULL, worker_fn, wa);
    }

    // Wait for all workers to finish. 
    // This ensures that all TLS destructors have fully executed.
    for (int i = 0; i < g_num_workers; i++) {
        pthread_join(tids[i], NULL);
    }
    free(tids);

    // Tell the Aggregator that this Analyzer is completely done
    sem_post(&g_region_c->level_sem[level_index]);

    // Clean up
    pthread_barrier_destroy(&g_barrier);
    pthread_key_delete(g_tls_key);
    pthread_mutex_destroy(&g_src_mtx);
    pthread_mutex_destroy(&g_total_mtx);
    pthread_mutex_destroy(&g_tid_mtx);

    printf("[PID:%d] Analyzer %s exiting.\n", getpid(), level_name[level_index]);
    fflush(stdout);
}
