#include "sim.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Deterministic 64-bit PRNG (splitmix64 + xorshift64*) ---------- */

static uint64_t splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static uint64_t rng_next(Sim *sim) {
    uint64_t x = sim->rng_state;
    if (x == 0) {
        x = 0x2545f4914f6cdd1dULL;
    }
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    sim->rng_state = x;
    return x * 0x2545f4914f6cdd1dULL;
}

static uint32_t rng_range(Sim *sim, uint32_t bound) {
    assert(bound > 0);
    return (uint32_t)(rng_next(sim) % (uint64_t)bound);
}

/* ---------- Floor & Mode Helpers ---------- */

char floor_to_char(int floor) {
    if (floor >= 0 && floor <= 8) {
        return (char)('1' + floor);
    }
    if (floor >= 9 && floor <= 11) {
        return (char)('A' + (floor - 9));
    }
    return '?';
}

int char_to_floor(int ch) {
    if (ch >= '1' && ch <= '9') {
        return ch - '1';
    }
    if (ch >= 'A' && ch <= 'C') {
        return 9 + (ch - 'A');
    }
    if (ch >= 'a' && ch <= 'c') {
        return 9 + (ch - 'a');
    }
    return -1;
}

const char *traffic_mode_name(uint8_t mode) {
    switch (mode) {
        case TRAFFIC_NORMAL:       return "NORMAL";
        case TRAFFIC_MORNING_RUSH: return "MORNING";
        case TRAFFIC_EVENING_RUSH: return "EVENING";
        default:                   return "UNKNOWN";
    }
}

int sim_calc_door_dwell(int io_count) {
    if (io_count <= 0) {
        return 0;
    }
    int dwell = (io_count * 7 + 9) / 10; /* exact ceil(io_count * 0.7) */
    return (dwell < 2) ? 2 : dwell;
}

static void set_status_msg(Sim *sim, const char *msg) {
    snprintf(sim->status_msg, sizeof(sim->status_msg), "%s", msg);
}

/* ---------- Destination Selection ---------- */

static int pick_1f_dst(Sim *sim) {
    /* Uniform in [1, 11] (2F..CF) */
    return 1 + (int)rng_range(sim, (uint32_t)(NUM_FLOORS - 1));
}

static int pick_non_1f_dst(Sim *sim, int cur_floor) {
    assert(cur_floor >= 1 && cur_floor < NUM_FLOORS);
    uint32_t prob_to_1f = (sim->traffic_mode == TRAFFIC_EVENING_RUSH) ? 95U : 80U;
    if (rng_range(sim, 100U) < prob_to_1f) {
        return 0;
    }
    /* Inter-floor transfer: uniform in 2F..BF (1..10), strictly != cur_floor */
    if (cur_floor > INTERFLOOR_MAX_FLOOR) {
        return 1 + (int)rng_range(sim, (uint32_t)INTERFLOOR_MAX_FLOOR);
    }
    int r = (int)rng_range(sim, (uint32_t)(INTERFLOOR_MAX_FLOOR - 1));
    int dst = 1 + r;
    if (dst >= cur_floor) {
        dst += 1;
    }
    return dst;
}

/* ---------- Person Pool & Queue Management ---------- */

static int16_t alloc_person(Sim *sim) {
    if (sim->free_top <= 0 || sim->active_count >= MAX_PEOPLE) {
        return -1;
    }
    int16_t pid = sim->free_stack[--sim->free_top];
    sim->pos_in_active[pid] = (int16_t)sim->active_count;
    sim->active_ids[sim->active_count++] = pid;

    Person *p = &sim->people[pid];
    memset(p, 0, sizeof(*p));
    p->elev_id = -1;
    sim->total_spawned++;
    return pid;
}

static void free_person(Sim *sim, int16_t pid) {
    assert(pid >= 0 && pid < MAX_PEOPLE);
    int pos = sim->pos_in_active[pid];
    assert(pos >= 0 && pos < sim->active_count);

    int last_pos = --sim->active_count;
    if (pos != last_pos) {
        int16_t moved_pid = sim->active_ids[last_pos];
        sim->active_ids[pos] = moved_pid;
        sim->pos_in_active[moved_pid] = (int16_t)pos;
    }
    sim->pos_in_active[pid] = -1;
    sim->free_stack[sim->free_top++] = pid;

    Person *p = &sim->people[pid];
    memset(p, 0, sizeof(*p));
    p->state = STATE_FREE;
    p->elev_id = -1;
}

static void enqueue_waiter(Sim *sim, int floor, int16_t pid) {
    assert(floor >= 0 && floor < NUM_FLOORS);
    assert(sim->wait_count[floor] < MAX_PEOPLE);
    sim->wait_q[floor][sim->wait_count[floor]++] = pid;
}

static void release_assigned_floor(Sim *sim, int floor) {
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        Elevator *el = &sim->elevators[e];
        if (el->assigned_floor == floor) {
            el->assigned_floor = -1;
            if (el->count == 0 && el->state == ELEV_MOVING) {
                el->state = ELEV_IDLE;
                el->dir = 0;
                el->move_timer = 0;
            }
        }
    }
}

/* ---------- Direction & Demand Query Helpers ---------- */

static bool floor_has_wait_in_dir(const Sim *sim, int floor, int dir) {
    assert(floor >= 0 && floor < NUM_FLOORS);
    for (int i = 0; i < sim->wait_count[floor]; ++i) {
        const Person *p = &sim->people[sim->wait_q[floor][i]];
        if (dir > 0 && p->dst_floor > floor) {
            return true;
        }
        if (dir < 0 && p->dst_floor < floor) {
            return true;
        }
    }
    return false;
}

