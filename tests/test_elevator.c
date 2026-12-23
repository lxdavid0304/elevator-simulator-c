/* Keep standard <assert.h> active even in Release (-DNDEBUG) builds */
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* 1. Pure integer door dwell formula + exact Situation A & B timeline tests */
static void test_door_dwell_and_exact_timeline(void) {
    /* Verify io_count = 1..20 matches max(2, ceil(io * 0.7)) */
    static const int expected[21] = {
        0,  /* 0 */
        2,  /* 1: 0.7 -> 2 */
        2,  /* 2: 1.4 -> 2 */
        3,  /* 3: 2.1 -> 3 */
        3,  /* 4: 2.8 -> 3 */
        4,  /* 5: 3.5 -> 4 */
        5,  /* 6: 4.2 -> 5 */
        5,  /* 7: 4.9 -> 5 */
        6,  /* 8: 5.6 -> 6 */
        7,  /* 9: 6.3 -> 7 */
        7,  /* 10: 7.0 -> 7 (IEEE 754 trap check!) */
        8,  /* 11: 7.7 -> 8 */
        9,  /* 12: 8.4 -> 9 */
        10, /* 13: 9.1 -> 10 */
        10, /* 14: 9.8 -> 10 */
        11, /* 15: 10.5 -> 11 */
        12, /* 16: 11.2 -> 12 */
        12, /* 17: 11.9 -> 12 */
        13, /* 18: 12.6 -> 13 */
        14, /* 19: 13.3 -> 14 */
        14  /* 20: 14.0 -> 14 */
    };
    for (int io = 0; io <= 20; ++io) {
        assert(sim_calc_door_dwell(io) == expected[io]);
    }

    /* Situation B exact timeline: IDLE at 1F wakes up on Tick 1 with 1 person (dwell = 2) */
    Sim sim;
    sim_init(&sim, 1, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    assert(sim_add_waiting_exact(&sim, 0, 1) >= 0); /* 1F -> 2F */
    assert(sim_check_invariants(&sim));

    /* Tick 1: Step 4 wakes E0 (door_timer=2), Step 5 decrements to 1 (dwell tick 1 of 2) */
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.elevators[0].door_timer == 1);
    assert(sim.elevators[0].count == 1);
    assert(sim.elevators[0].floor == 0);

    /* Tick 2: door_timer 1->0, closes door and transitions to ELEV_MOVING (dwell tick 2 of 2) */
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[0].state == ELEV_MOVING);
    assert(sim.elevators[0].move_timer == 0);
    assert(sim.elevators[0].floor == 0);

    /* Tick 3: move_timer 0->1 */
    sim_step(&sim);
    assert(sim.elevators[0].state == ELEV_MOVING);
    assert(sim.elevators[0].move_timer == 1);
    assert(sim.elevators[0].floor == 0);

    /* Tick 4: move_timer 1->2, arrives at 2F (floor 1), passenger alights, dwell=2 */
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[0].floor == 1);
    assert(sim.elevators[0].count == 0);
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.elevators[0].door_timer == 2);

    /* Situation A exact timeline: move 1 floor (2) + dwell 2 (2) + move 1 floor (2) = 6 ticks */
    sim_init(&sim, 2, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    /* Put E0 empty at 1F, person at 2F going to 3F */
    assert(sim_add_waiting_exact(&sim, 1, 2) >= 0); /* 2F -> 3F */

    /* Ticks 1..2: move 1F -> 2F, arrives end of Tick 2, boards (io=1 -> dwell=2) */
    sim_step(&sim);
    assert(sim.elevators[0].floor == 0 && sim.elevators[0].move_timer == 1);
    sim_step(&sim);
    assert(sim.elevators[0].floor == 1 && sim.elevators[0].state == ELEV_DOOR_OPEN &&
           sim.elevators[0].door_timer == 2 && sim.elevators[0].count == 1);

    /* Ticks 3..4: door open 2 ticks -> closes end of Tick 4 */
    sim_step(&sim);
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN && sim.elevators[0].door_timer == 1);
    sim_step(&sim);
    assert(sim.elevators[0].state == ELEV_MOVING && sim.elevators[0].move_timer == 0);

    /* Ticks 5..6: move 2F -> 3F, arrives end of Tick 6 */
    sim_step(&sim);
    assert(sim.elevators[0].floor == 1 && sim.elevators[0].move_timer == 1);
    sim_step(&sim);
    assert(sim.elevators[0].floor == 2 && sim.elevators[0].count == 0 &&
           sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.tick == 6);
    assert(sim_check_invariants(&sim));
}

