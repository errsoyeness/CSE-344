#include "elevator.h"
#include "utils.h"

// Scans if there are waiting people or assigned requests in the targeted direction
static int has_work_in_dir(Elevator *elev, int dir) {
    if (dir == DIR_IDLE) return 0;
    
    // Check if any existing passengers want to go further in this direction
    if (elev->pass_count > 0) return 1;

    // Scan through all queued requests
    for (int i = 0; i < elev->req_count; i++) {
        if (!elev->reqs[i].active) continue;
        
        int req_src = elev->reqs[i].src_floor;
        int req_dst = elev->reqs[i].dst_floor;
        int req_dir = (req_dst > req_src) ? DIR_UP : DIR_DOWN;
        if (req_src == req_dst) req_dir = dir;

        if (dir == DIR_UP) {
            // Work exists if someone is above us, or on our floor waiting to go up
            if (req_src > elev->cur_floor) return 1;
            if (req_src == elev->cur_floor && req_dir == DIR_UP) return 1;
        } else if (dir == DIR_DOWN) {
            // Work exists if someone is below us, or on our floor waiting to go down
            if (req_src < elev->cur_floor) return 1;
            if (req_src == elev->cur_floor && req_dir == DIR_DOWN) return 1;
        }
    }
    return 0;
}

// Drops a serviced request safely by shifting the array
static void remove_request(Elevator *elev, int idx) {
    elev->reqs[idx] = elev->reqs[elev->req_count - 1];
    elev->req_count--;
}

// Drops a departed passenger safely by shifting the array
static void remove_passenger(Elevator *elev, int idx) {
    elev->passengers[idx] = elev->passengers[elev->pass_count - 1];
    elev->pass_count--;
}

// The core algorithm driving elevator logic. Applies to both types of elevators.
static void elevator_loop(SysState *st, Elevator *elev, int is_delivery) {
    int num_floors = st->cfg.num_floors;

    while (!st->shutdown) {
        pthread_mutex_lock(&elev->mtx);

        // Sleep completely if the elevator is totally empty and has absolutely no requests waiting
        while (elev->req_count == 0 && elev->pass_count == 0 && !st->shutdown) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L; 
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&elev->req_cv, &elev->mtx, &ts);
        }

        if (st->shutdown) {
            pthread_mutex_unlock(&elev->mtx);
            break;
        }

        // --- 1. Passenger Drop Off ---
        // Release any passenger whose destination equals the current floor
        for (int i = elev->pass_count - 1; i >= 0; i--) {
            int ci = elev->passengers[i];
            LCState *lc = &st->lcs[ci];
            
            if (lc->elev_dest == elev->cur_floor) {
                lc->elev_state = ELEV_DELIVERED;
                lc->floor = elev->cur_floor;
                remove_passenger(elev, i);
                elev->load--;

                if (is_delivery) {
                    log_msg("Delivery elevator drop off at floor %d: "
                            "Letter-carrier-process_%d carrying char '%c' of word %d",
                            elev->cur_floor, lc->id, lc->carry_char, lc->carry_word_id);
                } else {
                    log_msg("Reposition elevator drop off at floor %d: "
                            "Letter-carrier-process_%d",
                            elev->cur_floor, lc->id);
                }
                elev->ops++;
            }
        }

        // --- 2. Advanced SCAN Direction Selection ---
        if (elev->direction == DIR_IDLE) {
            // Adopt an explicit default movement when restarting from standby
            if (has_work_in_dir(elev, DIR_UP)) elev->direction = DIR_UP;
            else if (has_work_in_dir(elev, DIR_DOWN)) elev->direction = DIR_DOWN;
        } else {
            // Determine if progressing forwards is necessary
            if (!has_work_in_dir(elev, elev->direction)) {
                // Reverse directions if trailing work remains
                int other_dir = (elev->direction == DIR_UP) ? DIR_DOWN : DIR_UP;
                if (has_work_in_dir(elev, other_dir)) {
                    elev->direction = other_dir;
                } else {
                    // Halt elevator physically
                    elev->direction = DIR_IDLE;
                }
            }
        }

        // --- 3. Request Fulfillment (Pickups) ---
        // Accept passengers from the floor who want to move in the same direction
        for (int i = elev->req_count - 1; i >= 0; i--) {
            if (!elev->reqs[i].active) continue;
            if (elev->reqs[i].src_floor != elev->cur_floor) continue;
            if (elev->load >= elev->capacity) break; // Enforce physical vehicle limits

            int req_dir = (elev->reqs[i].dst_floor > elev->cur_floor) ? DIR_UP : DIR_DOWN;
            if (elev->reqs[i].dst_floor == elev->cur_floor) req_dir = elev->direction;

            // Fulfill if aligned perfectly, OR if the elevator was idling
            if (req_dir == elev->direction || elev->direction == DIR_IDLE || elev->load == 0) {
                
                if (elev->direction == DIR_IDLE || elev->load == 0) {
                    elev->direction = req_dir;
                }

                int ci = elev->reqs[i].carrier_idx;
                LCState *lc = &st->lcs[ci];

                elev->passengers[elev->pass_count++] = ci;
                elev->load++;
                lc->elev_state = ELEV_INSIDE;

                if (is_delivery) {
                    log_msg("Delivery elevator pick up at floor %d: "
                            "Letter-carrier-process_%d carrying char '%c' of word %d",
                            elev->cur_floor, lc->id, lc->carry_char, lc->carry_word_id);
                } else {
                    log_msg("Reposition elevator pick up at floor %d: "
                            "Letter-carrier-process_%d",
                            elev->cur_floor, lc->id);
                }
                remove_request(elev, i);
            }
        }

        pthread_cond_broadcast(&elev->note_cv);

        // --- 4. Physical Movement ---
        // Transport the elevator physically up or down the structure
        if (elev->direction != DIR_IDLE) {
            elev->cur_floor += elev->direction;

            // Enforce building ceiling limitations strictly
            if (elev->cur_floor >= num_floors - 1) {
                elev->cur_floor = num_floors - 1;
                elev->direction = DIR_DOWN; 
            }
            // Enforce building foundation limitations strictly
            if (elev->cur_floor <= 0) {
                elev->cur_floor = 0;
                elev->direction = DIR_UP;
            }

            if (is_delivery) {
                log_msg("Delivery elevator moving %s, arrived at floor %d",
                        elev->direction == DIR_UP ? "UP" : "DOWN", elev->cur_floor);
            } else {
                log_msg("Reposition elevator moving %s, arrived at floor %d",
                        elev->direction == DIR_UP ? "UP" : "DOWN", elev->cur_floor);
            }
        }

        pthread_mutex_unlock(&elev->mtx);

        // Standard movement delay
        usleep(10000); 
    }

    // Process shutdown cleanup routine, ensure no one is trapped
    pthread_mutex_lock(&elev->mtx);
    for (int i = 0; i < elev->pass_count; i++) {
        int ci = elev->passengers[i];
        st->lcs[ci].elev_state = ELEV_DELIVERED;
    }
    elev->pass_count = 0;
    elev->load = 0;
    pthread_cond_broadcast(&elev->note_cv);
    pthread_mutex_unlock(&elev->mtx);
}

void delivery_elevator_run(SysState *st) {
    log_msg("Delivery elevator process started");
    elevator_loop(st, &st->deliv, 1);
    log_msg("Delivery elevator process terminating");
}

void reposition_elevator_run(SysState *st) {
    log_msg("Reposition elevator process started");
    elevator_loop(st, &st->repos, 0);
    log_msg("Reposition elevator process terminating");
}