static bool has_car_dst_in_dir(const Sim *sim, const Elevator *el, int dir) {
    for (int i = 0; i < el->count; ++i) {
        int dst = sim->people[el->passengers[i]].dst_floor;
        if (dir > 0 && dst > el->floor) {
            return true;
        }
        if (dir < 0 && dst < el->floor) {
            return true;
        }
    }
    return false;
}

static bool has_car_dst_ge(const Sim *sim, const Elevator *el, int floor) {
    for (int i = 0; i < el->count; ++i) {
        if (sim->people[el->passengers[i]].dst_floor >= floor) {
            return true;
        }
    }
    return false;
}

static bool has_car_dst_le(const Sim *sim, const Elevator *el, int floor) {
    for (int i = 0; i < el->count; ++i) {
        if (sim->people[el->passengers[i]].dst_floor <= floor) {
            return true;
        }
    }
    return false;
}

/* Check if a waiting person at floor f can be boarded by elevator el moving in board_dir */
static bool waiter_eligible_for_elev(const Sim *sim, const Elevator *el, int f, int board_dir, int16_t pid) {
    int dst = sim->people[pid].dst_floor;
    if (board_dir > 0 && dst <= f) {
        return false;
    }
    if (board_dir < 0 && dst >= f) {
        return false;
    }
    /* En-route anti-conflict guard:
     * If elevator is heading to an assigned_floor != f that has ONLY opposite-direction demand,
     * only board intermediate passengers whose destination does not overshoot assigned_floor. */
    if (el->assigned_floor != -1 && el->assigned_floor != f) {
        int af = el->assigned_floor;
        if (board_dir > 0 && af > f) {
            if (!floor_has_wait_in_dir(sim, af, +1) && dst > af) {
                return false;
            }
        } else if (board_dir < 0 && af < f) {
            if (!floor_has_wait_in_dir(sim, af, -1) && dst < af) {
                return false;
            }
        }
    }
    return true;
}

static int count_eligible_waiters(const Sim *sim, const Elevator *el, int f, int board_dir, int cap_left) {
    if (cap_left <= 0 || el->maint_state != MAINT_NONE) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < sim->wait_count[f] && n < cap_left; ++i) {
        if (waiter_eligible_for_elev(sim, el, f, board_dir, sim->wait_q[f][i])) {
            n++;
        }
    }
    return n;
}

/* Board matching passengers from wait_q[f] using single-pass shift-left compaction */
static int board_passengers_at_floor(Sim *sim, int elev_id, int f, int board_dir) {
    Elevator *el = &sim->elevators[elev_id];
    int boarded = 0;
    int write_idx = 0;
    int total_wait = sim->wait_count[f];

    for (int i = 0; i < total_wait; ++i) {
        int16_t pid = sim->wait_q[f][i];
        if (el->count < ELEVATOR_CAP && waiter_eligible_for_elev(sim, el, f, board_dir, pid)) {
            Person *p = &sim->people[pid];
            p->state = STATE_IN_ELEVATOR;
            p->elev_id = (int8_t)elev_id;
            p->cur_floor = (int8_t)f;

            sim->completed_wait_ticks += (uint64_t)p->cur_wait_ticks;
            sim->completed_rides++;
            p->cur_wait_ticks = 0;

            el->passengers[el->count++] = pid;
            el->carried_total++;
            boarded++;
        } else {
            sim->wait_q[f][write_idx++] = pid;
        }
    }
    sim->wait_count[f] = write_idx;

    if (el->count == ELEVATOR_CAP) {
        el->assigned_floor = -1;
    }
    if (sim->wait_count[f] == 0) {
        release_assigned_floor(sim, f);
    }
    return boarded;
}

/* ---------- Core Elevator State Transitions ---------- */

/* Situation B: wake an ELEV_IDLE elevator already stationed at floor f in Step 4.
 * Sets door_timer = dwell (NOT dwell - 1), because Step 5 in the same tick decrements it once. */
static void wake_idle_elevator_at_floor(Sim *sim, int elev_id, int f) {
    Elevator *el = &sim->elevators[elev_id];
    assert(el->state == ELEV_IDLE);
    assert(el->maint_state == MAINT_NONE);
    assert(el->floor == f);
    assert(sim->wait_count[f] > 0);

    el->assigned_floor = -1;
    int head_dst = sim->people[sim->wait_q[f][0]].dst_floor;
    int board_dir = (head_dst > f) ? 1 : -1;
    el->dir = (int8_t)board_dir;

    int boarded = board_passengers_at_floor(sim, elev_id, f, board_dir);
    assert(boarded >= 1);

    el->state = ELEV_DOOR_OPEN;
    el->door_timer = (uint8_t)sim_calc_door_dwell(boarded);
    el->move_timer = 0;
}

