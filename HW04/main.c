#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>
#include "shm.h"
#include "reader.h"
#include "dispatcher.h"
#include "analyzer.h"
#include "aggregator.h"
#include "watchdog.h"

// Variables to keep track of all child processes created by fork()
pid_t g_all_child_pids[MAX_FILES + 7];
int   g_num_child_pids = 0;

static pid_t reader_pids[MAX_FILES]   = {0};
static pid_t dispatcher_pid           = -1;
static pid_t analyzer_pids[NUM_LEVELS]= {-1};
static pid_t aggregator_pid           = -1;

// Signal handler for Ctrl+C (SIGINT). 
// This function only sets a flag because it needs to be async-signal-safe.
static void sigint_handler(int sig) {
    (void)sig; // Ignore unused parameter warning
    g_sigint_received = 1;
}

// Print the correct way to use the program in the terminal
static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s -c <config> -f <filter> -k <keywords> "
        "-t <reader_threads> -w <worker_threads> "
        "-a <cap_A> -b <cap_B> -d <cap_D> "
        "[-T <timeout>] -o <output> -O <binary>\n", prog);
}

// Parse the command line arguments provided by the user
static int parse_args(int argc, char **argv) {
    memset(&g_args, 0, sizeof(g_args));
    g_args.timeout_sec = 10; // Default timeout is 10 seconds

    int opt;
    int has_c=0,has_f=0,has_k=0,has_t=0,has_w=0,has_a=0,has_b=0,has_d=0,has_o=0,has_O=0;

    // Loop through all provided arguments using getopt
    while ((opt = getopt(argc, argv, "c:f:k:t:w:a:b:d:T:o:O:")) != -1) {
        switch (opt) {
        case 'c':
            strncpy(g_args.config_file, optarg, MAX_PATH_LEN-1); has_c=1; break;
        case 'f':
            strncpy(g_args.filter_file, optarg, MAX_PATH_LEN-1); has_f=1; break;
        case 'k': {
            // Split the comma-separated list of keywords
            char kbuf[512];
            strncpy(kbuf, optarg, sizeof(kbuf)-1);
            char *tok = strtok(kbuf, ",");
            while (tok && g_args.num_keywords < MAX_KEYWORDS) {
                strncpy(g_args.keywords[g_args.num_keywords++], tok, 63);
                tok = strtok(NULL, ",");
            }
            has_k = (g_args.num_keywords > 0);
            break;
        }
        case 't':
            g_args.reader_threads = atoi(optarg);
            if (g_args.reader_threads < 1) {
                fprintf(stderr, "Error: -t must be >= 1\n"); return -1;
            }
            has_t=1; break;
        case 'w':
            g_args.worker_threads = atoi(optarg);
            if (g_args.worker_threads < 1 || g_args.worker_threads > MAX_WORKERS) {
                fprintf(stderr, "Error: -w must be 1..%d\n", MAX_WORKERS); return -1;
            }
            has_w=1; break;
        case 'a':
            g_args.cap_a = atoi(optarg);
            if (g_args.cap_a < 4) { fprintf(stderr,"Error: -a must be >= 4\n"); return -1; }
            has_a=1; break;
        case 'b':
            g_args.cap_b = atoi(optarg);
            if (g_args.cap_b < 4) { fprintf(stderr,"Error: -b must be >= 4\n"); return -1; }
            has_b=1; break;
        case 'd':
            g_args.cap_d = atoi(optarg);
            if (g_args.cap_d < 2) { fprintf(stderr,"Error: -d must be >= 2\n"); return -1; }
            has_d=1; break;
        case 'T':
            g_args.timeout_sec = atoi(optarg);
            if (g_args.timeout_sec < 1) { fprintf(stderr,"Error: -T must be >= 1\n"); return -1; }
            break;
        case 'o':
            strncpy(g_args.output_file, optarg, MAX_PATH_LEN-1); has_o=1; break;
        case 'O':
            strncpy(g_args.binary_file, optarg, MAX_PATH_LEN-1); has_O=1; break;
        default:
            usage(argv[0]); return -1;
        }
    }

    // Ensure all mandatory arguments are provided
    if (!has_c||!has_f||!has_k||!has_t||!has_w||!has_a||!has_b||!has_d||!has_o||!has_O) {
        fprintf(stderr, "Error: Missing required arguments.\n");
        usage(argv[0]); return -1;
    }
    return 0;
}

// Read the configuration file to get the list of log files
static int read_config_file(void) {
    FILE *f = fopen(g_args.config_file, "r");
    if (!f) {
        fprintf(stderr, "Error: cannot open config file '%s': %s\n",
                g_args.config_file, strerror(errno));
        return -1;
    }
    char line[MAX_PATH_LEN];
    // Read line by line until EOF or max files limit is reached
    while (fgets(line, sizeof(line), f) && g_num_files < MAX_FILES) {
        size_t len = strlen(line);
        // Remove newline characters from the end of the string
        while (len > 0 && (line[len-1]=='\n'||line[len-1]=='\r')) {
            line[--len]='\0';
        }
        if (len == 0) continue; // Skip empty lines
        strncpy(g_log_files[g_num_files++], line, MAX_PATH_LEN-1);
    }
    fclose(f);
    
    if (g_num_files == 0) { 
        fprintf(stderr, "Error: config file is empty\n"); 
        return -1; 
    }
    return 0;
}