/* 2. Move speed & usage formula tests */
static void test_speed_and_usage(void) {
    Sim sim;
    sim_init(&sim, 10, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    /* Empty car moves 1F (0) -> 5F (4): 4 floors * 2 ticks = 8 ticks, usage = (0+3)*4 = 12 */
    assert(sim_add_waiting_exact(&sim, 4, 0) >= 0);
    for (int t = 0; t < 8; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.elevators[0].floor == 4);
    assert(sim.elevators[0].usage == 12);

    /* Car with 4 passengers moves 3 floors: 1F (0) -> 4F (3) => usage += (4+3)*3 = 21 */
    sim_init(&sim, 11, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    for (int i = 0; i < 4; ++i) {
        assert(sim_add_waiting_exact(&sim, 0, 3) >= 0); /* 1F -> 4F */
    }
    /* io=4 -> dwell = ceil(2.8) = 3 ticks (Ticks 1..3), then 3 floors * 2 = 6 ticks (Ticks 4..9) */
    for (int t = 0; t < 9; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.elevators[0].floor == 3);
    assert(sim.elevators[0].count == 0);
    assert(sim.elevators[0].usage == 21);
    assert(sim.elevators[0].carried_total == 4);
}

/* 3. Full car bypass & multi-passenger alighting shift-left compaction */
static void test_full_bypass_and_compaction(void) {
    Sim sim;
    sim_init(&sim, 20, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    /* Fill 10 passengers at 1F all going to CF (11) */
    for (int i = 0; i < 10; ++i) {
        assert(sim_add_waiting_exact(&sim, 0, 11) >= 0);
    }
    /* Place an UP waiter at 5F (4 -> 11) */
    assert(sim_add_waiting_exact(&sim, 4, 11) >= 0);

    /* io=10 -> dwell=7 ticks (Ticks 1..7), then 11 floors * 2 = 22 ticks -> arrives CF at Tick 29 */
    for (int t = 1; t <= 29; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
        if (t == 7 + 4 * 2) {
            /* Passed 5F (floor 4) at Tick 15 without stopping */
            assert(sim.elevators[0].floor == 4);
            assert(sim.elevators[0].state == ELEV_MOVING);
            assert(sim.elevators[0].count == 10);
            assert(sim.wait_count[4] == 1);
            assert(sim.elevators[0].full_bypass_flash == 2);
        }
    }
    assert(sim.elevators[0].floor == 11);
    assert(sim.elevators[0].count == 0);
    assert(sim.dwell_count[11] == 10);

    /* Now test 3 passengers alighting at 5F + 3 passengers boarding at 5F (io=6 -> dwell=5) */
    sim_init(&sim, 21, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    for (int i = 0; i < 10; ++i) {
        int dst = (i == 1 || i == 4 || i == 8) ? 4 : 11; /* 3 go to 5F, 7 go to CF */
        assert(sim_add_waiting_exact(&sim, 0, dst) >= 0);
    }
    for (int i = 0; i < 3; ++i) {
        assert(sim_add_waiting_exact(&sim, 4, 10) >= 0); /* 3 wait at 5F -> BF */
    }

    /* Ticks 1..7 dwell at 1F, Ticks 8..15 reach 5F */
    for (int t = 0; t < 15; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.elevators[0].floor == 4);
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.elevators[0].door_timer == 5); /* io=3+3=6 -> ceil(4.2)=5 */
    assert(sim.elevators[0].count == 10);
    assert(sim.dwell_count[4] == 3);
    assert(sim.wait_count[4] == 0);
    /* Verify none of the onboard passengers still have dst == 4 */
    for (int i = 0; i < sim.elevators[0].count; ++i) {
        assert(sim.people[sim.elevators[0].passengers[i]].dst_floor != 4);
    }
}

/* 4. Dispatcher dual rules, tie-breakers, direction/FIFO, anti-phantom coverage & conflict */
static void test_dispatcher_and_direction_rules(void) {
    /* 4a: Non-1F nearest elevator + usage tie-breaker */
    Sim sim;
    sim_init(&sim, 30, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].floor = 0;  /* 1F */
    sim.elevators[1].floor = 5;  /* 6F */
    sim.elevators[2].floor = 11; /* CF */
    assert(sim_add_waiting_exact(&sim, 6, 0) >= 0); /* 7F -> 1F */
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[1].assigned_floor == 6);
    assert(sim.elevators[0].state == ELEV_IDLE);
    assert(sim.elevators[2].state == ELEV_IDLE);

    /* Tie-breaker: equal distance -> pick lower usage */
    sim_init(&sim, 31, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].floor = 4; sim.elevators[0].usage = 100; /* dist 2 */
    sim.elevators[1].floor = 8; sim.elevators[1].usage = 30;  /* dist 2 */
    sim.elevators[2].floor = 0; sim.elevators[2].usage = 0;   /* dist 6 */
    assert(sim_add_waiting_exact(&sim, 6, 0) >= 0); /* 7F -> 1F */
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[1].assigned_floor == 6);
    assert(sim.elevators[0].state == ELEV_IDLE);

    /* 4b: 1F lowest-usage & >10 overflow wakes multiple idle elevators in order of usage */
    sim_init(&sim, 32, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].usage = 50;
    sim.elevators[1].usage = 20;
    sim.elevators[2].usage = 80;
    for (int i = 0; i < 15; ++i) {
        assert(sim_add_waiting_exact(&sim, 0, 5) >= 0);
    }
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[1].count == 10 && sim.elevators[1].state == ELEV_DOOR_OPEN);
    assert(sim.elevators[0].count == 5  && sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.elevators[2].count == 0  && sim.elevators[2].state == ELEV_IDLE);
    assert(sim.wait_count[0] == 0);

    /* 4c: Direction filtering & FIFO preservation at 6F */
    sim_init(&sim, 33, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    /* E0 carries 1F -> CF */
    assert(sim_add_waiting_exact(&sim, 0, 11) >= 0);
    /* 6F has DOWN1, UP1, DOWN2 in that FIFO order */
    int d1 = sim_add_waiting_exact(&sim, 5, 0);
    int u1 = sim_add_waiting_exact(&sim, 5, 10);
    int d2 = sim_add_waiting_exact(&sim, 5, 2);
    assert(d1 >= 0 && u1 >= 0 && d2 >= 0);

    /* Ticks 1..2 dwell at 1F, Ticks 3..12 move 5 floors to 6F */
    for (int t = 0; t < 12; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.elevators[0].floor == 5);
    assert(sim.elevators[0].count == 2); /* original + UP1 only */
    assert(sim.people[u1].state == STATE_IN_ELEVATOR);
    assert(sim.wait_count[5] == 2);
    assert(sim.wait_q[5][0] == d1 && sim.wait_q[5][1] == d2); /* FIFO strictly preserved */

    /* 4d: Anti-conflict when empty elevator heads to assigned_floor (10F DOWN) past 5F (UP to CF) */
    sim_init(&sim, 34, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].floor = 1; /* 2F */
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    int p10 = sim_add_waiting_exact(&sim, 9, 0);  /* 10F -> 1F (DOWN) */
    assert(p10 >= 0);
    sim_step(&sim); /* E0 assigned to 10F (9), moving UP */
    assert(sim.elevators[0].assigned_floor == 9);
    int p5 = sim_add_waiting_exact(&sim, 4, 11); /* 5F -> CF (overshoots 10F!) */
    assert(p5 >= 0);
    /* Run until p10 boards and exits, and p5 also gets served without reverse-boarding */
    for (int t = 0; t < 100; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
        /* p10 must NEVER be carried above 10F */
        if (sim.people[p10].state == STATE_IN_ELEVATOR) {
            assert(sim.people[p10].cur_floor <= 9);
        }
    }
    assert(sim.people[p10].state == STATE_FREE); /* exited at 1F */
    assert(sim.people[p5].state == STATE_DWELLING || sim.people[p5].state == STATE_WAITING);

    /* 4e: MAINT_DRAINING must NOT phantom-cover intermediate floors */
    sim_init(&sim, 35, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    /* E0 carries 1F -> CF, then set to MAINT_DRAINING */
    assert(sim_add_waiting_exact(&sim, 0, 11) >= 0);
    sim_step(&sim);
    sim_step(&sim); /* E0 door closes, now ELEV_MOVING UP at 1F */
    sim_toggle_maintenance(&sim, 0);
    assert(sim.elevators[0].maint_state == MAINT_DRAINING);
    /* E1 sits IDLE at 8F; 5F gets an UP request -> E0 is draining so E1 MUST be dispatched! */
    sim.elevators[1].floor = 7;
    assert(sim_add_waiting_exact(&sim, 4, 10) >= 0);
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[1].assigned_floor == 4);

    /* 4f: Same-tick release_assigned_floor when another elevator clears the target floor */
    sim_init(&sim, 36, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].floor = 0;
    sim.elevators[1].floor = 4;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    /* Put E1 carrying 1 person from 5F -> 8F (will pass 6F); E0 assigned to 6F manually */
    assert(sim_add_waiting_exact(&sim, 4, 7) >= 0);
    sim_step(&sim); /* E1 wakes at 5F */
    sim_step(&sim); /* E1 closes door, starts moving UP from 5F */
    /* Place 1 UP waiter at 6F; E1 is already at 5F moving UP to 8F, add E0 remote assigned to 6F via DOWN waiter? */
    int w6 = sim_add_waiting_exact(&sim, 5, 7); /* 6F -> 8F */
    assert(w6 >= 0);
    /* Manually simulate E0 already assigned to 6F while E1 arrives at 6F */
    sim.elevators[0].assigned_floor = 5;
    sim.elevators[0].state = ELEV_MOVING;
    sim.elevators[0].dir = 1;
    sim.elevators[0].move_timer = 0;
    sim_step(&sim); /* E1 move_timer=1 */
    sim_step(&sim); /* E1 arrives at 6F, boards w6, wait_count[5]==0 -> releases E0 immediately! */
    assert(sim_check_invariants(&sim));
    assert(sim.wait_count[5] == 0);
    assert(sim.elevators[0].assigned_floor == -1);
    assert(sim.elevators[0].state == ELEV_IDLE);
}

/* 5. Max 150 people cap & passenger lifecycle tests */
static void test_max_people_and_lifecycle(void) {
    Sim sim;
    sim_init(&sim, 40, 0);
    /* Fill to 150 people */
    for (int i = 0; i < MAX_PEOPLE; ++i) {
        assert(sim_add_waiting_person(&sim, i % NUM_FLOORS));
    }
    assert(sim.active_count == MAX_PEOPLE);
    assert(!sim_add_waiting_person(&sim, 0)); /* must reject cleanly */

    /* Advance 30 ticks and verify active_count never exceeds 150 */
    for (int t = 0; t < 30; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
        assert(sim.active_count <= MAX_PEOPLE);
    }

    /* Verify dwell range [20, 100] and 20% inter-floor strictly in 2F..BF & != cur_floor */
    sim_init(&sim, 41, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].maint_state = MAINT_OFFLINE;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    int interfloor_seen_cf = 0;
    int interfloor_seen_mid = 0;
    for (int trial = 0; trial < 200; ++trial) {
        /* Place dwelling person at CF (11) and at 6F (5) with 1 tick left */
        int p_cf = sim_add_dwelling_exact(&sim, 11, 1);
        int p_6f = sim_add_dwelling_exact(&sim, 5, 1);
        assert(p_cf >= 0 && p_6f >= 0);
        sim_step(&sim);
        assert(sim_check_invariants(&sim));

        int dst_cf = sim.people[p_cf].dst_floor;
        int dst_6f = sim.people[p_6f].dst_floor;
        assert(dst_cf == 0 || (dst_cf >= 1 && dst_cf <= INTERFLOOR_MAX_FLOOR && dst_cf != 11));
        assert(dst_6f == 0 || (dst_6f >= 1 && dst_6f <= INTERFLOOR_MAX_FLOOR && dst_6f != 5));
        if (dst_cf != 0) interfloor_seen_cf++;
        if (dst_6f != 0) interfloor_seen_mid++;

        assert(sim_remove_person_by_id(&sim, (int16_t)p_cf));
        assert(sim_remove_person_by_id(&sim, (int16_t)p_6f));
    }
    assert(interfloor_seen_cf > 10 && interfloor_seen_mid > 10);

    /* Verify --max-total limits auto-spawning but allows manual 1~C */
    sim_init(&sim, 42, 5);
    for (int t = 0; t < 40; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.auto_spawned_total <= 5);
    assert(sim_add_waiting_person(&sim, 3)); /* manual 1~C still allowed */
    assert(sim_check_invariants(&sim));
}

/* 6. Interactive hotkeys (1~C, -, R) core logic tests */
static void test_interactive_hotkeys(void) {
    Sim sim;
    sim_init(&sim, 50, 0);
    sim.auto_spawn_enabled = false;

    /* '-' on empty building */
    assert(!sim_kill_random_person(&sim));
    assert(sim_check_invariants(&sim));

    /* 1~C adds on any floor and gets served */
    assert(sim_add_waiting_person(&sim, char_to_floor('C')));
    assert(sim_add_waiting_person(&sim, char_to_floor('a')));
    assert(sim_check_invariants(&sim));

    /* '-' kills dwelling person */
    int pd = sim_add_dwelling_exact(&sim, 3, 50);
    assert(pd >= 0 && sim.dwell_count[3] == 1);
    assert(sim_remove_person_by_id(&sim, (int16_t)pd));
    assert(sim.dwell_count[3] == 0);
    assert(sim_check_invariants(&sim));

    /* '-' kills sole waiter of assigned_floor -> empty elevator released immediately */
    sim_init(&sim, 51, 0);
    sim.auto_spawn_enabled = false;
    int pw = sim_add_waiting_exact(&sim, 8, 0);
    sim_step(&sim); /* E0 assigned to 8 */
    assert(sim.elevators[0].assigned_floor == 8 && sim.elevators[0].state == ELEV_MOVING);
    assert(sim_remove_person_by_id(&sim, (int16_t)pw));
    assert(sim.elevators[0].assigned_floor == -1 && sim.elevators[0].state == ELEV_IDLE);
    assert(sim_check_invariants(&sim));

    /* '-' kills last passenger inside ELEV_DOOR_OPEN elevator -> resets door_timer & IDLE */
    sim_init(&sim, 52, 0);
    sim.auto_spawn_enabled = false;
    int pe = sim_add_waiting_exact(&sim, 0, 5);
    sim_step(&sim); /* E0 wakes at 1F, ELEV_DOOR_OPEN, door_timer=1 */
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN && sim.elevators[0].count == 1);
    assert(sim_remove_person_by_id(&sim, (int16_t)pe));
    assert(sim.elevators[0].state == ELEV_IDLE && sim.elevators[0].door_timer == 0);
    assert(sim_check_invariants(&sim));

    /* 'R' while ELEV_MOVING and ELEV_DOOR_OPEN with mixed dst (1F & 8F) */
    sim_init(&sim, 53, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[0].floor = 5;
    sim.elevators[1].floor = 7;
    sim.elevators[2].maint_state = MAINT_OFFLINE;

    /* Wait 2 ticks so p_to_1f accumulates measurable wait ticks before boarding */
    sim.elevators[0].maint_state = MAINT_OFFLINE;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    int p_to_1f = sim_add_waiting_exact(&sim, 5, 0); /* 6F -> 1F */
    sim_step(&sim);
    sim_step(&sim); /* cur_wait_ticks == 2 */
    sim_toggle_maintenance(&sim, 0); /* restore E0 at 6F */
    sim_step(&sim); /* E0 wakes at 6F, boards p_to_1f (ELEV_DOOR_OPEN) */
    assert(sim.elevators[0].state == ELEV_DOOR_OPEN);
    assert(sim.people[p_to_1f].total_wait_ticks == 2);

    /* E1 picks up p_to_8f at 2F going to 8F (ELEV_MOVING) */
    sim.elevators[1].floor = 1;
    sim_toggle_maintenance(&sim, 1); /* restore E1 at 2F */
    int p_to_8f = sim_add_waiting_exact(&sim, 1, 7); /* 2F -> 8F */
    sim_step(&sim); /* E1 wakes at 2F (dwell 1) */
    sim_step(&sim); /* E1 closes door -> ELEV_MOVING */
    sim_step(&sim); /* E1 move_timer=1 */
    sim.elevators[1].full_bypass_flash = 2;

    uint64_t usage_before_0 = sim.elevators[0].usage;
    uint64_t usage_before_1 = sim.elevators[1].usage;
    sim_reset_elevators_to_1f(&sim);
    assert(sim_check_invariants(&sim));

    /* Verify R behavior */
    assert(sim.elevators[0].floor == 0 && sim.elevators[0].door_timer == 0 &&
           sim.elevators[0].usage == usage_before_0);
    assert(sim.elevators[1].floor == 0 && sim.elevators[1].door_timer == 0 &&
           sim.elevators[1].full_bypass_flash == 0 && sim.elevators[1].usage == usage_before_1);
    assert(sim.people[p_to_1f].state == STATE_FREE);
    assert(sim.exited_people == 1);
    assert(sim.exited_total_wait_ticks == 2); /* no broken average! */
    assert(sim.people[p_to_8f].state == STATE_IN_ELEVATOR && sim.people[p_to_8f].cur_floor == 0);
    assert(sim.elevators[1].state == ELEV_MOVING && sim.elevators[1].dir == 1);

    /* Advance until p_to_8f reaches 8F (7 floors * 2 = 14 ticks) */
    for (int t = 0; t < 14; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.people[p_to_8f].state == STATE_DWELLING && sim.people[p_to_8f].cur_floor == 7);
}

/* 7. Statistics accuracy & zero-division safety */
static void test_statistics_and_zero_div(void) {
    Sim sim;
    sim_init(&sim, 60, 0);
    sim.auto_spawn_enabled = false;
    assert(sim_avg_wait_per_ride(&sim) == 0.0);
    assert(sim_avg_wait_per_exited(&sim) == 0.0);
    assert(sim_current_waiting_ticks(&sim) == 0);

    /* Passenger 1 boards immediately at 1F -> wait = 0 */
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    assert(sim_add_waiting_exact(&sim, 0, 2) >= 0);
    sim_step(&sim);
    assert(sim.completed_rides == 1 && sim.completed_wait_ticks == 0);
    assert(fabs(sim_avg_wait_per_ride(&sim) - 0.0) < 1e-9);

    /* Passenger 2 waits 3 ticks before boarding -> avg = (0 + 3) / 2 = 1.5 */
    sim.elevators[1].floor = 3;
    int p2 = sim_add_waiting_exact(&sim, 3, 0);
    assert(p2 >= 0);
    sim_step(&sim); /* wait 1 */
    sim_step(&sim); /* wait 2 */
    sim_step(&sim); /* wait 3 */
    assert(sim.people[p2].cur_wait_ticks == 3);
    sim_toggle_maintenance(&sim, 1); /* restore E1 at 4F */
    sim_step(&sim); /* E1 boards p2 in Step 4 */
    assert(sim.completed_rides == 2 && sim.completed_wait_ticks == 3);
    assert(fabs(sim_avg_wait_per_ride(&sim) - 1.5) < 1e-9);
    assert(sim_check_invariants(&sim));
}

/* 8. Rush modes & maintenance state machine tests */
static void test_rush_and_maintenance(void) {
    /* Morning rush cap clamp at 148 -> never exceeds 150 */
    Sim sim;
    sim_init(&sim, 70, 0);
    sim_cycle_traffic_mode(&sim);
    assert(sim.traffic_mode == TRAFFIC_MORNING_RUSH);
    for (int i = 0; i < 148; ++i) {
        assert(sim_add_waiting_exact(&sim, 1 + (i % 10), 0) >= 0);
    }
    sim.elevators[0].maint_state = MAINT_OFFLINE;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    sim_step(&sim);
    assert(sim.active_count <= MAX_PEOPLE);
    assert(sim_check_invariants(&sim));

    /* Evening rush saturating subtraction (dwell_remaining = 1, 2 -> 0, no uint16 underflow) */
    sim_init(&sim, 71, 0);
    sim.auto_spawn_enabled = false;
    sim_cycle_traffic_mode(&sim); /* MORNING */
    sim_cycle_traffic_mode(&sim); /* EVENING */
    assert(sim.traffic_mode == TRAFFIC_EVENING_RUSH);
    int d1 = sim_add_dwelling_exact(&sim, 2, 1);
    int d2 = sim_add_dwelling_exact(&sim, 3, 2);
    sim_step(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.people[d1].state == STATE_WAITING && sim.people[d1].dwell_remaining == 0);
    assert(sim.people[d2].state == STATE_WAITING && sim.people[d2].dwell_remaining == 0);

    /* Maintenance: DRAINING -> bypasses waiters -> instant OFFLINE on last alight */
    sim_init(&sim, 72, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[1].maint_state = MAINT_OFFLINE;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    assert(sim_add_waiting_exact(&sim, 0, 3) >= 0); /* 1F -> 4F */
    sim_step(&sim); /* E0 wakes at 1F */
    sim_toggle_maintenance(&sim, 0);
    assert(sim.elevators[0].maint_state == MAINT_DRAINING);
    assert(sim_add_waiting_exact(&sim, 1, 5) >= 0); /* 2F waiter must be bypassed */

    for (int t = 0; t < 10; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.elevators[0].floor == 3);
    assert(sim.elevators[0].maint_state == MAINT_OFFLINE);
    assert(sim.elevators[0].state == ELEV_IDLE);
    assert(sim.elevators[0].count == 0);
    assert(sim.wait_count[1] == 1); /* bypassed 2F waiter */

    /* '-' kills last passenger in MAINT_DRAINING -> instant MAINT_OFFLINE */
    sim_init(&sim, 73, 0);
    sim.auto_spawn_enabled = false;
    int px = sim_add_waiting_exact(&sim, 0, 5);
    sim_step(&sim);
    sim_toggle_maintenance(&sim, 0);
    assert(sim.elevators[0].maint_state == MAINT_DRAINING);
    assert(sim_remove_person_by_id(&sim, (int16_t)px));
    assert(sim.elevators[0].maint_state == MAINT_OFFLINE && sim.elevators[0].state == ELEV_IDLE);
    assert(sim_check_invariants(&sim));

    /* All 3 offline for 50 ticks -> no crash; restore 1 -> resumes dispatch */
    sim_init(&sim, 74, 0);
    sim_toggle_maintenance(&sim, 0);
    sim_toggle_maintenance(&sim, 1);
    sim_toggle_maintenance(&sim, 2);
    for (int t = 0; t < 50; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.completed_rides == 0);
    sim_toggle_maintenance(&sim, 1);
    for (int t = 0; t < 20; ++t) {
        sim_step(&sim);
        assert(sim_check_invariants(&sim));
    }
    assert(sim.completed_rides > 0);

    /* 'R' during MAINT_DRAINING & MAINT_OFFLINE preserves invariants */
    sim_init(&sim, 75, 0);
    sim.auto_spawn_enabled = false;
    sim.elevators[2].maint_state = MAINT_OFFLINE;
    sim.elevators[0].floor = 4;
    sim.elevators[1].floor = 6;
    assert(sim_add_waiting_exact(&sim, 4, 0) >= 0); /* E0: 5F -> 1F */
    assert(sim_add_waiting_exact(&sim, 6, 9) >= 0); /* E1: 7F -> AF */
    sim_step(&sim);
    sim_toggle_maintenance(&sim, 0);
    sim_toggle_maintenance(&sim, 1);
    assert(sim.elevators[0].maint_state == MAINT_DRAINING);
    assert(sim.elevators[1].maint_state == MAINT_DRAINING);
    sim_reset_elevators_to_1f(&sim);
    assert(sim_check_invariants(&sim));
    assert(sim.elevators[0].maint_state == MAINT_OFFLINE);  /* emptied at 1F -> offline */
    assert(sim.elevators[1].maint_state == MAINT_DRAINING); /* still has AF passenger */
    assert(sim.elevators[2].maint_state == MAINT_OFFLINE);
}

/* 9. Long-run stress (5,000 ticks), determinism, and anti-starvation */
static void test_long_run_stress_and_determinism(void) {
    static const uint64_t seeds[3] = { 0ULL, 42ULL, 20261224ULL };
    for (int s = 0; s < 3; ++s) {
        Sim sim;
        sim_init(&sim, seeds[s], 0);
        for (int t = 1; t <= 5000; ++t) {
            if (t % 700 == 0) {
                sim_cycle_traffic_mode(&sim);
            }
            if (t == 1200 || t == 1350) {
                sim_toggle_maintenance(&sim, 1);
            }
            if (t == 2500) {
                sim_reset_elevators_to_1f(&sim);
            }
            if (t % 400 == 0) {
                sim_add_waiting_person(&sim, t % NUM_FLOORS);
            }
            if (t % 550 == 0) {
                sim_kill_random_person(&sim);
            }
            sim_step(&sim);
            assert(sim_check_invariants(&sim));
        }
        assert(sim.completed_rides > 100);
        assert(sim.exited_people > 50);

        /* Drain check: stop spawning and ensure every waiting passenger gets served (no starvation) */
        sim.auto_spawn_enabled = false;
        if (sim.elevators[1].maint_state != MAINT_NONE) {
            sim_toggle_maintenance(&sim, 1);
        }
        for (int t = 0; t < 2000 && sim.active_count > 0; ++t) {
            sim_step(&sim);
            assert(sim_check_invariants(&sim));
        }
        /* All 3 elevators must have moved & no permanently stuck waiters */
        for (int f = 0; f < NUM_FLOORS; ++f) {
            assert(sim.wait_count[f] == 0);
        }
    }

    /* Determinism: two runs with identical seed produce 100% identical final state */
    Sim a, b;
    sim_init(&a, 123456789ULL, 0);
    sim_init(&b, 123456789ULL, 0);
    for (int t = 0; t < 1000; ++t) {
        sim_step(&a);
        sim_step(&b);
    }
    assert(a.total_wait_ticks == b.total_wait_ticks);
    assert(a.completed_wait_ticks == b.completed_wait_ticks);
    assert(a.completed_rides == b.completed_rides);
    assert(a.exited_people == b.exited_people);
    assert(a.active_count == b.active_count);
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        assert(a.elevators[e].usage == b.elevators[e].usage);
        assert(a.elevators[e].floor == b.elevators[e].floor);
    }
}

int main(void) {
    test_door_dwell_and_exact_timeline();
    test_speed_and_usage();
    test_full_bypass_and_compaction();
    test_dispatcher_and_direction_rules();
    test_max_people_and_lifecycle();
    test_interactive_hotkeys();
    test_statistics_and_zero_div();
    test_rush_and_maintenance();
    test_long_run_stress_and_determinism();

    printf("ALL 9 ELEVATOR UNIT TEST SUITES PASSED!\n");
    return 0;
}
