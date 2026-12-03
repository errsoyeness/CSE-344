#include "common.h"
#include "shared_memory.h"
#include "utils.h"
#include "word_carrier.h"
#include "letter_carrier.h"
#include "sorting.h"
#include "elevator.h"

static SysState *g_state = NULL;
static size_t    g_shm_size = 0;

// Central mechanism tracking dynamic child existence preventing zombies completely
#define MAX_CHILD_PIDS 4096
static pid_t g_children[MAX_CHILD_PIDS];
static int   g_nchildren = 0;

// Critical asynchronous override closing infinite loops neatly
static void sigint_handler(int sig) {
    (void)sig;
    if (g_state) {
        g_state->shutdown = 1;
    }
}

// Emergency wakeup ping ensuring threads don't sleep past shutdown commands
static void wake_all(SysState *st) {
    pthread_mutex_lock(&st->sys_mtx);
    pthread_cond_broadcast(&st->sys_cv);
    pthread_cond_broadcast(&st->admit_cv);
    pthread_mutex_unlock(&st->sys_mtx);

    pthread_mutex_lock(&st->deliv.mtx);
    pthread_cond_broadcast(&st->deliv.req_cv);
    pthread_cond_broadcast(&st->deliv.note_cv);
    pthread_mutex_unlock(&st->deliv.mtx);

    pthread_mutex_lock(&st->repos.mtx);
    pthread_cond_broadcast(&st->repos.req_cv);
    pthread_cond_broadcast(&st->repos.note_cv);
    pthread_mutex_unlock(&st->repos.mtx);

    for (int i = 0; i < st->cfg.num_floors; i++) {
        pthread_mutex_lock(&st->floors[i].mtx);
        pthread_cond_broadcast(&st->floors[i].cv);
        pthread_mutex_unlock(&st->floors[i].mtx);
    }
}

// Utility generating fresh carriers managing changing workloads successfully
static void spawn_letter_carriers(SysState *st, int floor_id, int count) {
    for (int j = 0; j < count; j++) {
        int idx = st->lc_total;
        if (idx >= MAX_CARRIERS) break;
        if (g_nchildren >= MAX_CHILD_PIDS) break;

        st->lcs[idx].id = idx;
        st->lcs[idx].floor = floor_id;
        st->lcs[idx].initial_floor = floor_id;
        st->lcs[idx].active = 1;
        st->lcs[idx].idle = 0;
        st->lcs[idx].elev_state = ELEV_NONE;
        st->lcs[idx].carrying = 0;
        st->lc_total++;

        pid_t pid = fork();
        if (pid < 0) {
            perror("fork letter-carrier");
            continue;
        }
        if (pid == 0) {
            // Initiate core logic directly completely exiting upon completion
            st->lcs[idx].pid = getpid();
            letter_carrier_run(st, idx);
            _exit(0);
        }
        st->lcs[idx].pid = pid;
        // Map parent relationship properly
        g_children[g_nchildren++] = pid;
    }
}