static void decide_next_state_after_door_close(Sim *sim, int elev_id) {
    Elevator *el = &sim->elevators[elev_id];

    if (el->maint_state == MAINT_OFFLINE) {
        el->state = ELEV_IDLE;
        el->dir = 0;
        el->move_timer = 0;
        el->door_timer = 0;
        el->assigned_floor = -1;
        return;
    }

    if (el->count > 0) {
        /* Car has passengers: keep current direction if any passenger is ahead; otherwise reverse */
        int cur_dir = el->dir;
        if (cur_dir == 0) {
            cur_dir = (sim->people[el->passengers[0]].dst_floor > el->floor) ? 1 : -1;
        }
        if (!has_car_dst_in_dir(sim, el, cur_dir)) {
            cur_dir = -cur_dir;
            assert(has_car_dst_in_dir(sim, el, cur_dir));
            el->dir = (int8_t)cur_dir;
            /* If newly reversed direction has waiting passengers on this floor, board immediately */
            if (el->maint_state == MAINT_NONE && el->count < ELEVATOR_CAP) {
                int potential = count_eligible_waiters(sim, el, el->floor, cur_dir, ELEVATOR_CAP - el->count);
                if (potential > 0) {
                    int boarded = board_passengers_at_floor(sim, elev_id, el->floor, cur_dir);
                    if (boarded > 0) {
                        el->state = ELEV_DOOR_OPEN;
                        el->door_timer = (uint8_t)sim_calc_door_dwell(boarded);
                        el->move_timer = 0;
                        return;
                    }
                }
            }
        }
        el->dir = (int8_t)cur_dir;
        el->state = ELEV_MOVING;
        el->move_timer = 0;
        return;
    }

    /* Car is empty */
    if (el->maint_state == MAINT_DRAINING) {
        el->maint_state = MAINT_OFFLINE;
        el->state = ELEV_IDLE;
        el->dir = 0;
        el->move_timer = 0;
        el->door_timer = 0;
        el->assigned_floor = -1;
        return;
    }

    if (el->assigned_floor != -1 && sim->wait_count[el->assigned_floor] > 0 && el->assigned_floor != el->floor) {
        el->dir = (el->assigned_floor > el->floor) ? 1 : -1;
        el->state = ELEV_MOVING;
        el->move_timer = 0;
        return;
    }

    el->assigned_floor = -1;
    el->state = ELEV_IDLE;
    el->dir = 0;
    el->move_timer = 0;
}

/* Handle arrival at floor f after completing a 2-tick move (Situation A). */
static void handle_elevator_arrival(Sim *sim, int elev_id) {
    Elevator *el = &sim->elevators[elev_id];
    int f = el->floor;

    /* 1. Count potential alighters */
    int alight_potential = 0;
    for (int i = 0; i < el->count; ++i) {
        if (sim->people[el->passengers[i]].dst_floor == f) {
            alight_potential++;
        }
    }
    int remaining_after_alight = el->count - alight_potential;

    /* 2. Determine boarding direction & potential boarders */
    int board_dir = el->dir;
    bool will_be_free_to_choose_dir =
        (remaining_after_alight == 0) &&
        (el->assigned_floor == -1 || el->assigned_floor == f);

    if (will_be_free_to_choose_dir && sim->wait_count[f] > 0) {
        int head_dst = sim->people[sim->wait_q[f][0]].dst_floor;
        board_dir = (head_dst > f) ? 1 : -1;
    } else if (remaining_after_alight > 0) {
        /* Check if remaining passengers have any destination in el->dir; if not, flip board_dir */
        bool any_ahead = false;
        for (int i = 0; i < el->count; ++i) {
            int dst = sim->people[el->passengers[i]].dst_floor;
            if (dst == f) {
                continue;
            }
            if ((board_dir > 0 && dst > f) || (board_dir < 0 && dst < f)) {
                any_ahead = true;
                break;
            }
        }
        if (!any_ahead) {
            board_dir = -board_dir;
        }
    }

    int board_potential = 0;
    if (el->maint_state == MAINT_NONE && remaining_after_alight < ELEVATOR_CAP && sim->wait_count[f] > 0) {
        board_potential = count_eligible_waiters(sim, el, f, board_dir, ELEVATOR_CAP - remaining_after_alight);
    }

    /* 3. Full-car bypass flash indicator */
    if (alight_potential == 0 && el->count == ELEVATOR_CAP && el->maint_state == MAINT_NONE &&
        floor_has_wait_in_dir(sim, f, el->dir)) {
        el->full_bypass_flash = 2;
    }

    /* 4. No stop if potential_io == 0 */
    if (alight_potential == 0 && board_potential == 0) {
        if (el->assigned_floor == f) {
            el->assigned_floor = -1;
        }
        /* Ensure we never keep moving into an invalid floor or with empty car & no assignment */
        if (el->count == 0) {
            if (el->assigned_floor == -1 || sim->wait_count[el->assigned_floor] == 0) {
                el->assigned_floor = -1;
                el->state = ELEV_IDLE;
                el->dir = 0;
                el->move_timer = 0;
            } else {
                el->dir = (el->assigned_floor > f) ? 1 : -1;
            }
        } else {
            if (!has_car_dst_in_dir(sim, el, el->dir)) {
                el->dir = (int8_t)(-el->dir);
            }
        }
        return;
    }

    /* 5. Perform Alighting (single-pass shift-left compaction) */
    int alighted = 0;
    int write_idx = 0;
    for (int i = 0; i < el->count; ++i) {
        int16_t pid = el->passengers[i];
        Person *p = &sim->people[pid];
        if (p->dst_floor == f) {
            alighted++;
            if (f == 0) {
                sim->exited_people++;
                sim->exited_total_wait_ticks += (uint64_t)p->total_wait_ticks;
                free_person(sim, pid);
            } else {
                p->state = STATE_DWELLING;
                p->cur_floor = (int8_t)f;
                p->elev_id = -1;
                p->dwell_remaining = (uint16_t)(20U + rng_range(sim, 81U)); /* [20, 100] */
                sim->dwell_count[f]++;
            }
        } else {
            el->passengers[write_idx++] = pid;
        }
    }
    el->count = (uint8_t)write_idx;

    /* 6. MAINT_DRAINING handling: drop-off only; instant offline when empty */
    if (el->maint_state == MAINT_DRAINING) {
        el->assigned_floor = -1;
        if (el->count == 0) {
            el->maint_state = MAINT_OFFLINE;
            el->state = ELEV_IDLE;
            el->dir = 0;
            el->move_timer = 0;
            el->door_timer = 0;
        } else {
            el->state = ELEV_DOOR_OPEN;
            el->door_timer = (uint8_t)sim_calc_door_dwell(alighted);
            el->move_timer = 0;
        }
        return;
    }

    /* 7. Release assigned_floor if reached, resolve direction, then board */
    if (el->assigned_floor == f) {
        el->assigned_floor = -1;
    }
    if (el->count == 0 && el->assigned_floor == -1 && sim->wait_count[f] > 0) {
        int head_dst = sim->people[sim->wait_q[f][0]].dst_floor;
        board_dir = (head_dst > f) ? 1 : -1;
        el->dir = (int8_t)board_dir;
    } else {
        el->dir = (int8_t)board_dir;
    }

    int boarded = 0;
    if (el->maint_state == MAINT_NONE && el->count < ELEVATOR_CAP && sim->wait_count[f] > 0) {
        boarded = board_passengers_at_floor(sim, elev_id, f, board_dir);
    }

    int io_count = alighted + boarded;
    assert(io_count >= 1);

    el->state = ELEV_DOOR_OPEN;
    el->door_timer = (uint8_t)sim_calc_door_dwell(io_count);
    el->move_timer = 0;
}

