#ifndef ELEVATOR_SIM_H
#define ELEVATOR_SIM_H

#include <stdbool.h>
#include <stdint.h>

#define NUM_FLOORS           12
#define NUM_ELEVATORS        3
#define ELEVATOR_CAP         10
#define MAX_PEOPLE           150
#define MOVE_TICKS_PER_FLOOR 2
#define INTERFLOOR_MAX_FLOOR 10 /* 0-indexed: 10 = BF (2F..BF = 1..10) */
#define HISTORY_LEN          60
#define SIM_MSG_LEN          96

_Static_assert(MAX_PEOPLE <= 255, "dwell_count uses uint8_t and requires MAX_PEOPLE <= 255");

typedef enum {
    STATE_FREE        = 0,
    STATE_WAITING     = 1,
    STATE_IN_ELEVATOR = 2,
    STATE_DWELLING    = 3
} PersonState;

typedef struct {
    uint8_t  state;
    int8_t   cur_floor;        /* 0..11 (synced with elevator when in elevator) */
    int8_t   dst_floor;        /* 0..11 */
    int8_t   elev_id;          /* -1 or 0..2 */
    uint16_t dwell_remaining;  /* 20..100 when dwelling */
    uint32_t cur_wait_ticks;   /* current ride waiting ticks */
    uint32_t total_wait_ticks; /* personal cumulative waiting ticks */
} Person;

typedef enum {
    ELEV_IDLE      = 0,
    ELEV_MOVING    = 1,
    ELEV_DOOR_OPEN = 2
} ElevState;

typedef enum {
    MAINT_NONE     = 0,
    MAINT_DRAINING = 1, /* drop-off only, no boarding; goes offline once empty */
    MAINT_OFFLINE  = 2  /* out of service */
} MaintState;

typedef enum {
    TRAFFIC_NORMAL       = 0,
    TRAFFIC_MORNING_RUSH = 1,
    TRAFFIC_EVENING_RUSH = 2
} TrafficMode;

typedef struct {
    int8_t   floor;                     /* 0..11 */
    int8_t   dir;                       /* -1, 0, +1 */
    uint8_t  state;                     /* ElevState */
    uint8_t  maint_state;               /* MaintState */
    uint8_t  move_timer;                /* 0..1 */
    uint8_t  door_timer;                /* counts down to 0 */
    int8_t   assigned_floor;            /* -1 or 0..11 */
    uint8_t  count;                     /* 0..10 */
    uint8_t  full_bypass_flash;         /* visual indicator countdown (0..2) */
    int16_t  passengers[ELEVATOR_CAP];  /* stable person_id */
    uint64_t usage;                     /* cumulative (count + 3) * floors */
    uint64_t carried_total;             /* incremented on boarding */
} Elevator;

typedef struct {
    uint64_t tick;
    uint64_t rng_state;
    uint8_t  traffic_mode;
    bool     auto_spawn_enabled;
    uint64_t max_total_spawn;     /* 0 = unlimited; >0 limits 1F auto-spawning */
    uint64_t auto_spawned_total;
    uint64_t total_spawned;

    Person   people[MAX_PEOPLE];
    int16_t  free_stack[MAX_PEOPLE];
    int      free_top;
    int16_t  active_ids[MAX_PEOPLE];
    int16_t  pos_in_active[MAX_PEOPLE];
    int      active_count;

    int16_t  wait_q[NUM_FLOORS][MAX_PEOPLE];
    int      wait_count[NUM_FLOORS];
    uint8_t  dwell_count[NUM_FLOORS];

    Elevator elevators[NUM_ELEVATORS];

    uint64_t total_wait_ticks;
    uint64_t completed_wait_ticks;
    uint64_t exited_total_wait_ticks;
    uint64_t completed_rides;
    uint64_t exited_people;
    uint64_t killed_people;

    double   avg_wait_history[HISTORY_LEN];
    int      history_head;
    int      history_count;

    char     status_msg[SIM_MSG_LEN];
} Sim;

char        floor_to_char(int floor);
int         char_to_floor(int ch);
const char *traffic_mode_name(uint8_t mode);
int         sim_calc_door_dwell(int io_count);

void        sim_init(Sim *sim, uint64_t seed, uint64_t max_total_spawn);
void        sim_step(Sim *sim);

bool        sim_add_waiting_person(Sim *sim, int floor);
bool        sim_kill_random_person(Sim *sim);
void        sim_reset_elevators_to_1f(Sim *sim);
void        sim_cycle_traffic_mode(Sim *sim);
void        sim_toggle_maintenance(Sim *sim, int elev_id);

/* Deterministic helpers (also used by automated unit tests) */
int         sim_add_waiting_exact(Sim *sim, int cur_floor, int dst_floor);
int         sim_add_dwelling_exact(Sim *sim, int cur_floor, uint16_t dwell_remaining);
bool        sim_remove_person_by_id(Sim *sim, int16_t pid);

uint64_t    sim_current_waiting_ticks(const Sim *sim);
double      sim_avg_wait_per_ride(const Sim *sim);
double      sim_avg_wait_per_exited(const Sim *sim);
bool        sim_check_invariants(const Sim *sim);

#endif /* ELEVATOR_SIM_H */
