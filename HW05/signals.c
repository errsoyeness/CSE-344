#define _POSIX_C_SOURCE 200809L

#include "signals.h"
#include "shift.h"
#include "logger.h"
#include "priority_queue.h"

#include <signal.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>

int signals_block_in_main(void) {
    /* build a signal set that contains only SIGINT */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    /* tell the OS to block SIGINT for this thread (and its children) */
    return pthread_sigmask(SIG_BLOCK, &set, NULL) == 0 ? 0 : -1;
}

void *signal_thread_main(void *arg) {
    /* we don't use the argument */
    (void)arg;

    /* prepare the same signal set we want to wait for */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);

    /* sleep here until SIGINT arrives;
     * this is the only thread that can receive it */
    int sig;
    if (sigwait(&set, &sig) != 0) return NULL;
    if (sig != SIGINT)            return NULL;

    /* if main woke us up because the shift ended naturally, just exit */
    if (atomic_load(&g_natural_shutdown)) return NULL;

    /* set the shutdown flag first so any waking courier sees it right away */
    atomic_store(&g_shutdown, 1);

    /* read the number of pending orders for the SIGINT_RECEIVED log line */
    pthread_mutex_lock(&g_queue_mutex);
    long pending = (long)pq_size(&g_queue);
    pthread_mutex_unlock(&g_queue_mutex);

    /* announce that we received SIGINT */
    log_line("[CARGOGTU] SIGINT_RECEIVED pending_orders=%ld", pending);

    /* cancel every order that is still in the queue */
    pthread_mutex_lock(&g_queue_mutex);
    order_t o;
    while (pq_pop(&g_queue, &o) == 0) {
        /* unlock briefly so log_line does not block other waiters */
        pthread_mutex_unlock(&g_queue_mutex);
        log_line("[CARGOGTU] ORDER_CANCELLED id=%d recipient=%s priority=%s",
                 o.id, o.name, priority_to_str(o.priority));
        /* increment the cancelled counter atomically */
        atomic_fetch_add(&g_cancelled_orders, 1);
        /* take the lock again to pop the next order */
        pthread_mutex_lock(&g_queue_mutex);
    }
    pthread_mutex_unlock(&g_queue_mutex);

    /* wake every courier that is sleeping on the condition variable;
     * they will see g_shutdown and exit cleanly */
    pthread_cond_broadcast(&g_queue_cond);
    return NULL;
}