/* ---------- Central Dispatcher (Step 4) ---------- */

static bool is_1f_covered(const Sim *sim) {
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->maint_state == MAINT_NONE &&
            el->state != ELEV_DOOR_OPEN &&
            el->assigned_floor == 0 &&
            el->count < ELEVATOR_CAP) {
            return true;
        }
    }
    return false;
}

static bool is_non_1f_dir_covered(const Sim *sim, int f, int dir) {
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->maint_state != MAINT_NONE || el->count >= ELEVATOR_CAP) {
            continue;
        }
        if (el->assigned_floor == f && el->state != ELEV_DOOR_OPEN) {
            return true;
        }
        /* True en-route coverage: moving in same dir, has passengers whose dst reaches or passes f */
        if (el->state == ELEV_MOVING && el->count > 0 && el->dir == dir) {
            if (dir > 0 && el->floor < f && has_car_dst_ge(sim, el, f)) {
                return true;
            }
            if (dir < 0 && el->floor > f && has_car_dst_le(sim, el, f)) {
                return true;
            }
        }
    }
    return false;
}

static int find_best_idle_for_1f_at_1f(const Sim *sim) {
    int best = -1;
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->maint_state == MAINT_NONE && el->state == ELEV_IDLE && el->floor == 0) {
            if (best == -1 || el->usage < sim->elevators[best].usage) {
                best = e;
            }
        }
    }
    return best;
}

static int find_best_idle_for_1f_remote(const Sim *sim) {
    int best = -1;
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->maint_state == MAINT_NONE && el->state == ELEV_IDLE) {
            if (best == -1 || el->usage < sim->elevators[best].usage) {
                best = e;
            }
        }
    }
    return best;
}

static int find_nearest_idle_for_floor(const Sim *sim, int f) {
    int best = -1;
    int best_dist = NUM_FLOORS + 1;
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->maint_state == MAINT_NONE && el->state == ELEV_IDLE) {
            int dist = abs((int)el->floor - f);
            if (best == -1 ||
                dist < best_dist ||
                (dist == best_dist && el->usage < sim->elevators[best].usage)) {
                best = e;
                best_dist = dist;
            }
        }
    }
    return best;
}

static void dispatch_elevators(Sim *sim) {
    /* 1. 1F hall call: prioritize lowest-usage idle elevator at 1F, then lowest-usage remote idle */
    while (sim->wait_count[0] > 0 && !is_1f_covered(sim)) {
        int local = find_best_idle_for_1f_at_1f(sim);
        if (local != -1) {
            wake_idle_elevator_at_floor(sim, local, 0);
            continue;
        }
        int remote = find_best_idle_for_1f_remote(sim);
        if (remote != -1) {
            Elevator *el = &sim->elevators[remote];
            el->assigned_floor = 0;
            el->dir = -1;
            el->state = ELEV_MOVING;
            el->move_timer = 0;
        }
        break;
    }

    /* 2. Non-1F hall calls: check UP and DOWN demand independently */
    for (int f = 1; f < NUM_FLOORS; ++f) {
        static const int dirs[2] = { +1, -1 };
        for (int d = 0; d < 2; ++d) {
            int dir = dirs[d];
            if (!floor_has_wait_in_dir(sim, f, dir)) {
                continue;
            }
            if (is_non_1f_dir_covered(sim, f, dir)) {
                continue;
            }
            int chosen = find_nearest_idle_for_floor(sim, f);
            if (chosen == -1) {
                continue;
            }
            Elevator *el = &sim->elevators[chosen];
            if (el->floor == f) {
                wake_idle_elevator_at_floor(sim, chosen, f);
            } else {
                el->assigned_floor = (int8_t)f;
                el->dir = (f > el->floor) ? 1 : -1;
                el->state = ELEV_MOVING;
                el->move_timer = 0;
            }
        }
    }
}

/* ---------- Step Subroutines ---------- */

