#include "letter_carrier.h"
#include "utils.h"

// Search current local floor randomly discovering unused letter assignments
static int find_char_task(SysState *st, int floor, int lc_idx,
                          int *out_widx, int *out_cidx) {
    int indices[MAX_WORDS];
    int n = st->num_words;
    for (int i = 0; i < n; i++) indices[i] = i;

    // Fisher-Yates shuffle algorithms ensure tasks behave differently avoiding stampedes
    for (int i = n - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        int tmp = indices[i]; indices[i] = indices[j]; indices[j] = tmp;
    }

    // Traverse randomized target lists
    for (int wi = 0; wi < n; wi++) {
        int widx = indices[wi];
        Word *w = &st->words[widx];

        // Assess core existence requirements
        if (!w->admitted || w->completed) continue;
        if (w->arrival_floor != floor) continue;

        pthread_mutex_lock(&w->mtx);

        int cidx[MAX_WORD_LEN];
        for (int i = 0; i < w->len; i++) cidx[i] = i;
        
        // Randomize character indexing inside specific words additionally
        for (int i = w->len - 1; i > 0; i--) {
            int j = rand() % (i + 1);
            int tmp = cidx[i]; cidx[i] = cidx[j]; cidx[j] = tmp;
        }

        // Find acceptable character
        for (int ci = 0; ci < w->len; ci++) {
            int c = cidx[ci];
            if (!w->chars[c].claimed && !w->chars[c].delivered) {
                w->chars[c].claimed = 1;
                w->chars[c].carrier_idx = lc_idx;
                *out_widx = widx;
                *out_cidx = c;
                pthread_mutex_unlock(&w->mtx);
                return 1; 
            }
        }

        pthread_mutex_unlock(&w->mtx);
    }
    return 0; 
}

// Deposit letters cleanly into whichever area isn't occupied or finalized visually
static void place_char_in_sorting_area(SysState *st, int widx, int cidx) {
    Word *w = &st->words[widx];

    pthread_mutex_lock(&w->mtx);

    for (int i = 0; i < w->len; i++) {
        // First encountered free placement becomes destination
        if (!w->occupied[i] && !w->fixed[i]) {
            w->sorting_area[i] = w->chars[cidx].character;
            w->occupied[i] = 1;
            break;
        }
    }

    w->chars[cidx].delivered = 1;

    pthread_mutex_unlock(&w->mtx);

    // Announce availability awakening sorters attached purely to this given floor natively
    int sf = w->sorting_floor;
    pthread_mutex_lock(&st->floors[sf].mtx);
    pthread_cond_broadcast(&st->floors[sf].cv);
    pthread_mutex_unlock(&st->floors[sf].mtx);
}

// Access delivery elevator handling inter-floor transportation requests
static void request_delivery(SysState *st, int lc_idx, int src, int dst) {
    LCState *me = &st->lcs[lc_idx];
    Elevator *elev = &st->deliv;

    pthread_mutex_lock(&elev->mtx);

    int ri = elev->req_count;
    if (ri < MAX_REQUESTS) {
        elev->reqs[ri].carrier_idx = lc_idx;
        elev->reqs[ri].src_floor   = src;
        elev->reqs[ri].dst_floor   = dst;
        elev->reqs[ri].active      = 1;
        elev->req_count++;
    }

    me->elev_state = ELEV_WAITING;
    me->elev_dest  = dst;

    pthread_cond_signal(&elev->req_cv);

    // Enter prolonged sleep relying totally upon external thread awakening properly
    while (me->elev_state != ELEV_DELIVERED && !st->shutdown) {
        pthread_cond_wait(&elev->note_cv, &elev->mtx);
    }

    me->elev_state = ELEV_NONE;
    me->floor = dst; // Change physical residence mathematically

    pthread_mutex_unlock(&elev->mtx);
}

// Access reposition elevator handling random movements distributing labor effectively
static void request_reposition(SysState *st, int lc_idx) {
    LCState *me = &st->lcs[lc_idx];
    Elevator *elev = &st->repos;

    int dst;
    if (st->cfg.num_floors <= 1) return; // Reposition irrelevant functionally otherwise
    do {
        dst = rand() % st->cfg.num_floors;
    } while (dst == me->floor);

    pthread_mutex_lock(&st->floors[me->floor].mtx);
    st->floors[me->floor].lc_count--; // Defer presence explicitly
    pthread_mutex_unlock(&st->floors[me->floor].mtx);

    log_msg("Letter-carrier-process_%d requested reposition elevator from floor %d",
            me->id, me->floor);

    pthread_mutex_lock(&elev->mtx);

    int ri = elev->req_count;
    if (ri < MAX_REQUESTS) {
        elev->reqs[ri].carrier_idx = lc_idx;
        elev->reqs[ri].src_floor   = me->floor;
        elev->reqs[ri].dst_floor   = dst;
        elev->reqs[ri].active      = 1;
        elev->req_count++;
    }

    me->elev_state = ELEV_WAITING;
    me->elev_dest  = dst;

    pthread_cond_signal(&elev->req_cv);

    while (me->elev_state != ELEV_DELIVERED && !st->shutdown) {
        pthread_cond_wait(&elev->note_cv, &elev->mtx);
    }

    me->elev_state = ELEV_NONE;
    me->floor = dst;

    pthread_mutex_unlock(&elev->mtx);

    pthread_mutex_lock(&st->floors[dst].mtx);
    st->floors[dst].lc_count++; // Re-establish local presence positively
    pthread_mutex_unlock(&st->floors[dst].mtx);

    log_msg("Letter-carrier-process_%d resumed work on floor %d", me->id, dst);
}

