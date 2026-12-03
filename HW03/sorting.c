#include "sorting.h"
#include "utils.h"

// Scans individual word looking for incorrectly placed letters and solves them iteratively
static int sort_word(SysState *st, int widx, int sp_id) {
    Word *w = &st->words[widx];
    int progress = 0;

    // Utilize try-lock to avoid processes hanging on single word indefinitely
    if (pthread_mutex_trylock(&w->mtx) != 0) {
        return 0; 
    }

    if (!w->admitted || w->completed) {
        pthread_mutex_unlock(&w->mtx);
        return 0;
    }

    // Pass through letter spots seeking mismatched letters
    for (int i = 0; i < w->len; i++) {
        if (!w->occupied[i]) continue;
        if (w->fixed[i]) continue;

        // Verify letter is situated perfectly
        if (w->sorting_area[i] == w->original[i]) {
            w->fixed[i] = 1;
            log_msg("Sorting-process_%d fixed char '%c' of word %d",
                    sp_id, w->sorting_area[i], w->word_id);
            progress = 1;
            continue;
        }

        // Letter is physically incorrect, hunt for the valid target space
        char ch = w->sorting_area[i];
        int target = -1;

        for (int t = 0; t < w->len; t++) {
            if (t == i) continue;
            
            // Prefer totally empty optimal targets instead of doing messy swaps initially
            if (w->original[t] == ch && !w->fixed[t]) {
                if (!w->occupied[t]) {
                    target = t;
                    break;
                }
                if (target < 0) target = t;
            }
        }

        if (target < 0) continue; 

        // Execute letter movement securely into new spot
        if (!w->occupied[target]) {
            w->sorting_area[target] = ch;
            w->occupied[target] = 1;
            w->sorting_area[i] = '\0';
            w->occupied[i] = 0;

            if (w->sorting_area[target] == w->original[target]) {
                w->fixed[target] = 1;
                log_msg("Sorting-process_%d moved and fixed char '%c' of word %d",
                        sp_id, ch, w->word_id);
            } else {
                log_msg("Sorting-process_%d moved char '%c' of word %d",
                        sp_id, ch, w->word_id);
            }
            progress = 1;
        } else if (!w->fixed[target]) {
            // Apply SWAP operation if both spots are already occupied by letters
            char tmp = w->sorting_area[target];
            w->sorting_area[target] = ch;
            w->sorting_area[i] = tmp;

            if (w->sorting_area[target] == w->original[target]) {
                w->fixed[target] = 1;
                log_msg("Sorting-process_%d swap performed for word %d, fixed pos %d",
                        sp_id, w->word_id, target);
            }
            if (w->sorting_area[i] == w->original[i]) {
                w->fixed[i] = 1;
                log_msg("Sorting-process_%d swap performed for word %d, fixed pos %d",
                        sp_id, w->word_id, i);
            }
            progress = 1;
        }
    }

    // Assess complete list ensuring everything successfully matched
    int all_fixed = 1;
    for (int i = 0; i < w->len; i++) {
        if (!w->fixed[i]) { all_fixed = 0; break; }
    }

    // Process completion logic permanently freeing limits system-wide
    if (all_fixed && !w->completed) {
        w->completed = 1;
        log_msg("Word %d COMPLETED", w->word_id);

        int af = w->arrival_floor;
        int sf = w->sorting_floor;

        // Withdraw counts from relevant floor structures avoiding deadlocks effectively
        if (af == sf) {
            pthread_mutex_lock(&st->floors[af].mtx);
            st->floors[af].active_words--;
            pthread_mutex_unlock(&st->floors[af].mtx);
        } else {
            int lo = (af < sf) ? af : sf;
            int hi = (af < sf) ? sf : af;
            pthread_mutex_lock(&st->floors[lo].mtx);
            pthread_mutex_lock(&st->floors[hi].mtx);
            st->floors[af].active_words--;
            st->floors[sf].active_words--;
            pthread_mutex_unlock(&st->floors[hi].mtx);
            pthread_mutex_unlock(&st->floors[lo].mtx);
        }

        // Increment statistics securely 
        pthread_mutex_lock(&st->stat_mtx);
        st->stat_completed++;
        pthread_mutex_unlock(&st->stat_mtx);

        // Notify entire system that physical building capacities have suddenly expanded
        pthread_mutex_lock(&st->sys_mtx);
        pthread_cond_broadcast(&st->admit_cv);
        pthread_cond_broadcast(&st->sys_cv);
        pthread_mutex_unlock(&st->sys_mtx);

        progress = 1;
    }

    pthread_mutex_unlock(&w->mtx);
    return progress;
}

// Drives overarching logic dictating sorting behaviors securely
void sorting_run(SysState *st, int floor_id, int sp_id) {
    log_msg("Sorting-process_%d initialized on floor %d", sp_id, floor_id);

    while (!st->shutdown) {
        int any_progress = 0;

        // Iterate entire global word database seeking matching floor operations
        for (int i = 0; i < st->num_words; i++) {
            if (st->shutdown) break;

            Word *w = &st->words[i];
            // Skip foreign terms immediately
            if (w->sorting_floor != floor_id) continue;
            if (!w->admitted || w->completed) continue;

            if (sort_word(st, i, sp_id)) {
                any_progress = 1;
            }
        }

        // Monitor holistic systemic progression identifying termination rules
        int all_done = 1;
        for (int i = 0; i < st->num_words; i++) {
            if (!st->words[i].completed) { all_done = 0; break; }
        }
        if (all_done) break;

        // Wait smartly if no letters could be solved preventing hyperactive CPU spanning
        if (!any_progress) {
            pthread_mutex_lock(&st->floors[floor_id].mtx);
            if (!st->shutdown) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 50000000L; /* 50ms delay */
                if (ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec++;
                    ts.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&st->floors[floor_id].cv,
                                       &st->floors[floor_id].mtx, &ts);
            }
            pthread_mutex_unlock(&st->floors[floor_id].mtx);
        }
    }

    log_msg("Sorting-process_%d on floor %d terminating", sp_id, floor_id);
}