static void step_spawn_at_1f(Sim *sim) {
    if (!sim->auto_spawn_enabled) {
        return;
    }
    if (sim->active_count >= MAX_PEOPLE) {
        return;
    }
    if (sim->max_total_spawn > 0 && sim->auto_spawned_total >= sim->max_total_spawn) {
        return;
    }

    int spawn = 0;
    if (sim->traffic_mode == TRAFFIC_MORNING_RUSH) {
        spawn = 1 + (int)rng_range(sim, 4U); /* 1..4 */
    } else if (sim->traffic_mode == TRAFFIC_EVENING_RUSH) {
        spawn = (int)rng_range(sim, 2U);     /* 0..1 */
    } else {
        spawn = (int)rng_range(sim, 3U);     /* 0..2 */
    }

    int room = MAX_PEOPLE - sim->active_count;
    if (spawn > room) {
        spawn = room;
    }
    if (sim->max_total_spawn > 0) {
        uint64_t rem = sim->max_total_spawn - sim->auto_spawned_total;
        if ((uint64_t)spawn > rem) {
            spawn = (int)rem;
        }
    }

    for (int i = 0; i < spawn; ++i) {
        int16_t pid = alloc_person(sim);
        if (pid < 0) {
            break;
        }
        Person *p = &sim->people[pid];
        p->state = STATE_WAITING;
        p->cur_floor = 0;
        p->dst_floor = (int8_t)pick_1f_dst(sim);
        p->elev_id = -1;
        enqueue_waiter(sim, 0, pid);
        sim->auto_spawned_total++;
    }
}

static void step_update_dwelling(Sim *sim) {
    uint16_t dec = (sim->traffic_mode == TRAFFIC_EVENING_RUSH) ? 3U : 1U;
    /* Safe to iterate active_ids forwards because nobody exits/frees during dwelling update */
    for (int i = 0; i < sim->active_count; ++i) {
        int16_t pid = sim->active_ids[i];
        Person *p = &sim->people[pid];
        if (p->state != STATE_DWELLING) {
            continue;
        }
        if (p->dwell_remaining > dec) {
            p->dwell_remaining = (uint16_t)(p->dwell_remaining - dec);
        } else {
            p->dwell_remaining = 0;
            int f = p->cur_floor;
            assert(sim->dwell_count[f] > 0);
            sim->dwell_count[f]--;

            p->state = STATE_WAITING;
            p->dst_floor = (int8_t)pick_non_1f_dst(sim, f);
            p->cur_wait_ticks = 0;
            enqueue_waiter(sim, f, pid);
        }
    }
}

static void step_update_elevators(Sim *sim) {
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        Elevator *el = &sim->elevators[e];

        if (el->full_bypass_flash > 0) {
            el->full_bypass_flash--;
        }

        if (el->maint_state == MAINT_OFFLINE || el->state == ELEV_IDLE) {
            continue;
        }

        if (el->state == ELEV_DOOR_OPEN) {
            assert(el->door_timer > 0);
            el->door_timer--;
            if (el->door_timer == 0) {
                decide_next_state_after_door_close(sim, e);
            }
            continue;
        }

        if (el->state == ELEV_MOVING) {
            /* Guard if assigned_floor emptied earlier in this same loop */
            if (el->count == 0 && (el->assigned_floor == -1 || sim->wait_count[el->assigned_floor] == 0)) {
                el->assigned_floor = -1;
                el->state = ELEV_IDLE;
                el->dir = 0;
                el->move_timer = 0;
                continue;
            }
            el->move_timer++;
            if (el->move_timer >= MOVE_TICKS_PER_FLOOR) {
                el->move_timer = 0;
                assert(el->dir == -1 || el->dir == 1);
                int next_floor = (int)el->floor + (int)el->dir;
                assert(next_floor >= 0 && next_floor < NUM_FLOORS);
                el->floor = (int8_t)next_floor;

                for (int i = 0; i < el->count; ++i) {
                    sim->people[el->passengers[i]].cur_floor = el->floor;
                }
                el->usage += (uint64_t)(el->count + 3) * 1ULL;

                handle_elevator_arrival(sim, e);
            }
        }
    }
}

static void step_accumulate_waiting(Sim *sim) {
    for (int i = 0; i < sim->active_count; ++i) {
        Person *p = &sim->people[sim->active_ids[i]];
        if (p->state == STATE_WAITING) {
            p->cur_wait_ticks++;
            p->total_wait_ticks++;
            sim->total_wait_ticks++;
        }
    }
}

static void step_record_history(Sim *sim) {
    sim->avg_wait_history[sim->history_head] = sim_avg_wait_per_ride(sim);
    sim->history_head = (sim->history_head + 1) % HISTORY_LEN;
    if (sim->history_count < HISTORY_LEN) {
        sim->history_count++;
    }
}

/* ---------- Public API ---------- */

void sim_init(Sim *sim, uint64_t seed, uint64_t max_total_spawn) {
    memset(sim, 0, sizeof(*sim));
    sim->rng_state = splitmix64(seed);
    if (sim->rng_state == 0) {
        sim->rng_state = 0x2545f4914f6cdd1dULL;
    }
    sim->traffic_mode = TRAFFIC_NORMAL;
    sim->auto_spawn_enabled = true;
    sim->max_total_spawn = max_total_spawn;

    sim->free_top = MAX_PEOPLE;
    for (int i = 0; i < MAX_PEOPLE; ++i) {
        /* Pop 0 first, then 1, ..., 149 */
        sim->free_stack[i] = (int16_t)(MAX_PEOPLE - 1 - i);
        sim->pos_in_active[i] = -1;
        sim->people[i].state = STATE_FREE;
        sim->people[i].elev_id = -1;
    }

    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        Elevator *el = &sim->elevators[e];
        el->floor = 0;
        el->dir = 0;
        el->state = ELEV_IDLE;
        el->maint_state = MAINT_NONE;
        el->move_timer = 0;
        el->door_timer = 0;
        el->assigned_floor = -1;
        el->count = 0;
        el->full_bypass_flash = 0;
        el->usage = 0;
        el->carried_total = 0;
    }

    set_status_msg(sim, "Ready. Keys: 1-9/A-C add | - kill | R reset | s mode | F1-F3/!@# maint");
}

