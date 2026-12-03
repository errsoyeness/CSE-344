#define _POSIX_C_SOURCE 200809L

#include "shift.h"
#include "logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>

/* maximum length of one input line we will read */
#define MAX_LINE_LEN 256

/* definitions of the shared variables declared in shift.h */
pqueue_t        g_queue;
pthread_mutex_t g_queue_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  g_queue_cond  = PTHREAD_COND_INITIALIZER;

_Atomic long g_completed_orders    = 0;
_Atomic long g_cancelled_orders    = 0;
_Atomic long g_total_delivery_time = 0;

_Atomic int  g_shutdown            = 0;
_Atomic int  g_all_orders_consumed = 0;
_Atomic int  g_natural_shutdown    = 0;

courier_t   *g_couriers     = NULL;
int          g_num_couriers = 0;
int          g_total_orders = 0;

int shift_init(int num_couriers) {
    /* create the priority queue with some starting capacity */
    if (pq_init(&g_queue, 64) != 0) return -1;

    /* allocate one courier_t slot per courier thread */
    g_couriers = calloc((size_t)num_couriers, sizeof(courier_t));
    if (!g_couriers) {
        /* if allocation fails, also free the queue we just made */
        pq_destroy(&g_queue);
        return -1;
    }

    /* number the couriers starting from 1 */
    for (int i = 0; i < num_couriers; i++) {
        g_couriers[i].id = i + 1;
    }
    g_num_couriers = num_couriers;
    return 0;
}

void shift_destroy(void) {
    /* free the queue array */
    pq_destroy(&g_queue);
    /* free the courier roster */
    free(g_couriers);
    g_couriers = NULL;
    g_num_couriers = 0;
    /* destroy the mutex and condition variable */
    pthread_mutex_destroy(&g_queue_mutex);
    pthread_cond_destroy(&g_queue_cond);
}

/* return 1 if the line is empty or has only whitespace */
static int is_blank(const char *s) {
    while (*s) {
        if (!isspace((unsigned char)*s)) return 0;
        s++;
    }
    return 1;
}

/* check if the recipient name is acceptable */
static int valid_name(const char *name) {
    size_t len = strlen(name);
    /* must not be empty and must fit within 32 bytes */
    if (len == 0 || len > 32) return 0;
    /* allow any byte except whitespace and control characters
     * (so UTF-8 letters like ı in "Tarık" still work) */
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (isspace(c) || iscntrl(c)) return 0;
    }
    return 1;
}

/* parse one line of input into an order_t; returns 0 on success */
static int parse_order_line(const char *line, order_t *out) {
    int    id, duration;
    char   name[64];      /* a bit oversized so we can detect long names */
    char   prio_str[32];
    int    n_consumed = 0;

    /* try to read the four expected fields */
    int n = sscanf(line, " %d %63s %31s %d %n",
                   &id, name, prio_str, &duration, &n_consumed);
    /* if we didn't get all four, the line is malformed */
    if (n < 4) return -1;

    /* make sure there is no extra junk after the fourth field */
    const char *tail = line + n_consumed;
    while (*tail) {
        if (!isspace((unsigned char)*tail)) return -1;
        tail++;
    }

    /* id and duration must be positive */
    if (id <= 0 || duration <= 0) return -1;
    /* the recipient name must be acceptable */
    if (!valid_name(name))        return -1;

    /* the priority string must be one of the three known values */
    priority_t p;
    if (parse_priority(prio_str, &p) != 0) return -1;

    /* fill the output order */
    out->id       = id;
    out->priority = p;
    out->duration = duration;
    /* copy the name safely (truncate if too long) */
    strncpy(out->name, name, MAX_NAME_LEN - 1);
    out->name[MAX_NAME_LEN - 1] = '\0';
    return 0;
}

int shift_load_orders(const char *path) {
    /* open the input file for reading */
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "Error: cannot open input file '%s': %s\n",
                path, strerror(errno));
        return -1;
    }

    char line[MAX_LINE_LEN];
    int  count = 0;

    /* read the file line by line */
    while (fgets(line, sizeof(line), fp)) {
        /* skip blank lines silently */
        if (is_blank(line)) continue;

        order_t o;
        /* try to parse this line; if it fails, skip silently */
        if (parse_order_line(line, &o) != 0) continue;

        /* push the parsed order into the priority queue */
        if (pq_push(&g_queue, &o) != 0) {
            /* allocation failed inside the heap */
            fclose(fp);
            return -1;
        }
        count++;
    }
    fclose(fp);
    /* remember the total so write_stats can use it later */
    g_total_orders = count;
    return count;
}

int shift_log_queued_orders(void) {
    /* nothing to print if no orders */
    if (g_total_orders == 0) return 0;

    /* allocate a temporary array to hold all orders in priority order */
    order_t *tmp = malloc((size_t)g_total_orders * sizeof(order_t));
    if (!tmp) return -1;

    /* drain the heap, popping in priority order */
    int k = 0;
    while (pq_pop(&g_queue, &tmp[k]) == 0) {
        /* print one ORDER_QUEUED line per order */
        log_line("[CARGOGTU] ORDER_QUEUED id=%d recipient=%s priority=%s duration=%d",
                 tmp[k].id, tmp[k].name,
                 priority_to_str(tmp[k].priority), tmp[k].duration);
        k++;
    }

    /* push all orders back into the heap so couriers can take them */
    for (int i = 0; i < k; i++) pq_push(&g_queue, &tmp[i]);
    free(tmp);
    return 0;
}

int shift_write_stats(const char *path) {
    /* open the stats output file */
    FILE *fp = fopen(path, "w");
    if (!fp) {
        fprintf(stderr, "Error: cannot open stats file '%s': %s\n",
                path, strerror(errno));
        return -1;
    }

    /* read all the atomic counters once */
    long completed  = atomic_load(&g_completed_orders);
    long cancelled  = atomic_load(&g_cancelled_orders);
    long total_time = atomic_load(&g_total_delivery_time);

    /* compute the average; avoid division by zero */
    long avg = (completed > 0) ? (total_time / completed) : 0;

    /* write the shift summary block */
    fprintf(fp, "SHIFT_SUMMARY\n");
    fprintf(fp, "Total orders : %d\n",   g_total_orders);
    fprintf(fp, "Completed    : %ld\n",  completed);
    fprintf(fp, "Cancelled    : %ld\n",  cancelled);
    fprintf(fp, "Total time   : %ldms\n", total_time);
    fprintf(fp, "Avg per order: %ldms\n", avg);
    fprintf(fp, "\n");

    /* write per-courier statistics */
    fprintf(fp, "COURIER_STATS\n");
    for (int i = 0; i < g_num_couriers; i++) {
        fprintf(fp, "Courier-%d completed=%ld total_time=%ldms\n",
                g_couriers[i].id,
                g_couriers[i].completed,
                g_couriers[i].total_time_ms);
    }

    fclose(fp);
    return 0;
}
