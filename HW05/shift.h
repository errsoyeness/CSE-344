#ifndef SHIFT_H
#define SHIFT_H

#include <pthread.h>
#include <stdatomic.h>
#include "priority_queue.h"

/* per-courier statistics; each courier writes only to its own slot */
typedef struct {
    int       id;             /* courier number, starting from 1 */
    pthread_t tid;             /* the pthread handle */
    long      completed;       /* how many deliveries this courier finished */
    long      total_time_ms;   /* sum of delivery durations in milliseconds */
} courier_t;

/* the shared priority queue */
extern pqueue_t        g_queue;
/* mutex that protects the queue */
extern pthread_mutex_t g_queue_mutex;
/* couriers wait on this when the queue is empty */
extern pthread_cond_t  g_queue_cond;

/* atomic counters used for shift-wide statistics */
extern _Atomic long g_completed_orders;     /* total completed deliveries */
extern _Atomic long g_cancelled_orders;     /* total cancelled deliveries */
extern _Atomic long g_total_delivery_time;  /* sum of all delivery times */

/* set to 1 by the signal thread when a SIGINT is received */
extern _Atomic int g_shutdown;

/* set to 1 once main has loaded all orders into the queue */
extern _Atomic int g_all_orders_consumed;

/* set to 1 when the shift ended naturally (no SIGINT) */
extern _Atomic int g_natural_shutdown;

/* roster of all courier threads */
extern courier_t *g_couriers;
extern int        g_num_couriers;
/* total number of orders that were queued at the start of the shift */
extern int        g_total_orders;

/* set up the queue and the courier roster; returns 0 on success */
int  shift_init(int num_couriers);

/* free everything that shift_init allocated */
void shift_destroy(void);

/* read the orders file and push every valid order into the queue;
 * returns the number of orders loaded, or -1 on file error */
int  shift_load_orders(const char *path);

/* print one ORDER_QUEUED line per order, in priority order */
int  shift_log_queued_orders(void);

/* write the SHIFT_SUMMARY and COURIER_STATS to the given file path */
int  shift_write_stats(const char *path);

#endif