void sim_step(Sim *sim) {
    sim->tick++;
    step_spawn_at_1f(sim);
    step_update_dwelling(sim);
    dispatch_elevators(sim);
    step_update_elevators(sim);
    step_accumulate_waiting(sim);
    step_record_history(sim);
}

int sim_add_waiting_exact(Sim *sim, int cur_floor, int dst_floor) {
    if (cur_floor < 0 || cur_floor >= NUM_FLOORS ||
        dst_floor < 0 || dst_floor >= NUM_FLOORS ||
        cur_floor == dst_floor) {
        return -1;
    }
    if (sim->active_count >= MAX_PEOPLE) {
        return -1;
    }
    int16_t pid = alloc_person(sim);
    if (pid < 0) {
        return -1;
    }
    Person *p = &sim->people[pid];
    p->state = STATE_WAITING;
    p->cur_floor = (int8_t)cur_floor;
    p->dst_floor = (int8_t)dst_floor;
    p->elev_id = -1;
    enqueue_waiter(sim, cur_floor, pid);
    return (int)pid;
}

int sim_add_dwelling_exact(Sim *sim, int cur_floor, uint16_t dwell_remaining) {
    if (cur_floor < 1 || cur_floor >= NUM_FLOORS || dwell_remaining == 0) {
        return -1;
    }
    if (sim->active_count >= MAX_PEOPLE) {
        return -1;
    }
    int16_t pid = alloc_person(sim);
    if (pid < 0) {
        return -1;
    }
    Person *p = &sim->people[pid];
    p->state = STATE_DWELLING;
    p->cur_floor = (int8_t)cur_floor;
    p->dst_floor = 0;
    p->elev_id = -1;
    p->dwell_remaining = dwell_remaining;
    sim->dwell_count[cur_floor]++;
    return (int)pid;
}

bool sim_add_waiting_person(Sim *sim, int floor) {
    if (floor < 0 || floor >= NUM_FLOORS) {
        return false;
    }
    if (sim->active_count >= MAX_PEOPLE) {
        set_status_msg(sim, "Building full (150/150) - cannot add more people.");
        return false;
    }
    int dst = (floor == 0) ? pick_1f_dst(sim) : pick_non_1f_dst(sim, floor);
    int pid = sim_add_waiting_exact(sim, floor, dst);
    if (pid < 0) {
        return false;
    }
    char buf[SIM_MSG_LEN];
    snprintf(buf, sizeof(buf), "Added waiter at %cF -> %cF (active %d/%d).",
             floor_to_char(floor), floor_to_char(dst), sim->active_count, MAX_PEOPLE);
    set_status_msg(sim, buf);
    return true;
}

bool sim_remove_person_by_id(Sim *sim, int16_t pid) {
    if (pid < 0 || pid >= MAX_PEOPLE) {
        return false;
    }
    Person *p = &sim->people[pid];
    if (p->state == STATE_FREE) {
        return false;
    }

    if (p->state == STATE_DWELLING) {
        int f = p->cur_floor;
        assert(f >= 0 && f < NUM_FLOORS && sim->dwell_count[f] > 0);
        sim->dwell_count[f]--;
    } else if (p->state == STATE_WAITING) {
        int f = p->cur_floor;
        assert(f >= 0 && f < NUM_FLOORS);
        int write_idx = 0;
        bool found = false;
        for (int i = 0; i < sim->wait_count[f]; ++i) {
            if (!found && sim->wait_q[f][i] == pid) {
                found = true;
            } else {
                sim->wait_q[f][write_idx++] = sim->wait_q[f][i];
            }
        }
        assert(found);
        sim->wait_count[f] = write_idx;
        if (sim->wait_count[f] == 0) {
            release_assigned_floor(sim, f);
        }
    } else if (p->state == STATE_IN_ELEVATOR) {
        int eid = p->elev_id;
        assert(eid >= 0 && eid < NUM_ELEVATORS);
        Elevator *el = &sim->elevators[eid];
        int write_idx = 0;
        bool found = false;
        for (int i = 0; i < el->count; ++i) {
            if (!found && el->passengers[i] == pid) {
                found = true;
            } else {
                el->passengers[write_idx++] = el->passengers[i];
            }
        }
        assert(found);
        el->count = (uint8_t)write_idx;
        if (el->count == 0) {
            if (el->maint_state == MAINT_DRAINING) {
                el->maint_state = MAINT_OFFLINE;
                el->state = ELEV_IDLE;
                el->dir = 0;
                el->move_timer = 0;
                el->door_timer = 0;
                el->assigned_floor = -1;
            } else if (el->assigned_floor == -1 || sim->wait_count[el->assigned_floor] == 0) {
                el->assigned_floor = -1;
                el->state = ELEV_IDLE;
                el->dir = 0;
                el->move_timer = 0;
                el->door_timer = 0;
            }
        }
    }

    sim->killed_people++;
    free_person(sim, pid);
    return true;
}

