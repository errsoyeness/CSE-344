#include "word_carrier.h"
#include "utils.h"

// Carries the responsibility of validating room capacity before allowing a word into the system
void word_carrier_run(SysState *st, int floor_id, int wc_id) {
    log_msg("Word-carrier-process_%d initialized on floor %d", wc_id, floor_id);

    while (!st->shutdown) {
        int word_idx = -1;

        // Ensure Round-Robin processing across different carrier processes
        pthread_mutex_lock(&st->rr_mtx);

        // Circular search to claim exactly one new word from the central array
        int start = st->rr_index;
        for (int i = 0; i < st->num_words; i++) {
            int idx = (start + i) % st->num_words;
            Word *w = &st->words[idx];
            
            // Only examine words totally untouched by algorithms
            if (!w->claimed && !w->admitted && !w->completed) {
                w->claimed = 1;
                word_idx = idx;
                st->rr_index = (idx + 1) % st->num_words;
                break;
            }
        }
        pthread_mutex_unlock(&st->rr_mtx);

        // Wait pattern if system exhausted its active task supplies temporarily
        if (word_idx < 0) {
            
            // Prove global completion before committing to true process termination
            int all_done = 1;
            for (int i = 0; i < st->num_words; i++) {
                if (!st->words[i].completed && !st->words[i].admitted) {
                    all_done = 0;
                    break;
                }
            }
            if (all_done) {
                int all_completed = 1;
                for (int i = 0; i < st->num_words; i++) {
                    if (!st->words[i].completed) { all_completed = 0; break; }
                }
                if (all_completed) break;
            }

            // Sleep locally avoiding constant recursive checking
            pthread_mutex_lock(&st->sys_mtx);
            if (!st->shutdown) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 100000000L; 
                if (ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec++;
                    ts.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&st->admit_cv, &st->sys_mtx, &ts);
            }
            pthread_mutex_unlock(&st->sys_mtx);
            continue;
        }

        Word *w = &st->words[word_idx];
        log_msg("Word-carrier-process_%d claimed word %d", wc_id, w->word_id);

        int arrival = floor_id;
        int sorting = w->sorting_floor;
        int admitted = 0;

        // Discard physically corrupt targets firmly
        if (sorting < 0 || sorting >= st->cfg.num_floors) {
            fprintf(stderr, "Error: word %d has invalid sorting_floor %d\n",
                    w->word_id, sorting);
            w->claimed = 0;
            continue;
        }

        // --- Capacity Admissions System ---
        // Determine whether both targeted floors actually have enough space internally
        if (arrival == sorting) {
            pthread_mutex_lock(&st->floors[arrival].mtx);
            if (st->floors[arrival].active_words < st->floors[arrival].capacity) {
                st->floors[arrival].active_words++;
                admitted = 1;
            }
            pthread_mutex_unlock(&st->floors[arrival].mtx);
        } else {
            // Apply lowest order locking to avert DEADLOCK situations physically
            int lo = (arrival < sorting) ? arrival : sorting;
            int hi = (arrival < sorting) ? sorting : arrival;

            pthread_mutex_lock(&st->floors[lo].mtx);
            pthread_mutex_lock(&st->floors[hi].mtx);

            if (st->floors[arrival].active_words < st->floors[arrival].capacity &&
                st->floors[sorting].active_words < st->floors[sorting].capacity) {
                st->floors[arrival].active_words++;
                st->floors[sorting].active_words++;
                admitted = 1;
            }

            pthread_mutex_unlock(&st->floors[hi].mtx);
            pthread_mutex_unlock(&st->floors[lo].mtx);
        }

        // Commit modifications if floor spaces accommodated the word successfully
        if (admitted) {
            w->arrival_floor = arrival;
            for (int i = 0; i < w->len; i++) {
                w->chars[i].source_floor = arrival;
            }
            w->admitted = 1;

            log_msg("Word %d admitted to floor %d (sorting floor: %d)",
                    w->word_id, arrival, sorting);

            // Transmit events verifying tasks belong on relevant floors locally
            pthread_mutex_lock(&st->floors[arrival].mtx);
            pthread_cond_broadcast(&st->floors[arrival].cv);
            pthread_mutex_unlock(&st->floors[arrival].mtx);

            if (arrival != sorting) {
                pthread_mutex_lock(&st->floors[sorting].mtx);
                pthread_cond_broadcast(&st->floors[sorting].cv);
                pthread_mutex_unlock(&st->floors[sorting].mtx);
            }
        } else {
            // Restore word cleanly if there wasn't enough room
            w->claimed = 0;

            pthread_mutex_lock(&st->stat_mtx);
            st->stat_retries++; // Retries count exactly counts capacity rejections
            pthread_mutex_unlock(&st->stat_mtx);

            log_msg("Word-carrier-process_%d released word %d (capacity full)",
                    wc_id, w->word_id);

            // Wait specifically to avert CPU overload / "busy waiting" massive spam occurrences
            pthread_mutex_lock(&st->sys_mtx);
            if (!st->shutdown) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 50000000L; /* 50ms */
                if (ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec++;
                    ts.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&st->admit_cv, &st->sys_mtx, &ts);
            }
            pthread_mutex_unlock(&st->sys_mtx);
        }
    }

    log_msg("Word-carrier-process_%d on floor %d terminating", wc_id, floor_id);
}
