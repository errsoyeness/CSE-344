#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include "shm.h"

// Define the weights and names for the 4 severity levels
const int   level_weight[NUM_LEVELS] = {4, 3, 2, 1};
const char *level_name[NUM_LEVELS]   = {"ERROR", "WARN", "INFO", "DEBUG"};

// Global variables for shared memory pointers and program data
region_a_t *g_region_a                          = NULL;
region_b_t *g_region_b[NUM_LEVELS]              = {NULL};
region_c_t *g_region_c                          = NULL;
region_d_t *g_region_d                          = NULL;
args_t      g_args;
char        g_log_files[MAX_FILES][MAX_PATH_LEN];
int         g_num_files                         = 0;
char        g_priority_sources[MAX_SOURCES][MAX_SOURCE_LEN];
int         g_num_priority_sources              = 0;
int         g_reader_pipe_write[MAX_FILES];
int         g_reader_pipe_read[MAX_FILES];
volatile sig_atomic_t g_shutdown_watchdog       = 0;
volatile sig_atomic_t g_sigint_received         = 0;

// Helper function to allocate shared memory
static void *do_mmap(size_t size) {
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                   MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { 
        perror("mmap failed"); 
        return NULL; 
    }
    memset(p, 0, size);
    return p;
}

// Helper function to initialize a process-shared mutex
static int ps_mutex_init(pthread_mutex_t *m) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
    int r = pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
    return r;
}

// Helper function to initialize a process-shared condition variable
static int ps_cond_init(pthread_cond_t *c) {
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
    int r = pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
    return r;
}

// Function to create and initialize all shared memory regions
int init_shared_memory(void) {
    // Initialize Region A (Dispatcher Input Queue)
    size_t sa = sizeof(region_a_t) + (size_t)g_args.cap_a * sizeof(log_entry_t);
    g_region_a = do_mmap(sa);
    if (!g_region_a) return -1;
    g_region_a->capacity = g_args.cap_a;
    g_region_a->total_readers = g_num_files;
    
    if (ps_mutex_init(&g_region_a->input_mutex) ||
        ps_cond_init(&g_region_a->not_full_a)   ||
        ps_cond_init(&g_region_a->not_empty_a)) { 
        perror("Region A init failed"); 
        return -1; 
    }

    // Initialize Region B (Per-Level Analysis Buffers)
    size_t sb = sizeof(region_b_t) + (size_t)g_args.cap_b * sizeof(log_entry_t);
    for (int i = 0; i < NUM_LEVELS; i++) {
        g_region_b[i] = do_mmap(sb);
        if (!g_region_b[i]) return -1;
        g_region_b[i]->capacity = g_args.cap_b;
        
        if (ps_mutex_init(&g_region_b[i]->level_mutex) ||
            ps_cond_init(&g_region_b[i]->not_full_b)   ||
            ps_cond_init(&g_region_b[i]->not_empty_b)) { 
            perror("Region B init failed"); 
            return -1; 
        }
    }

    // Initialize Region C (Results Area)
    g_region_c = do_mmap(sizeof(region_c_t));
    if (!g_region_c) return -1;
    if (ps_mutex_init(&g_region_c->result_mutex) ||
        ps_cond_init(&g_region_c->result_ready)) { 
        perror("Region C init failed"); 
        return -1; 
    }
    
    for (int i = 0; i < NUM_LEVELS; i++) {
        if (sem_init(&g_region_c->level_sem[i], 1, 0)) { 
            perror("Semaphore init failed"); 
            return -1; 
        }
        strncpy(g_region_c->results[i].level, level_name[i], 7);
    }

    // Initialize Region D (High-Priority Buffer)
    size_t sd = sizeof(region_d_t) + (size_t)g_args.cap_d * sizeof(log_entry_t);
    g_region_d = do_mmap(sd);
    if (!g_region_d) return -1;
    g_region_d->capacity = g_args.cap_d;
    
    if (ps_mutex_init(&g_region_d->priority_mutex) ||
        ps_cond_init(&g_region_d->not_full_d)       ||
        ps_cond_init(&g_region_d->not_empty_d)) { 
        perror("Region D init failed"); 
        return -1; 
    }

    return 0;
}

// Function to clean up and destroy all shared memory regions
void destroy_shared_memory(void) {
    if (g_region_a) {
        pthread_mutex_destroy(&g_region_a->input_mutex);
        pthread_cond_destroy(&g_region_a->not_full_a);
        pthread_cond_destroy(&g_region_a->not_empty_a);
        munmap(g_region_a, sizeof(region_a_t) + (size_t)g_args.cap_a * sizeof(log_entry_t));
        g_region_a = NULL;
    }
    
    for (int i = 0; i < NUM_LEVELS; i++) {
        if (g_region_b[i]) {
            pthread_mutex_destroy(&g_region_b[i]->level_mutex);
            pthread_cond_destroy(&g_region_b[i]->not_full_b);
            pthread_cond_destroy(&g_region_b[i]->not_empty_b);
            munmap(g_region_b[i], sizeof(region_b_t) + (size_t)g_args.cap_b * sizeof(log_entry_t));
            g_region_b[i] = NULL;
        }
    }
    
    if (g_region_c) {
        pthread_mutex_destroy(&g_region_c->result_mutex);
        pthread_cond_destroy(&g_region_c->result_ready);
        for (int i = 0; i < NUM_LEVELS; i++) {
            sem_destroy(&g_region_c->level_sem[i]);
        }
        munmap(g_region_c, sizeof(region_c_t));
        g_region_c = NULL;
    }
    
    if (g_region_d) {
        pthread_mutex_destroy(&g_region_d->priority_mutex);
        pthread_cond_destroy(&g_region_d->not_full_d);
        pthread_cond_destroy(&g_region_d->not_empty_d);
        munmap(g_region_d, sizeof(region_d_t) + (size_t)g_args.cap_d * sizeof(log_entry_t));
        g_region_d = NULL;
    }
}