// Driving structure ensuring letter carrier functionality executes thoroughly continuously
void letter_carrier_run(SysState *st, int lc_idx) {
    LCState *me = &st->lcs[lc_idx];
    // Formulate seeds preventing process cloning randomly producing unified outputs structurally
    srand((unsigned)(getpid() ^ time(NULL) ^ lc_idx));

    log_msg("Letter-carrier-process_%d initialized on floor %d", me->id, me->floor);

    pthread_mutex_lock(&st->floors[me->floor].mtx);
    st->floors[me->floor].lc_count++;
    pthread_mutex_unlock(&st->floors[me->floor].mtx);

    int idle_count = 0;

    while (!st->shutdown) {
        int widx = -1, cidx = -1;

        int found = find_char_task(st, me->floor, lc_idx, &widx, &cidx);

        if (found) {
            idle_count = 0;
            me->idle = 0;
            Word *w = &st->words[widx];

            me->carrying       = 1;
            me->carry_word_id  = w->word_id;
            me->carry_char     = w->chars[cidx].character;
            me->carry_char_idx = w->chars[cidx].original_index;
            me->carry_dest     = w->sorting_floor;
            me->carry_word_idx = widx;

            log_msg("Letter-carrier-process_%d selected char '%c' of word %d from floor %d",
                    me->id, me->carry_char, me->carry_word_id, me->floor);

            // Execute logic independently avoiding elevators assuming short paths exist directly
            int dest = me->carry_dest;

            if (dest == me->floor) {
                log_msg("Destination is same floor -> direct placement");
                place_char_in_sorting_area(st, widx, cidx);
                log_msg("Letter-carrier-process_%d brought char '%c' of word %d to floor %d",
                        me->id, me->carry_char, me->carry_word_id, me->floor);
            } else {
                log_msg("Letter-carrier-process_%d requested delivery elevator from floor %d to floor %d",
                        me->id, me->floor, dest);

                pthread_mutex_lock(&st->floors[me->floor].mtx);
                st->floors[me->floor].lc_count--;
                pthread_mutex_unlock(&st->floors[me->floor].mtx);

                request_delivery(st, lc_idx, me->floor, dest);

                pthread_mutex_lock(&st->floors[dest].mtx);
                st->floors[dest].lc_count++;
                pthread_mutex_unlock(&st->floors[dest].mtx);

                place_char_in_sorting_area(st, widx, cidx);
                log_msg("Letter-carrier-process_%d brought char '%c' of word %d to floor %d",
                        me->id, me->carry_char, me->carry_word_id, me->floor);
            }

            me->carrying = 0;

            pthread_mutex_lock(&st->stat_mtx);
            st->stat_chars++;
            pthread_mutex_unlock(&st->stat_mtx);

        } else {
            // Confirm explicitly completion hasn't rendered labor unnecessary
            int all_done = 1;
            for (int i = 0; i < st->num_words; i++) {
                if (!st->words[i].completed) { all_done = 0; break; }
            }
            if (all_done) break;

            idle_count++;
            me->idle = 1;

            // Utilize secondary elevator dynamically distributing employees better
            if (idle_count >= 3 && st->cfg.num_floors > 1) {
                request_reposition(st, lc_idx);
                idle_count = 0;
                me->idle = 0;
            } else {
                pthread_mutex_lock(&st->floors[me->floor].mtx);
                if (!st->shutdown) {
                    struct timespec ts;
                    clock_gettime(CLOCK_REALTIME, &ts);
                    ts.tv_nsec += 50000000L; 
                    if (ts.tv_nsec >= 1000000000L) {
                        ts.tv_sec++;
                        ts.tv_nsec -= 1000000000L;
                    }
                    pthread_cond_timedwait(&st->floors[me->floor].cv,
                                           &st->floors[me->floor].mtx, &ts);
                }
                pthread_mutex_unlock(&st->floors[me->floor].mtx);
            }
        }
    }

    pthread_mutex_lock(&st->floors[me->floor].mtx);
    st->floors[me->floor].lc_count--;
    pthread_mutex_unlock(&st->floors[me->floor].mtx);

    me->active = 0;
    log_msg("Letter-carrier-process_%d terminating", me->id);
}