// Read the filter file to get the list of high-priority sources
static int read_filter_file(void) {
    FILE *f = fopen(g_args.filter_file, "r");
    if (!f) {
        fprintf(stderr, "Error: cannot open filter file '%s': %s\n",
                g_args.filter_file, strerror(errno));
        return -1;
    }
    char line[MAX_SOURCE_LEN + 4];
    // Read line by line until EOF or max sources limit is reached
    while (fgets(line, sizeof(line), f) && g_num_priority_sources < MAX_SOURCES) {
        size_t len = strlen(line);
        // Remove newline characters
        while (len > 0 && (line[len-1]=='\n'||line[len-1]=='\r')) {
            line[--len]='\0';
        }
        if (len == 0) continue;
        strncpy(g_priority_sources[g_num_priority_sources++], line, MAX_SOURCE_LEN-1);
    }
    fclose(f);
    return 0;
}

// Function to safely terminate all child processes if the user presses Ctrl+C
static void handle_sigint_cleanup(void) {
    // Send termination signal to all running child processes
    for (int i = 0; i < g_num_child_pids; i++) {
        if (g_all_child_pids[i] > 0) {
            kill(g_all_child_pids[i], SIGTERM);
        }
    }
    
    // Give children up to 5 seconds to exit gracefully
    time_t deadline = time(NULL) + 5;
    while (time(NULL) < deadline) {
        int status;
        pid_t p = waitpid(-1, &status, WNOHANG);
        if (p < 0) break; // No more children
        
        // Sleep for 100 milliseconds
        struct timespec sl = {0, 100000000L}; 
        nanosleep(&sl, NULL);
    }
    
    // If any children are still running, forcefully kill them
    for (int i = 0; i < g_num_child_pids; i++) {
        if (g_all_child_pids[i] > 0) {
            kill(g_all_child_pids[i], SIGKILL);
        }
    }
}

