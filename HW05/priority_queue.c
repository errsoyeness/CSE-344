#include "priority_queue.h"

#include <stdlib.h>
#include <string.h>

/* compare two orders: smaller result means a comes before b */
static int order_cmp(const order_t *a, const order_t *b) {
    /* first compare by priority (EXPRESS < STANDARD < ECONOMY) */
    if (a->priority != b->priority)
        return (int)a->priority - (int)b->priority;
    /* if same priority, the smaller id comes first */
    return a->id - b->id;
}

/* swap two orders in place */
static void swap_orders(order_t *a, order_t *b) {
    order_t tmp = *a;
    *a = *b;
    *b = tmp;
}

/* move an item up the heap until the heap property holds */
static void sift_up(pqueue_t *pq, size_t idx) {
    /* keep going until we reach the root */
    while (idx > 0) {
        /* parent index in a binary heap */
        size_t parent = (idx - 1) / 2;
        /* if child is smaller than parent, swap them */
        if (order_cmp(&pq->data[idx], &pq->data[parent]) < 0) {
            swap_orders(&pq->data[idx], &pq->data[parent]);
            /* now keep checking from the parent's position */
            idx = parent;
        } else {
            /* heap property is satisfied, stop */
            break;
        }
    }
}

/* move an item down the heap until the heap property holds */
static void sift_down(pqueue_t *pq, size_t idx) {
    for (;;) {
        /* indexes of the two children */
        size_t left  = 2 * idx + 1;
        size_t right = 2 * idx + 2;
        /* assume current is the smallest */
        size_t best  = idx;

        /* check if left child is smaller */
        if (left  < pq->size && order_cmp(&pq->data[left],  &pq->data[best]) < 0)
            best = left;
        /* check if right child is even smaller */
        if (right < pq->size && order_cmp(&pq->data[right], &pq->data[best]) < 0)
            best = right;

        /* if current is already smallest, we are done */
        if (best == idx) break;
        /* otherwise swap with the smaller child and continue from there */
        swap_orders(&pq->data[idx], &pq->data[best]);
        idx = best;
    }
}

int pq_init(pqueue_t *pq, size_t initial_capacity) {
    /* use a default size if caller passed 0 */
    if (initial_capacity == 0) initial_capacity = 16;
    /* allocate the heap array */
    pq->data = malloc(initial_capacity * sizeof(order_t));
    if (!pq->data) return -1;
    /* start empty */
    pq->size = 0;
    pq->capacity = initial_capacity;
    return 0;
}

void pq_destroy(pqueue_t *pq) {
    /* free the array and reset fields */
    free(pq->data);
    pq->data = NULL;
    pq->size = 0;
    pq->capacity = 0;
}

int pq_push(pqueue_t *pq, const order_t *o) {
    /* if the array is full, double its size */
    if (pq->size == pq->capacity) {
        size_t new_cap = pq->capacity * 2;
        order_t *tmp = realloc(pq->data, new_cap * sizeof(order_t));
        if (!tmp) return -1;
        pq->data = tmp;
        pq->capacity = new_cap;
    }
    /* put the new item at the end of the heap */
    pq->data[pq->size] = *o;
    /* move it up to its correct place */
    sift_up(pq, pq->size);
    /* now the heap has one more item */
    pq->size++;
    return 0;
}

int pq_pop(pqueue_t *pq, order_t *out) {
    /* nothing to pop if the heap is empty */
    if (pq->size == 0) return -1;
    /* the highest-priority item is always at the root */
    *out = pq->data[0];
    pq->size--;
    /* if there are still items left, move the last one to the root */
    if (pq->size > 0) {
        pq->data[0] = pq->data[pq->size];
        /* and sift it down to restore the heap property */
        sift_down(pq, 0);
    }
    return 0;
}

size_t pq_size(const pqueue_t *pq) {
    /* return how many orders are in the queue */
    return pq->size;
}

const char *priority_to_str(priority_t p) {
    /* convert enum to printable string */
    switch (p) {
        case PRIO_EXPRESS:  return "EXPRESS";
        case PRIO_STANDARD: return "STANDARD";
        case PRIO_ECONOMY:  return "ECONOMY";
        default:            return "UNKNOWN";
    }
}

int parse_priority(const char *s, priority_t *out) {
    /* match the input string to one of the three valid priorities */
    if      (strcmp(s, "EXPRESS")  == 0) *out = PRIO_EXPRESS;
    else if (strcmp(s, "STANDARD") == 0) *out = PRIO_STANDARD;
    else if (strcmp(s, "ECONOMY")  == 0) *out = PRIO_ECONOMY;
    else return -1;
    return 0;
}
