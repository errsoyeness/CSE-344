#ifndef PRIORITY_QUEUE_H
#define PRIORITY_QUEUE_H

#include <stddef.h>

/* max length of recipient name (32 chars + null) */
#define MAX_NAME_LEN 33

/* priority levels: lower number = higher priority */
typedef enum {
    PRIO_EXPRESS  = 1,
    PRIO_STANDARD = 2,
    PRIO_ECONOMY  = 3
} priority_t;

/* one delivery order */
typedef struct {
    int        id;                  /* order id */
    char       name[MAX_NAME_LEN];  /* recipient name */
    priority_t priority;            /* priority level */
    int        duration;            /* delivery time in units (1 unit = 500 ms) */
} order_t;

/* the priority queue itself (a binary heap stored in an array) */
typedef struct {
    order_t *data;       /* the heap array */
    size_t   size;       /* current number of orders */
    size_t   capacity;   /* allocated size of data */
} pqueue_t;

/* create an empty queue with the given starting capacity */
int  pq_init(pqueue_t *pq, size_t initial_capacity);

/* free the memory used by the queue */
void pq_destroy(pqueue_t *pq);

/* add one order to the queue; returns 0 on success */
int  pq_push(pqueue_t *pq, const order_t *o);

/* remove the highest-priority order; returns 0 on success, -1 if empty */
int  pq_pop(pqueue_t *pq, order_t *out);

/* return how many orders are in the queue right now */
size_t pq_size(const pqueue_t *pq);

/* turn a priority enum into a string like "EXPRESS" */
const char *priority_to_str(priority_t p);

/* parse a string like "EXPRESS" into a priority enum; returns 0 on success */
int parse_priority(const char *s, priority_t *out);

#endif
