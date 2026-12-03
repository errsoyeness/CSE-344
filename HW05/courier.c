#define _POSIX_C_SOURCE 200809L

#include "courier.h"
#include "shift.h"
#include "logger.h"
#include "priority_queue.h"

#include <time.h>
#include <errno.h>
#include <stdatomic.h>
#include <pthread.h>

/* one simulation unit equals 500 milliseconds (per assignment spec) */
#define UNIT_MS 500

void *courier_main(void *arg) {
    /* find out which courier we are */
    courier_t *self = (courier_t *)arg;

    /* track whether we already printed WAITING for the current idle stretch */
    int waiting_logged = 0;

    /* main loop: take an order, deliver it, repeat */
    for (;;) {
        order_t order;

        /* lock the queue before doing anything with it */
        pthread_mutex_lock(&g_queue_mutex);

        /* if the queue is empty and the shift is still active, wait */
        while (pq_size(&g_queue) == 0
               && !atomic_load(&g_shutdown)
               && !atomic_load(&g_all_orders_consumed)) {
            /* print WAITING only the first time we go idle */
            if (!waiting_logged) {
                /* release the queue lock so logging does not block other couriers */
                pthread_mutex_unlock(&g_queue_mutex);
                log_line("[COURIER-%d] WAITING", self->id);
                /* take the lock back to keep the loop invariant */
                pthread_mutex_lock(&g_queue_mutex);
                waiting_logged = 1;

                /* re-check conditions because state may have changed */
                if (pq_size(&g_queue) > 0
                    || atomic_load(&g_shutdown)
                    || atomic_load(&g_all_orders_consumed)) {
                    break;
                }
            }
            /* sleep on the condition variable; this releases the lock until
             * someone signals us */
            pthread_cond_wait(&g_queue_cond, &g_queue_mutex);
        }

        /* if the queue is empty and we should stop, exit the loop */
        if (pq_size(&g_queue) == 0
            && (atomic_load(&g_shutdown)
                || atomic_load(&g_all_orders_consumed))) {
            pthread_mutex_unlock(&g_queue_mutex);
            break;
        }

        /* if a SIGINT happened, do not start any new delivery */
        if (atomic_load(&g_shutdown)) {
            pthread_mutex_unlock(&g_queue_mutex);
            break;
        }

        /* take the highest-priority order off the queue */
        if (pq_pop(&g_queue, &order) != 0) {
            /* very rare race: nothing to take, just try again */
            pthread_mutex_unlock(&g_queue_mutex);
            continue;
        }
        /* release the lock before the long sleep */
        pthread_mutex_unlock(&g_queue_mutex);

        /* we are going to do work, reset the WAITING flag */
        waiting_logged = 0;

        /* announce that we are starting this delivery */
        log_line("[COURIER-%d] DELIVERY_START id=%d recipient=%s priority=%s",
                 self->id, order.id, order.name, priority_to_str(order.priority));

        /* convert the duration into milliseconds, then into a timespec */
        long duration_ms = (long)order.duration * UNIT_MS;
        struct timespec ts;
        ts.tv_sec  = duration_ms / 1000;
        ts.tv_nsec = (duration_ms % 1000) * 1000000L;

        /* sleep for the full delivery time;
         * if a signal interrupts the sleep, finish the remaining time */
        while (nanosleep(&ts, &ts) == -1 && errno == EINTR) { }

        /* announce that the delivery finished */
        log_line("[COURIER-%d] DELIVERY_COMPLETE id=%d recipient=%s duration=%ldms",
                 self->id, order.id, order.name, duration_ms);

        /* update shared counters atomically (no mutex needed) */
        atomic_fetch_add(&g_completed_orders, 1);
        atomic_fetch_add(&g_total_delivery_time, duration_ms);

        /* update our own per-courier stats; nobody else writes here */
        self->completed     += 1;
        self->total_time_ms += duration_ms;
    }

    /* tell the world we are leaving the shift */
    log_line("[COURIER-%d] SHIFT_OVER", self->id);
    return NULL;
}