// Put a log entry into Region A
void push_region_a(log_entry_t *e) {
    pthread_mutex_lock(&g_region_a->input_mutex);
    
    // Wait if the buffer is full
    while (g_region_a->count == g_region_a->capacity) {
        pthread_cond_wait(&g_region_a->not_full_a, &g_region_a->input_mutex);
    }
        
    g_region_a->entries[g_region_a->tail] = *e;
    g_region_a->tail = (g_region_a->tail + 1) % g_region_a->capacity;
    g_region_a->count++;
    
    // Wake up the dispatcher
    pthread_cond_signal(&g_region_a->not_empty_a);
    pthread_mutex_unlock(&g_region_a->input_mutex);
}

// Get a log entry from Region A (with a timeout)
int pop_region_a(log_entry_t *out, int timeout_sec) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_sec;
    
    pthread_mutex_lock(&g_region_a->input_mutex);
    
    // Wait if the buffer is empty
    while (g_region_a->count == 0) {
        int rc = pthread_cond_timedwait(&g_region_a->not_empty_a,
                                        &g_region_a->input_mutex, &ts);
        if (rc == ETIMEDOUT) {
            pthread_mutex_unlock(&g_region_a->input_mutex);
            return ETIMEDOUT;
        }
    }
    
    *out = g_region_a->entries[g_region_a->head];
    g_region_a->head = (g_region_a->head + 1) % g_region_a->capacity;
    g_region_a->count--;
    
    // Wake up the readers
    pthread_cond_signal(&g_region_a->not_full_a);
    pthread_mutex_unlock(&g_region_a->input_mutex);
    
    return 0;
}

// Put a log entry into Region B based on its level
void push_region_b(int level, log_entry_t *e) {
    region_b_t *rb = g_region_b[level];
    pthread_mutex_lock(&rb->level_mutex);
    
    // Wait if the buffer is full
    while (rb->count == rb->capacity) {
        pthread_cond_wait(&rb->not_full_b, &rb->level_mutex);
    }
        
    rb->entries[rb->tail] = *e;
    rb->tail = (rb->tail + 1) % rb->capacity;
    rb->count++;
    
    // Wake up the analyzer workers
    pthread_cond_signal(&rb->not_empty_b);
    pthread_mutex_unlock(&rb->level_mutex);
}

// Get a log entry from Region B. Returns -1 if EOF is reached.
int pop_region_b(int level, log_entry_t *out) {
    region_b_t *rb = g_region_b[level];
    pthread_mutex_lock(&rb->level_mutex);
    
    // Wait if the buffer is empty
    while (rb->count == 0) {
        if (rb->eof_posted) {
            pthread_mutex_unlock(&rb->level_mutex);
            return -1; // EOF reached and buffer is empty
        }
        pthread_cond_wait(&rb->not_empty_b, &rb->level_mutex);
    }
    
    *out = rb->entries[rb->head];
    rb->head = (rb->head + 1) % rb->capacity;
    rb->count--;
    
    // Wake up the dispatcher
    pthread_cond_signal(&rb->not_full_b);
    pthread_mutex_unlock(&rb->level_mutex);
    
    return 0;
}

// Put a log entry into Region D (for high priority messages)
void push_region_d(log_entry_t *e) {
    pthread_mutex_lock(&g_region_d->priority_mutex);
    
    // Wait if the buffer is full
    while (g_region_d->count == g_region_d->capacity) {
        pthread_cond_wait(&g_region_d->not_full_d, &g_region_d->priority_mutex);
    }
        
    g_region_d->entries[g_region_d->tail] = *e;
    g_region_d->tail = (g_region_d->tail + 1) % g_region_d->capacity;
    g_region_d->count++;
    
    // Wake up the aggregator
    pthread_cond_signal(&g_region_d->not_empty_d);
    pthread_mutex_unlock(&g_region_d->priority_mutex);
}

// Convert a level string to an integer index
int parse_level(const char *s) {
    if (strcmp(s, "ERROR") == 0) return LEVEL_ERROR;
    if (strcmp(s, "WARN")  == 0) return LEVEL_WARN;
    if (strcmp(s, "INFO")  == 0) return LEVEL_INFO;
    if (strcmp(s, "DEBUG") == 0) return LEVEL_DEBUG;
    return -1;
}