bool sim_kill_random_person(Sim *sim) {
    if (sim->active_count <= 0) {
        set_status_msg(sim, "Building is empty (0 people).");
        return false;
    }
    int idx = (int)rng_range(sim, (uint32_t)sim->active_count);
    int16_t pid = sim->active_ids[idx];
    int floor = sim->people[pid].cur_floor;
    uint8_t st = sim->people[pid].state;
    const char *st_name = (st == STATE_WAITING) ? "waiting"
                        : (st == STATE_DWELLING) ? "dwelling" : "in-elevator";

    bool ok = sim_remove_person_by_id(sim, pid);
    if (ok) {
        char buf[SIM_MSG_LEN];
        snprintf(buf, sizeof(buf), "Removed 1 person (%s at %cF, active %d/%d).",
                 st_name, floor_to_char(floor), sim->active_count, MAX_PEOPLE);
        set_status_msg(sim, buf);
    }
    return ok;
}

void sim_reset_elevators_to_1f(Sim *sim) {
    int exited_now = 0;
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        Elevator *el = &sim->elevators[e];
        el->floor = 0;
        el->dir = 0;
        el->state = ELEV_IDLE;
        el->move_timer = 0;
        el->door_timer = 0;
        el->assigned_floor = -1;
        el->full_bypass_flash = 0;

        /* Single-pass compaction: dst==0 exits at 1F; dst>0 stays onboard at cur_floor=0 */
        int write_idx = 0;
        for (int i = 0; i < el->count; ++i) {
            int16_t pid = el->passengers[i];
            Person *p = &sim->people[pid];
            if (p->dst_floor == 0) {
                sim->exited_people++;
                sim->exited_total_wait_ticks += (uint64_t)p->total_wait_ticks;
                free_person(sim, pid);
                exited_now++;
            } else {
                p->cur_floor = 0;
                el->passengers[write_idx++] = pid;
            }
        }
        el->count = (uint8_t)write_idx;

        if (el->maint_state == MAINT_OFFLINE) {
            assert(el->count == 0);
            continue;
        }
        if (el->count == 0) {
            if (el->maint_state == MAINT_DRAINING) {
                el->maint_state = MAINT_OFFLINE;
            }
            el->state = ELEV_IDLE;
            el->dir = 0;
        } else {
            el->dir = 1;
            el->state = ELEV_MOVING;
            el->move_timer = 0;
        }
    }

    char buf[SIM_MSG_LEN];
    snprintf(buf, sizeof(buf), "All elevators recalled to 1F (%d exited at 1F).", exited_now);
    set_status_msg(sim, buf);
}

void sim_cycle_traffic_mode(Sim *sim) {
    sim->traffic_mode = (uint8_t)((sim->traffic_mode + 1U) % 3U);
    char buf[SIM_MSG_LEN];
    snprintf(buf, sizeof(buf), "Traffic mode switched to %s.", traffic_mode_name(sim->traffic_mode));
    set_status_msg(sim, buf);
}

void sim_toggle_maintenance(Sim *sim, int elev_id) {
    if (elev_id < 0 || elev_id >= NUM_ELEVATORS) {
        return;
    }
    Elevator *el = &sim->elevators[elev_id];
    char buf[SIM_MSG_LEN];

    if (el->maint_state == MAINT_NONE) {
        el->assigned_floor = -1;
        el->full_bypass_flash = 0;
        if (el->count == 0) {
            el->maint_state = MAINT_OFFLINE;
            el->state = ELEV_IDLE;
            el->dir = 0;
            el->move_timer = 0;
            el->door_timer = 0;
            snprintf(buf, sizeof(buf), "Elevator E%d set to MAINT_OFFLINE.", elev_id + 1);
        } else {
            el->maint_state = MAINT_DRAINING;
            snprintf(buf, sizeof(buf), "Elevator E%d set to MAINT_DRAINING (%u aboard).",
                     elev_id + 1, (unsigned)el->count);
        }
    } else {
        el->maint_state = MAINT_NONE;
        snprintf(buf, sizeof(buf), "Elevator E%d restored to NORMAL service.", elev_id + 1);
    }
    set_status_msg(sim, buf);
}

/* ---------- Statistics & Invariants ---------- */

uint64_t sim_current_waiting_ticks(const Sim *sim) {
    uint64_t sum = 0;
    for (int i = 0; i < sim->active_count; ++i) {
        const Person *p = &sim->people[sim->active_ids[i]];
        if (p->state == STATE_WAITING) {
            sum += (uint64_t)p->cur_wait_ticks;
        }
    }
    return sum;
}

double sim_avg_wait_per_ride(const Sim *sim) {
    if (sim->completed_rides == 0) {
        return 0.0;
    }
    return (double)sim->completed_wait_ticks / (double)sim->completed_rides;
}

double sim_avg_wait_per_exited(const Sim *sim) {
    if (sim->exited_people == 0) {
        return 0.0;
    }
    return (double)sim->exited_total_wait_ticks / (double)sim->exited_people;
}

