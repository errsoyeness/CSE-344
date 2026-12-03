#ifndef SHM_H
#define SHM_H

#include <pthread.h>
#include <semaphore.h>
#include <sys/types.h>
#include <signal.h>
#include <stdint.h>

// Limits and definitions for the project
#define MAX_KEYWORDS    8
#define MAX_WORKERS     64
#define MAX_FILES       64
#define MAX_SOURCES     512
#define MAX_SOURCE_LEN  64
#define MAX_MSG_LEN     1024
#define MAX_TS_LEN      32
#define MAX_PATH_LEN    512
#define NUM_LEVELS      4

// Indices for each severity level
#define LEVEL_ERROR  0
#define LEVEL_WARN   1
#define LEVEL_INFO   2
#define LEVEL_DEBUG  3

// Weights and names for each level (defined in shm.c)
extern const int   level_weight[NUM_LEVELS];
extern const char *level_name[NUM_LEVELS];

// Structure to hold a single parsed log line
typedef struct {
    char timestamp[MAX_TS_LEN];
    char level[8];
    char source[MAX_SOURCE_LEN];
    char message[MAX_MSG_LEN];
    int  is_eof;       // Set to 1 if this is an EOF marker
    int  level_index;  // 0 for ERROR, 1 for WARN, 2 for INFO, 3 for DEBUG
} log_entry_t;

// Region A: Main input queue where readers put entries for the dispatcher
typedef struct {
    pthread_mutex_t input_mutex;          // Protects all variables in Region A
    pthread_cond_t  not_full_a;           // Stops readers if buffer is full
    pthread_cond_t  not_empty_a;          // Stops dispatcher if buffer is empty
    int  eof_count_per_level[NUM_LEVELS]; // Counts how many EOFs arrived for each level
    int  total_readers;                   // Total number of reader processes
    int  head, tail, count, capacity;     // Circular buffer variables
    log_entry_t entries[];                // Array of log entries
} region_a_t;

// Region B: Buffers for each severity level (ERROR, WARN, INFO, DEBUG)
typedef struct {
    pthread_mutex_t level_mutex;          // Protects variables in this Region B
    pthread_cond_t  not_full_b;           // Stops dispatcher if buffer is full
    pthread_cond_t  not_empty_b;          // Stops analyzer if buffer is empty
    int  eof_posted;                      // Set to 1 when dispatcher sends EOF
    int  head, tail, count, capacity;     // Circular buffer variables
    log_entry_t entries[];                // Array of log entries
} region_b_t;

// Structure to hold the final results for a specific level
typedef struct {
    char   level[8];
    long   total_entries;
    double total_weighted_score;
    double per_keyword_score[MAX_KEYWORDS];
    double per_thread_score[MAX_WORKERS];
    char   top_source[3][MAX_SOURCE_LEN];
    long   top_source_hits[3];
    int    ready;                         // Set to 1 when results are calculated
} level_result_t;

// Region C: Area where analyzers put their final results for the aggregator
typedef struct {
    pthread_mutex_t result_mutex;         // Protects variables in Region C
    pthread_cond_t  result_ready;         // Aggregator waits here
    sem_t           level_sem[NUM_LEVELS];// Posted by each analyzer when done
    level_result_t  results[NUM_LEVELS];  // The final results array
    double          high_priority_score;  // Total score of high priority messages
} region_c_t;

// Region D: Buffer for high priority messages
typedef struct {
    pthread_mutex_t priority_mutex;       // Protects variables in Region D
    pthread_cond_t  not_full_d;           // Stops dispatcher if buffer is full
    pthread_cond_t  not_empty_d;          // Stops aggregator if buffer is empty
    int  dispatcher_done;                 // Set to 1 when dispatcher finishes
    int  head, tail, count, capacity;     // Circular buffer variables
    log_entry_t entries[];                // Array of log entries
} region_d_t;

// Header structure for the binary output file
typedef struct {
    uint32_t magic;                 // Magic number: 0xC5E3440B
    uint32_t version;               // Version number: 1
    uint32_t num_levels;            // Number of levels: 4
    uint32_t num_keywords;          // Number of keywords searched
    double   total_weighted;        // Sum of all weighted scores
    double   high_priority_weighted;// Score from Region D
} bin_header_t;

// Structure to hold all command line arguments
typedef struct {
    char config_file[MAX_PATH_LEN];
    char filter_file[MAX_PATH_LEN];
    char keywords[MAX_KEYWORDS][64];
    int  num_keywords;
    int  reader_threads;  // Number of threads per reader (-t)
    int  worker_threads;  // Number of worker threads per analyzer (-w)
    int  cap_a;           // Capacity of Region A (-a)
    int  cap_b;           // Capacity of Region B (-b)
    int  cap_d;           // Capacity of Region D (-d)
    int  timeout_sec;     // Timeout in seconds (-T)
    char output_file[MAX_PATH_LEN];
    char binary_file[MAX_PATH_LEN];
} args_t;

// Global variables defined in shm.c and used everywhere
extern region_a_t *g_region_a;
extern region_b_t *g_region_b[NUM_LEVELS];
extern region_c_t *g_region_c;
extern region_d_t *g_region_d;
extern args_t      g_args;
extern char        g_log_files[MAX_FILES][MAX_PATH_LEN];
extern int         g_num_files;
extern char        g_priority_sources[MAX_SOURCES][MAX_SOURCE_LEN];
extern int         g_num_priority_sources;
extern int         g_reader_pipe_write[MAX_FILES];
extern int         g_reader_pipe_read[MAX_FILES];
extern volatile sig_atomic_t g_shutdown_watchdog;
extern volatile sig_atomic_t g_sigint_received;

// Functions provided by shm.c
int  init_shared_memory(void);
void destroy_shared_memory(void);

void push_region_a(log_entry_t *e);
int  pop_region_a(log_entry_t *out, int timeout_sec);

void push_region_b(int level, log_entry_t *e);
int  pop_region_b(int level, log_entry_t *out);

void push_region_d(log_entry_t *e);

int  parse_level(const char *s);

#endif
