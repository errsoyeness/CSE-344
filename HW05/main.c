#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <stdatomic.h>

#include "priority_queue.h"
#include "shift.h"
#include "logger.h"
#include "courier.h"
#include "signals.h"

/* print how to use the program when arguments are wrong */
static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s -n <num_couriers> -i <orders.txt> -s <stats.txt>\n"
        "  -n  number of courier threads (>= 1)\n"
        "  -i  path to orders input file\n"
        "  -s  path to statistics output file\n", prog);
}

int main(int argc, char *argv[]) {
    /* values we expect from the command line */
    int   num_couriers = 0;
    char *input_path   = NULL;
    char *stats_path   = NULL;

    /* parse the command-line options */
    int opt;
    while ((opt = getopt(argc, argv, "n:i:s:")) != -1) {
        switch (opt) {
            case 'n': num_couriers = atoi(optarg); break;
            case 'i': input_path   = optarg;       break;
            case 's': stats_path   = optarg;       break;
            default:  usage(argv[0]); return 1;
        }
    }

    /* every flag is required and the courier count must be positive */
    if (num_couriers < 1 || !input_path || !stats_path) {
        usage(argv[0]);
        return 1;
    }

    /* block SIGINT in this thread BEFORE creating any other thread,
     * so that all the threads we spawn next inherit the block */
    if (signals_block_in_main() != 0) {
        fprintf(stderr, "Error: pthread_sigmask failed\n");
        return 1;
    }

    /* set up the queue and the courier roster */
    if (shift_init(num_couriers) != 0) {
        fprintf(stderr, "Error: out of memory\n");
        return 1;
    }

    /* read the input file and load all valid orders */
    int loaded = shift_load_orders(input_path);
    if (loaded < 0) {
        shift_destroy();
        return 1;
    }

    /* announce the start of the shift */
    log_line("[CARGOGTU] SHIFT_START couriers=%d orders=%d",
             num_couriers, g_total_orders);

    /* print one ORDER_QUEUED line per order, in priority order */
    if (shift_log_queued_orders() != 0) {
        fprintf(stderr, "Error: out of memory\n");
        shift_destroy();
        return 1;
    }

    /* create the dedicated signal thread; it will wait for SIGINT */
    pthread_t sigtid;
    if (pthread_create(&sigtid, NULL, signal_thread_main, NULL) != 0) {
        fprintf(stderr, "Error: pthread_create (signal) failed\n");
        shift_destroy();
        return 1;
    }

    /* create all courier threads */
    int spawned = 0;
    for (int i = 0; i < num_couriers; i++) {
        if (pthread_create(&g_couriers[i].tid, NULL,
                           courier_main, &g_couriers[i]) != 0) {
            fprintf(stderr, "Error: pthread_create (courier %d) failed\n", i + 1);

            /* something went wrong, try to clean up the threads we already made */
            atomic_store(&g_all_orders_consumed, 1);
            atomic_store(&g_shutdown, 1);
            pthread_mutex_lock(&g_queue_mutex);
            pthread_cond_broadcast(&g_queue_cond);
            pthread_mutex_unlock(&g_queue_mutex);

            /* join the couriers we did manage to start */
            for (int j = 0; j < spawned; j++) {
                pthread_join(g_couriers[j].tid, NULL);
            }

            /* wake up the signal thread so it can exit too */
            atomic_store(&g_natural_shutdown, 1);
            pthread_kill(sigtid, SIGINT);
            pthread_join(sigtid, NULL);

            shift_destroy();
            logger_destroy();
            return 1;
        }
        spawned++;
    }

    /* all orders are loaded already, no producer will add more;
     * tell couriers that an empty queue means "we're done" */
    atomic_store(&g_all_orders_consumed, 1);

    /* wake any courier that found the queue empty (e.g. when there are
     * more couriers than orders) so it can notice and exit */
    pthread_mutex_lock(&g_queue_mutex);
    pthread_cond_broadcast(&g_queue_cond);
    pthread_mutex_unlock(&g_queue_mutex);

    /* wait for every courier to finish */
    for (int i = 0; i < num_couriers; i++) {
        pthread_join(g_couriers[i].tid, NULL);
    }

    /* if we reach here without a SIGINT, the signal thread is still in sigwait;
     * set the natural-shutdown flag first to close a tiny race window,
     * then send SIGINT to wake it up; it will see the flag and exit silently */
    atomic_store(&g_natural_shutdown, 1);
    pthread_kill(sigtid, SIGINT);
    pthread_join(sigtid, NULL);

    /* read the final counter values */
    long completed  = atomic_load(&g_completed_orders);
    long cancelled  = atomic_load(&g_cancelled_orders);
    long total_time = atomic_load(&g_total_delivery_time);

    /* print the final SHIFT_END line */
    log_line("[CARGOGTU] SHIFT_END completed=%ld cancelled=%ld total_time=%ldms",
             completed, cancelled, total_time);

    /* write the stats file (the spec wants it after the shift ends) */
    shift_write_stats(stats_path);

    /* announce that everything is done */
    log_line("[CARGOGTU] SHUTDOWN_COMPLETE");

    /* free everything we allocated */
    shift_destroy();
    logger_destroy();
    return 0;
}