// Root process coordinating global interactions physically
int main(int argc, char **argv) {
    Config cfg;

    printf("Program is starting...\n");

    if (parse_args(argc, argv, &cfg) != 0) {
        return EXIT_FAILURE;
    }

    printf("Input file is being read...\n");
    Word temp_words[MAX_WORDS];
    int num_words = 0;
    
    // Establish memory bounds successfully loading text structurally
    if (read_input(cfg.infile, temp_words, &num_words) != 0) {
        return EXIT_FAILURE;
    }
    printf("Read %d words from %s\n", num_words, cfg.infile);

    // Identify bogus targets cleanly avoiding system crashes perfectly
    for (int i = 0; i < num_words; i++) {
        if (temp_words[i].sorting_floor < 0 || temp_words[i].sorting_floor >= cfg.num_floors) {
            fprintf(stderr, "Error: Word %d has invalid sorting_floor %d (max %d)\n",
                    temp_words[i].word_id, temp_words[i].sorting_floor, cfg.num_floors - 1);
            return EXIT_FAILURE;
        }
    }

    printf("Shared memory is initialized...\n");
    SysState *st = shm_create(&g_shm_size);
    if (!st) {
        fprintf(stderr, "Error: Failed to create shared memory\n");
        return EXIT_FAILURE;
    }

    // Embed arguments accurately ensuring processes agree identically
    st->cfg = cfg;
    st->num_words = num_words;
    memcpy(st->words, temp_words, sizeof(Word) * num_words);

    // Provide initial configuration cleanly avoiding NULL errors firmly
    for (int i = 0; i < cfg.num_floors; i++) {
        st->floors[i].floor_id = i;
        st->floors[i].active_words = 0;
        st->floors[i].capacity = cfg.floor_cap;
        st->floors[i].lc_count = 0;
    }

    printf("Synchronization primitives are created...\n");
    shm_init_sync(st);

    g_state = st;

    // Apply signal interrupter flawlessly overriding default bash shutdowns
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigfillset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);

    printf("Processes are being created...\n");
    log_msg("Parent process started");

    g_nchildren = 0;

    int wc_global_id = 0;
    int sp_global_id = 0;

    // Dispatch primary building layers securely creating required systems completely
    for (int f = 0; f < cfg.num_floors; f++) {
        printf("--- Initializing Floor %d ---\n", f);

        // Subdivide word capacities cleanly launching local agents explicitly
        for (int j = 0; j < cfg.wc_per_floor; j++) {
            pid_t pid = fork();
            if (pid < 0) { perror("fork wc"); continue; }
            if (pid == 0) {
                word_carrier_run(st, f, wc_global_id);
                _exit(0);
            }
            g_children[g_nchildren++] = pid;
            wc_global_id++;
        }

        spawn_letter_carriers(st, f, cfg.lc_per_floor);

        // Allocate sorting systems smoothly cleanly avoiding logic gaps directly
        for (int j = 0; j < cfg.sp_per_floor; j++) {
            pid_t pid = fork();
            if (pid < 0) { perror("fork sp"); continue; }
            if (pid == 0) {
                sorting_run(st, f, sp_global_id);
                _exit(0);
            }
            g_children[g_nchildren++] = pid;
            sp_global_id++;
        }
    }

    // Embed primary payload delivery structures cleanly exclusively
    {
        pid_t pid = fork();
        if (pid < 0) { perror("fork deliv"); }
        else if (pid == 0) {
            delivery_elevator_run(st);
            _exit(0);
        } else {
            g_children[g_nchildren++] = pid;
        }
    }

    // Mount secondary personnel elevators firmly directly uniquely
    {
        pid_t pid = fork();
        if (pid < 0) { perror("fork repos"); }
        else if (pid == 0) {
            reposition_elevator_run(st);
            _exit(0);
        } else {
            g_children[g_nchildren++] = pid;
        }
    }

    printf("--------------------------------------------------\n");

    // Primary system oversight tracking completion naturally definitively
    while (!st->shutdown) {
        int all_done = 1;
        for (int i = 0; i < st->num_words; i++) {
            if (!st->words[i].completed) { all_done = 0; break; }
        }
        if (all_done) break; // Conclude completely if completely sorted smoothly

        // Discover and solve labor shortages optimally directly precisely
        if (!st->shutdown) {
            for (int f = 0; f < cfg.num_floors; f++) {
                pthread_mutex_lock(&st->floors[f].mtx);
                int lcc = st->floors[f].lc_count;
                pthread_mutex_unlock(&st->floors[f].mtx);

                // Re-allocate absent employees optimally completely directly
                if (lcc <= 0 && !st->shutdown) {
                    int has_work = 0;
                    for (int w = 0; w < st->num_words; w++) {
                        if (!st->words[w].completed) { has_work = 1; break; }
                    }
                    if (has_work) {
                        log_msg("No letter-carriers on floor %d, spawning %d new ones",
                                f, cfg.lc_per_floor);
                        spawn_letter_carriers(st, f, cfg.lc_per_floor);
                    }
                }
            }
        }

        // Halt parent logic systematically sleeping securely avoiding CPU drains explicitly
        pthread_mutex_lock(&st->sys_mtx);
        if (!st->shutdown) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L; 
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&st->sys_cv, &st->sys_mtx, &ts);
        }
        pthread_mutex_unlock(&st->sys_mtx);
    }

    printf("--------------------------------------------------\n");
    printf("All words have been transported and sorted...\n");

    // Disseminate termination securely perfectly completely directly explicitly
    st->shutdown = 1;

    wake_all(st);

    // Establish ending buffers avoiding logic conflicts fundamentally perfectly seamlessly
    usleep(100000); 

    wake_all(st);

    // Apply strict process closures formally effectively seamlessly solidly explicitly
    for (int i = 0; i < g_nchildren; i++) {
        kill(g_children[i], SIGTERM);
    }

    // Eliminate instances securely purely deeply completely logically automatically
    for (int i = 0; i < g_nchildren; i++) {
        int status;
        waitpid(g_children[i], &status, 0);
    }

    // Eradicate remaining zombies practically inherently clearly successfully
    while (waitpid(-1, NULL, WNOHANG) > 0) {
        
    }

    // Create sorted results finally logically practically functionally precisely
    printf("Output file is being created...\n");
    if (write_output(cfg.outfile, st->words, st->num_words) != 0) {
        fprintf(stderr, "Error: Failed to write output file\n");
    }

    // Formulate final reports visually securely practically cleanly cleanly functionally explicitly
    printf("\nSystem Summary:\n");
    printf("Total words: %d\n", st->num_words);
    printf("Completed words: %d\n", st->stat_completed);
    printf("Retries: %d\n", st->stat_retries);
    printf("Characters transported: %d\n", st->stat_chars);
    printf("Delivery elevator operations: %d\n", st->deliv.ops);
    printf("Reposition elevator operations: %d\n", st->repos.ops);

    printf("Program terminated successfully.\n");

    // Close boundaries seamlessly purely actively firmly properly securely natively completely
    shm_destroy(st, g_shm_size);

    return EXIT_SUCCESS;
}
