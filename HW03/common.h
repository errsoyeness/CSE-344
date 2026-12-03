#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <stdarg.h>

// --- System Capacity Constants ---
#define MAX_WORDS       256
#define MAX_WORD_LEN    64
#define MAX_FLOORS      64
#define MAX_CARRIERS    512
#define MAX_REQUESTS    1024
#define MAX_ELEV_CAP    64
#define SHM_NAME        "/hw3_shm_v1"

// --- Elevator Direction Definitions ---
#define DIR_UP    1
#define DIR_DOWN  (-1)
#define DIR_IDLE  0

// --- Elevator States for Carriers ---
#define ELEV_NONE       0
#define ELEV_WAITING    1
#define ELEV_INSIDE     2
#define ELEV_DELIVERED  3

// --- Core Data Structures ---

// Defines a single letter (character) that needs to be transported
typedef struct {
    int word_id;
    char character;
    int original_index;
    int source_floor;
    int dest_floor;
    int claimed;       // Indicates if a letter carrier took this job
    int delivered;     // Indicates if it arrived at sorting area
    int carrier_idx;
} CharTask;

// Defines a complete word and tracks its sorting status
typedef struct {
    int  word_id;
    char original[MAX_WORD_LEN];
    int  len;
    int  sorting_floor;
    int  arrival_floor;

    int claimed;       // Word carrier took it
    int admitted;      // Both arrival and sorting capacities reserved
    int completed;     // Successfully sorted

    // Data arrays used during sorting phase
    char sorting_area[MAX_WORD_LEN];
    int  occupied[MAX_WORD_LEN];
    int  fixed[MAX_WORD_LEN];

    CharTask chars[MAX_WORD_LEN];
    // Mutex used so only one sorting process edits this word at a time
    pthread_mutex_t mtx;
} Word;

// Represents a floor in the building with its capacity limits
typedef struct {
    int floor_id;
    int active_words;
    int capacity;
    int lc_count; // Letter carriers currently stationed here

    pthread_mutex_t mtx;
    pthread_cond_t  cv; // Used to wake up sleeping carriers
} Floor;

// Tracks the state of a running Letter Carrier process
typedef struct {
    pid_t pid;
    int   id;
    int   floor;
    int   initial_floor;
    int   active;
    int   idle;

    int   elev_state; // Checks if carrier is in elevator
    int   elev_dest;

    // Details about the specific character being carried
    int   carrying;
    int   carry_word_id;
    char  carry_char;
    int   carry_char_idx;
    int   carry_dest;
    int   carry_word_idx;
} LCState;

// Simple request placed into the elevator queue
typedef struct {
    int carrier_idx;
    int src_floor;
    int dst_floor;
    int active;
} ElevReq;

// Represents the state of a physical moving elevator
typedef struct {
    int cur_floor;
    int direction;
    int capacity;
    int load;

    ElevReq reqs[MAX_REQUESTS];
    int     req_count;

    int passengers[MAX_ELEV_CAP];
    int pass_count;
    int ops; // Number of operations performed

    pthread_mutex_t mtx;
    pthread_cond_t  req_cv;
    pthread_cond_t  note_cv;
} Elevator;

// Initial settings supplied via command-line arguments
typedef struct {
    int  num_floors;
    int  wc_per_floor;
    int  lc_per_floor;
    int  sp_per_floor;
    int  floor_cap;
    int  deliv_cap;
    int  repos_cap;
    char infile[256];
    char outfile[256];
} Config;

// Unified state stored entirely in Shared Memory accessed by all processes
typedef struct {
    Config cfg;

    Word words[MAX_WORDS];
    int  num_words;

    Floor floors[MAX_FLOORS];
    LCState lcs[MAX_CARRIERS];
    int     lc_total;

    Elevator deliv; // Used to transport characters
    Elevator repos; // Used to transport empty letter carriers

    // Prevents word carriers from picking the same words
    int rr_index;
    pthread_mutex_t rr_mtx;

    // Execution statistics global counters
    int stat_completed;
    int stat_retries;
    int stat_chars;
    pthread_mutex_t stat_mtx;

    // Shutdown mechanisms
    volatile int shutdown;
    pthread_mutex_t sys_mtx;
    pthread_cond_t  sys_cv;
    pthread_cond_t  admit_cv;
} SysState;

#endif /* COMMON_H */