// Main execution starts here
int main(int argc, char **argv) {
    // Step 1: Parse arguments and read files
    if (parse_args(argc, argv) != 0) return 1;
    if (read_config_file()     != 0) return 1;
    if (read_filter_file()     != 0) return 1;

    // Print initial setup information
    printf("[PID:%d] Parent started. Files: %d, Keywords: ", getpid(), g_num_files);
    for (int k = 0; k < g_args.num_keywords; k++) {
        printf("%s%s", g_args.keywords[k], k<g_args.num_keywords-1?",":"");
    }
    printf("\n");
    fflush(stdout);

    // Step 2: Set up the signal handler for Ctrl+C
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);

    // Step 3: Create shared memory for Region A, B, C, and D
    if (init_shared_memory() != 0) {
        fprintf(stderr, "Error: shared memory init failed\n");
        return 1;
    }
    printf("[PID:%d] Shared memory initialized (A:%d B:%dx4 D:%d).\n",
           getpid(), g_args.cap_a, g_args.cap_b, g_args.cap_d);
    fflush(stdout);

    // Step 4: Create communication pipes for the heartbeat messages
    int pipes[MAX_FILES][2];
    for (int i = 0; i < g_num_files; i++) {
        if (pipe(pipes[i]) != 0) { 
            perror("pipe creation failed"); 
            return 1; 
        }
        g_reader_pipe_read[i]  = pipes[i][0]; // Read end of the pipe
        g_reader_pipe_write[i] = pipes[i][1]; // Write end of the pipe
    }

    // Step 5: Create a new process for each log file (Readers)
    for (int i = 0; i < g_num_files; i++) {
        printf("[PID:%d] Forking Reader %d -> %s\n", getpid(), i, g_log_files[i]);
        fflush(stdout);
        
        pid_t pid = fork();
        if (pid < 0) { 
            perror("fork reader failed"); 
            return 1; 
        }
        
        // This code runs only in the child process
        if (pid == 0) {
            // Close pipe ends that the child does not need
            for (int j = 0; j < g_num_files; j++) {
                close(pipes[j][0]);
                if (j != i) close(pipes[j][1]);
            }
            // Start reading the file
            run_reader(i, g_log_files[i], pipes[i][1]);
            close(pipes[i][1]);
            exit(0); // Exit child when done
        }
        
        // This code runs only in the parent
        reader_pids[i] = pid;
        g_all_child_pids[g_num_child_pids++] = pid;
        close(pipes[i][1]); // Parent does not write to the pipe
    }

    // Step 6: Create the Dispatcher process
    printf("[PID:%d] Forking Dispatcher\n", getpid());
    fflush(stdout);
    {
        pid_t pid = fork();
        if (pid < 0) { 
            perror("fork dispatcher failed"); 
            return 1; 
        }
        if (pid == 0) { // Child
            for (int j = 0; j < g_num_files; j++) close(pipes[j][0]);
            run_dispatcher();
            exit(0);
        }
        dispatcher_pid = pid;
        g_all_child_pids[g_num_child_pids++] = pid;
    }

    // Step 7: Create four Analyzer processes (one for each severity level)
    const char *lnames[NUM_LEVELS] = {"ERROR","WARN","INFO","DEBUG"};
    for (int i = 0; i < NUM_LEVELS; i++) {
        printf("[PID:%d] Forking Analyzer %s (index %d)\n", getpid(), lnames[i], i);
        fflush(stdout);
        
        pid_t pid = fork();
        if (pid < 0) { 
            perror("fork analyzer failed"); 
            return 1; 
        }
        if (pid == 0) { // Child
            for (int j = 0; j < g_num_files; j++) close(pipes[j][0]);
            run_analyzer(i);
            exit(0);
        }
        analyzer_pids[i] = pid;
        g_all_child_pids[g_num_child_pids++] = pid;
    }

    // Step 8: Create the Aggregator process
    printf("[PID:%d] Forking Aggregator\n", getpid());
    fflush(stdout);
    {
        pid_t pid = fork();
        if (pid < 0) { 
            perror("fork aggregator failed"); 
            return 1; 
        }
        if (pid == 0) { // Child
            for (int j = 0; j < g_num_files; j++) close(pipes[j][0]);
            run_aggregator();
            exit(0);
        }
        aggregator_pid = pid;
        g_all_child_pids[g_num_child_pids++] = pid;
    }

    // Step 9: Start the Watchdog thread inside the parent process
    watchdog_args_t wa;
    wa.num_readers    = g_num_files;
    wa.pipe_read_fds  = g_reader_pipe_read;
    wa.log_filenames  = g_log_files;

    pthread_t watchdog_tid;
    pthread_create(&watchdog_tid, NULL, watchdog_thread, &wa);
    printf("[PID:%d] Watchdog thread started.\n", getpid());
    fflush(stdout);

    // Step 10: Wait for all child processes to finish their jobs
    int remaining = g_num_child_pids;
    while (remaining > 0) {
        // If the user presses Ctrl+C, handle the cleanup
        if (g_sigint_received) {
            handle_sigint_cleanup();
            break;
        }
        
        int status;
        pid_t p = waitpid(-1, &status, WNOHANG); // Check without blocking
        
        if (p > 0) {
            // A child has finished, mark it as done
            for (int i = 0; i < g_num_child_pids; i++) {
                if (g_all_child_pids[i] == p) {
                    g_all_child_pids[i] = -1;
                    remaining--;
                    break;
                }
            }
        } else if (p < 0 && errno != ECHILD) {
            perror("waitpid failed");
            break;
        } else {
            // Sleep for 50 milliseconds before checking again
            struct timespec sl = {0, 50000000L}; 
            nanosleep(&sl, NULL);
        }
    }

    // Step 11: Stop the Watchdog thread
    g_shutdown_watchdog = 1;
    pthread_join(watchdog_tid, NULL);

    // Close remaining pipe read-ends in the parent
    for (int i = 0; i < g_num_files; i++) {
        close(pipes[i][0]);
    }

    // Step 12: Read the final aggregated results from Region C and print them
    double total_weighted = 0.0, hp_score = 0.0;
    long   total_entries  = 0;
    
    // Sum up the scores for all levels
    for (int i = 0; i < NUM_LEVELS; i++) {
        total_weighted += g_region_c->results[i].total_weighted_score;
        total_entries  += g_region_c->results[i].total_entries;
    }
    hp_score = g_region_c->high_priority_score;

    // Create a printable string of all keywords
    char kw_str[256] = "";
    int  kw_pos      = 0;
    for (int k = 0; k < g_args.num_keywords; k++) {
        kw_pos += snprintf(kw_str + kw_pos, (int)sizeof(kw_str) - kw_pos,
                           "%s%s", g_args.keywords[k],
                           k < g_args.num_keywords - 1 ? ", " : "");
    }

    // Print the final summary to the console
    printf("==================================================\n");
    printf("SYSTEM SUMMARY\n");
    printf("Keywords         : %s\n", kw_str);
    printf("Log files        : %d\n", g_num_files);
    printf("Total entries    : %ld\n", total_entries);
    printf("Total weighted   : %.1f\n", total_weighted);
    printf("High-priority    : %.1f (source filter: %s)\n", hp_score, g_args.filter_file);
    for (int i = 0; i < NUM_LEVELS; i++) {
        printf("  %-7s: %ld entries, score: %.1f\n",
               level_name[i],
               g_region_c->results[i].total_entries,
               g_region_c->results[i].total_weighted_score);
    }
    printf("==================================================\n");
    printf("Program terminated successfully.\n");
    fflush(stdout);

    // Final cleanup of all shared memory
    destroy_shared_memory();
    return 0;
}