bool sim_check_invariants(const Sim *sim) {
    if (sim->active_count < 0 || sim->active_count > MAX_PEOPLE) return false;
    if (sim->free_top < 0 || sim->free_top > MAX_PEOPLE) return false;
    if (sim->active_count + sim->free_top != MAX_PEOPLE) return false;

    bool seen_active[MAX_PEOPLE];
    bool seen_free[MAX_PEOPLE];
    bool seen_in_struct[MAX_PEOPLE];
    memset(seen_active, 0, sizeof(seen_active));
    memset(seen_free, 0, sizeof(seen_free));
    memset(seen_in_struct, 0, sizeof(seen_in_struct));

    for (int i = 0; i < sim->active_count; ++i) {
        int16_t pid = sim->active_ids[i];
        if (pid < 0 || pid >= MAX_PEOPLE) return false;
        if (seen_active[pid]) return false;
        seen_active[pid] = true;
        if (sim->pos_in_active[pid] != i) return false;
        if (sim->people[pid].state == STATE_FREE) return false;
    }

    for (int i = 0; i < sim->free_top; ++i) {
        int16_t pid = sim->free_stack[i];
        if (pid < 0 || pid >= MAX_PEOPLE) return false;
        if (seen_free[pid] || seen_active[pid]) return false;
        seen_free[pid] = true;
        if (sim->pos_in_active[pid] != -1) return false;
        if (sim->people[pid].state != STATE_FREE) return false;
    }

    int count_waiting = 0;
    int count_in_elev = 0;
    int count_dwelling = 0;
    int floor_wait_actual[NUM_FLOORS];
    int floor_dwell_actual[NUM_FLOORS];
    memset(floor_wait_actual, 0, sizeof(floor_wait_actual));
    memset(floor_dwell_actual, 0, sizeof(floor_dwell_actual));

    for (int pid = 0; pid < MAX_PEOPLE; ++pid) {
        const Person *p = &sim->people[pid];
        if (p->state == STATE_FREE) {
            if (!seen_free[pid]) return false;
            continue;
        }
        if (!seen_active[pid]) return false;
        if (p->cur_floor < 0 || p->cur_floor >= NUM_FLOORS) return false;
        if (p->dst_floor < 0 || p->dst_floor >= NUM_FLOORS) return false;

        if (p->state == STATE_WAITING) {
            if (p->dst_floor == p->cur_floor) return false;
            if (p->elev_id != -1) return false;
            count_waiting++;
            floor_wait_actual[p->cur_floor]++;
        } else if (p->state == STATE_DWELLING) {
            if (p->cur_floor == 0) return false;
            if (p->elev_id != -1) return false;
            count_dwelling++;
            floor_dwell_actual[p->cur_floor]++;
        } else if (p->state == STATE_IN_ELEVATOR) {
            if (p->elev_id < 0 || p->elev_id >= NUM_ELEVATORS) return false;
            count_in_elev++;
        } else {
            return false;
        }
    }

    if (count_waiting + count_in_elev + count_dwelling != sim->active_count) {
        return false;
    }

    /* Verify wait queues */
    int wait_q_total = 0;
    for (int f = 0; f < NUM_FLOORS; ++f) {
        if (sim->wait_count[f] != floor_wait_actual[f]) return false;
        if ((int)sim->dwell_count[f] != floor_dwell_actual[f]) return false;
        for (int i = 0; i < sim->wait_count[f]; ++i) {
            int16_t pid = sim->wait_q[f][i];
            if (pid < 0 || pid >= MAX_PEOPLE) return false;
            if (seen_in_struct[pid]) return false;
            seen_in_struct[pid] = true;
            const Person *p = &sim->people[pid];
            if (p->state != STATE_WAITING || p->cur_floor != f || p->dst_floor == f) return false;
            wait_q_total++;
        }
    }
    if (wait_q_total != count_waiting) return false;

    /* Verify elevators */
    int elev_pass_total = 0;
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        const Elevator *el = &sim->elevators[e];
        if (el->floor < 0 || el->floor >= NUM_FLOORS) return false;
        if (el->count > ELEVATOR_CAP) return false;

        for (int i = 0; i < el->count; ++i) {
            int16_t pid = el->passengers[i];
            if (pid < 0 || pid >= MAX_PEOPLE) return false;
            if (seen_in_struct[pid]) return false;
            seen_in_struct[pid] = true;
            const Person *p = &sim->people[pid];
            if (p->state != STATE_IN_ELEVATOR || p->elev_id != e || p->cur_floor != el->floor) {
                return false;
            }
            elev_pass_total++;
        }

        if (el->state == ELEV_IDLE) {
            if (el->dir != 0 || el->door_timer != 0 || el->move_timer != 0 || el->assigned_floor != -1) {
                return false;
            }
        } else if (el->state == ELEV_MOVING) {
            if (el->dir != -1 && el->dir != 1) return false;
            int nf = (int)el->floor + (int)el->dir;
            if (nf < 0 || nf >= NUM_FLOORS) return false;
            if (el->door_timer != 0) return false;
            if (el->count == 0 && (el->assigned_floor == -1 || el->maint_state != MAINT_NONE)) {
                return false;
            }
        } else if (el->state == ELEV_DOOR_OPEN) {
            if (el->door_timer == 0) return false;
            if (el->move_timer != 0) return false;
        } else {
            return false;
        }

        if (el->assigned_floor != -1) {
            if (el->assigned_floor < 0 || el->assigned_floor >= NUM_FLOORS) return false;
            if (sim->wait_count[el->assigned_floor] <= 0) return false;
            if (el->count >= ELEVATOR_CAP) return false;
            if (el->maint_state != MAINT_NONE) return false;
        }

        if (el->maint_state == MAINT_OFFLINE) {
            if (el->count != 0 || el->state != ELEV_IDLE) return false;
        } else if (el->maint_state == MAINT_DRAINING) {
            if (el->count == 0 || el->assigned_floor != -1) return false;
        } else if (el->maint_state != MAINT_NONE) {
            return false;
        }
    }
    if (elev_pass_total != count_in_elev) return false;

    return true;
}
