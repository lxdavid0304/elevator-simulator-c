/* <stdbool.h> MUST be included before <curses.h> for C11/PDCurses compatibility */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <curses.h>

#include "ui.h"

enum {
    CP_DEFAULT = 1,
    CP_HEADER  = 2,
    CP_WAIT_MD = 3, /* 20..39 ticks: yellow */
    CP_WAIT_HI = 4, /* >=40 ticks: bold red */
    CP_OPEN    = 5, /* door open: bold green */
    CP_MOVING  = 6, /* moving car: cyan */
    CP_DRAIN   = 7, /* maintenance draining: magenta */
    CP_OFFLINE = 8, /* offline / full bypass alert: red */
    CP_DWELL   = 9  /* dwelling people: dim/white */
};

static bool g_ui_active = false;
static bool g_has_color = false;

bool ui_init(void) {
    if (g_ui_active) {
        return true;
    }
    if (initscr() == NULL) {
        return false;
    }
    g_ui_active = true;

    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
    curs_set(0);

    g_has_color = (has_colors() == TRUE);
    if (g_has_color) {
        start_color();
        short bg = COLOR_BLACK;
        if (use_default_colors() == OK) {
            bg = -1;
        }
        init_pair(CP_DEFAULT, COLOR_WHITE,   bg);
        init_pair(CP_HEADER,  COLOR_CYAN,    bg);
        init_pair(CP_WAIT_MD, COLOR_YELLOW,  bg);
        init_pair(CP_WAIT_HI, COLOR_RED,     bg);
        init_pair(CP_OPEN,    COLOR_GREEN,   bg);
        init_pair(CP_MOVING,  COLOR_CYAN,    bg);
        init_pair(CP_DRAIN,   COLOR_MAGENTA, bg);
        init_pair(CP_OFFLINE, COLOR_RED,     bg);
        init_pair(CP_DWELL,   COLOR_WHITE,   bg);
    }

    erase();
    refresh();
    return true;
}

void ui_shutdown(void) {
    if (g_ui_active) {
        endwin();
        g_ui_active = false;
    }
}

void ui_handle_resize(void) {
    if (!g_ui_active) {
        return;
    }
    resize_term(0, 0);
    erase();
}

UiEvent ui_poll_event(void) {
    UiEvent ev;
    ev.type = UI_EVT_NONE;
    ev.floor = -1;

    if (!g_ui_active) {
        return ev;
    }

    int ch = getch();
    if (ch == ERR) {
        return ev;
    }

    if (ch == KEY_RESIZE) {
        ev.type = UI_EVT_RESIZE;
        return ev;
    }
    if (ch == 'q' || ch == 'Q' || ch == 3) { /* 3 = Ctrl+C backup */
        ev.type = UI_EVT_QUIT;
        return ev;
    }
    if (ch == ' ') {
        ev.type = UI_EVT_PAUSE;
        return ev;
    }
    if (ch == 'n' || ch == 'N') {
        ev.type = UI_EVT_STEP;
        return ev;
    }
    if (ch == '[') {
        ev.type = UI_EVT_SLOWER;
        return ev;
    }
    if (ch == ']') {
        ev.type = UI_EVT_FASTER;
        return ev;
    }
    if (ch == 'r' || ch == 'R') {
        ev.type = UI_EVT_RESET_1F;
        return ev;
    }
    if (ch == '-') {
        ev.type = UI_EVT_KILL_PERSON;
        return ev;
    }
    if (ch == 's' || ch == 'S') {
        ev.type = UI_EVT_CYCLE_MODE;
        return ev;
    }
    if (ch == KEY_F(1) || ch == '!') {
        ev.type = UI_EVT_TOGGLE_MAINT_1;
        return ev;
    }
    if (ch == KEY_F(2) || ch == '@') {
        ev.type = UI_EVT_TOGGLE_MAINT_2;
        return ev;
    }
    if (ch == KEY_F(3) || ch == '#') {
        ev.type = UI_EVT_TOGGLE_MAINT_3;
        return ev;
    }

    int floor = char_to_floor(ch);
    if (floor >= 0) {
        ev.type = UI_EVT_ADD_FLOOR;
        ev.floor = floor;
        return ev;
    }

    return ev;
}

/* ---------- Formatting Helpers ---------- */

static void draw_hline_ascii(int row, int col, int len) {
    if (len <= 0) {
        return;
    }
    mvhline(row, col, ACS_HLINE, len);
}

static void format_usage_cell(uint64_t usage, char out[9]) {
    char num[16];
    if (usage < 100000ULL) {
        snprintf(num, sizeof(num), "%llu", (unsigned long long)usage);
    } else if (usage < 1000000ULL) {
        snprintf(num, sizeof(num), "%.1fk", (double)usage / 1000.0);
    } else {
        snprintf(num, sizeof(num), "%.2fM", (double)usage / 1000000.0);
    }
    int len = (int)strlen(num);
    if (len > 8) {
        len = 8;
    }
    int pad_l = (8 - len) / 2;
    for (int i = 0; i < 8; ++i) {
        out[i] = '_';
    }
    for (int i = 0; i < len; ++i) {
        out[pad_l + i] = num[i];
    }
    out[8] = '\0';
}

static void format_elev_status_cell(const Elevator *el, char out[9]) {
    char tmp[24];
    if (el->maint_state == MAINT_OFFLINE) {
        snprintf(tmp, sizeof(tmp), "OFFLINE");
    } else if (el->maint_state == MAINT_DRAINING) {
        snprintf(tmp, sizeof(tmp), "DRN(%u)", (unsigned)el->count);
    } else if (el->full_bypass_flash > 0) {
        snprintf(tmp, sizeof(tmp), " FULL!");
    } else if (el->state == ELEV_DOOR_OPEN) {
        snprintf(tmp, sizeof(tmp), "OPEN(%u)", (unsigned)el->door_timer);
    } else if (el->state == ELEV_MOVING) {
        if (el->assigned_floor >= 0) {
            snprintf(tmp, sizeof(tmp), "%s->%cF",
                     (el->dir > 0) ? "UP" : "DN",
                     floor_to_char(el->assigned_floor));
        } else {
            snprintf(tmp, sizeof(tmp), "%s(%u)",
                     (el->dir > 0) ? "UP" : "DN",
                     (unsigned)el->count);
        }
    } else {
        snprintf(tmp, sizeof(tmp), "  IDLE");
    }
    /* Copy up to 8 chars and right-pad to exact 8-char width */
    int len = (int)strlen(tmp);
    if (len > 8) {
        len = 8;
    }
    memcpy(out, tmp, (size_t)len);
    for (int i = len; i < 8; ++i) {
        out[i] = ' ';
    }
    out[8] = '\0';
}

static char rider_count_char(uint8_t count) {
    if (count <= 9) {
        return (char)('0' + count);
    }
    return 'A'; /* 10 riders */
}

static void draw_elevator_cell(int row, int col, const Elevator *el, int floor) {
    if (el->floor != floor) {
        mvprintw(row, col, "        ");
        return;
    }

    char c = rider_count_char(el->count);
    char box[9];
    attr_t attr = A_NORMAL;

    if (el->maint_state == MAINT_OFFLINE) {
        snprintf(box, sizeof(box), " X OFF  ");
        if (g_has_color) attr = COLOR_PAIR(CP_OFFLINE) | A_BOLD;
    } else if (el->maint_state == MAINT_DRAINING) {
        snprintf(box, sizeof(box), " ! %c !  ", c);
        if (g_has_color) attr = COLOR_PAIR(CP_DRAIN) | A_BOLD;
    } else if (el->full_bypass_flash > 0 || (el->count == ELEVATOR_CAP && el->state == ELEV_MOVING)) {
        snprintf(box, sizeof(box), "%s %c %s",
                 (el->dir > 0) ? " +" : " -",
                 c,
                 (el->dir > 0) ? "+ " : "- ");
        if (g_has_color) attr = COLOR_PAIR(CP_OFFLINE) | A_BOLD;
    } else if (el->state == ELEV_DOOR_OPEN) {
        snprintf(box, sizeof(box), " [ %c ]  ", c);
        if (g_has_color) attr = COLOR_PAIR(CP_OPEN) | A_BOLD;
    } else if (el->state == ELEV_MOVING) {
        if (el->dir > 0) {
            snprintf(box, sizeof(box), " + %c +  ", c);
        } else {
            snprintf(box, sizeof(box), " - %c -  ", c);
        }
        if (g_has_color) attr = COLOR_PAIR(CP_MOVING) | A_BOLD;
    } else {
        snprintf(box, sizeof(box), " | %c |  ", c);
        if (g_has_color) attr = COLOR_PAIR(CP_DEFAULT);
    }

    attron(attr);
    mvaddnstr(row, col, box, 8);
    attroff(attr);
}

static void draw_dwelling_zone(int row, int x_start, int zone_w, const Sim *sim, int floor) {
    int cnt = (int)sim->dwell_count[floor];
    if (cnt <= 0 || zone_w <= 2) {
        return;
    }
    int usable = zone_w - 2; /* 1-col left & right margin */
    int x = x_start + 1;
    char ch = floor_to_char(floor);

    /* Use spaced display only when ample space exists; otherwise pack cleanly */
    bool spaced = (cnt * 2 - 1 <= usable);
    int step = spaced ? 2 : 1;
    int max_fit = spaced ? ((usable + 1) / 2) : usable;

    attr_t attr = g_has_color ? (attr_t)COLOR_PAIR(CP_DWELL) : A_NORMAL;
    attron(attr);

    if (cnt <= max_fit) {
        for (int i = 0; i < cnt; ++i) {
            mvaddch(row, x + i * step, (chtype)ch);
        }
    } else {
        char suffix[16];
        int shown = usable - 4;
        if (shown < 1) {
            shown = 1;
        }
        int overflow = cnt - shown;
        snprintf(suffix, sizeof(suffix), "+%d", overflow);
        int slen = (int)strlen(suffix);
        if (shown + slen > usable) {
            shown = usable - slen;
            if (shown < 0) {
                shown = 0;
            }
            overflow = cnt - shown;
            snprintf(suffix, sizeof(suffix), "+%d", overflow);
            slen = (int)strlen(suffix);
        }
        for (int i = 0; i < shown; ++i) {
            mvaddch(row, x + i, (chtype)ch);
        }
        mvaddnstr(row, x + shown, suffix, usable - shown);
    }

    attroff(attr);
}

static void draw_waiting_zone(int row, int x_start, int zone_w, const Sim *sim, int floor) {
    int cnt = sim->wait_count[floor];
    if (cnt <= 0 || zone_w <= 2) {
        return;
    }
    int usable = zone_w - 2;
    int x = x_start + 1;

    bool spaced = (cnt * 2 - 1 <= usable);
    int step = spaced ? 2 : 1;
    int max_fit = spaced ? ((usable + 1) / 2) : usable;

    int shown = cnt;
    char suffix[16];
    suffix[0] = '\0';

    if (cnt > max_fit) {
        spaced = false;
        step = 1;
        shown = usable - 4;
        if (shown < 1) {
            shown = 1;
        }
        int overflow = cnt - shown;
        snprintf(suffix, sizeof(suffix), "+%d", overflow);
        int slen = (int)strlen(suffix);
        if (shown + slen > usable) {
            shown = usable - slen;
            if (shown < 0) {
                shown = 0;
            }
            overflow = cnt - shown;
            snprintf(suffix, sizeof(suffix), "+%d", overflow);
        }
    }

    for (int i = 0; i < shown; ++i) {
        int16_t pid = sim->wait_q[floor][i];
        const Person *p = &sim->people[pid];
        char dst_ch = floor_to_char(p->dst_floor);

        attr_t attr = A_NORMAL;
        if (g_has_color) {
            if (p->cur_wait_ticks >= 40U) {
                attr = COLOR_PAIR(CP_WAIT_HI) | A_BOLD;
            } else if (p->cur_wait_ticks >= 20U) {
                attr = COLOR_PAIR(CP_WAIT_MD) | A_BOLD;
            } else {
                attr = COLOR_PAIR(CP_DEFAULT);
            }
        }
        attron(attr);
        mvaddch(row, x + i * step, (chtype)dst_ch);
        attroff(attr);
    }

    if (suffix[0] != '\0') {
        attr_t attr = g_has_color ? (attr_t)(COLOR_PAIR(CP_WAIT_MD) | A_BOLD) : A_BOLD;
        attron(attr);
        mvaddnstr(row, x + shown, suffix, usable - shown);
        attroff(attr);
    }
}

void ui_render(const Sim *sim, bool paused, int tick_ms, uint64_t seed) {
    if (!g_ui_active) {
        return;
    }

    int rows = LINES;
    int cols = COLS;
    erase();

    if (cols < UI_MIN_COLS || rows < UI_MIN_ROWS) {
        mvprintw(rows / 2 - 1, 2, "Terminal too small: %dx%d (minimum required: %dx%d)",
                 cols, rows, UI_MIN_COLS, UI_MIN_ROWS);
        mvprintw(rows / 2, 2, "Please enlarge your terminal window, or press 'q' to quit.");
        refresh();
        return;
    }

    /* Dynamic horizontal budget:
     * [FL: 3][|][Dwell: dwell_w][|][Wait: wait_w][| E1:8 | E2:8 | E3:8 |]
     * Shaft block = 1 + 3*(8+1) = 28 cols; Floor label + sep = 4 cols; Mid sep = 1 col.
     * Remaining = cols - 33, split evenly between Dwell and Wait (never overflows!). */
    const int fl_w = 3;
    const int shaft_block_w = 28;
    const int rem = cols - (fl_w + 1) - 1 - shaft_block_w;
    const int dwell_w = rem / 2;
    const int wait_w = rem - dwell_w;

    const int x_fl_sep    = fl_w;                         /* 3 */
    const int x_dwell     = x_fl_sep + 1;                 /* 4 */
    const int x_mid_sep   = x_dwell + dwell_w;
    const int x_wait      = x_mid_sep + 1;
    const int x_shaft_0   = x_wait + wait_w;              /* '|' before E1 */
    const int x_e[3]      = { x_shaft_0 + 1, x_shaft_0 + 10, x_shaft_0 + 19 };

    /* Row 0: Title Banner */
    if (g_has_color) attron(COLOR_PAIR(CP_HEADER) | A_BOLD);
    mvprintw(0, 0, " 12-Floor 3-Elevator Central Control Simulator");
    if (g_has_color) attroff(COLOR_PAIR(CP_HEADER) | A_BOLD);

    const char *state_tag = paused ? "[PAUSED]" : "[RUNNING]";
    attr_t tag_attr = paused
        ? (g_has_color ? (attr_t)(COLOR_PAIR(CP_WAIT_MD) | A_BOLD) : A_BOLD)
        : (g_has_color ? (attr_t)(COLOR_PAIR(CP_OPEN) | A_BOLD) : A_BOLD);
    attron(tag_attr);
    mvprintw(0, cols - (int)strlen(state_tag) - 1, "%s", state_tag);
    attroff(tag_attr);

    /* Row 1: Runtime parameters */
    mvprintw(1, 0, " Tick: %-6llu | Mode: %-7s | Speed: %3dms | Active: %3d/%d | Seed: %llu",
             (unsigned long long)sim->tick,
             traffic_mode_name(sim->traffic_mode),
             tick_ms,
             sim->active_count,
             MAX_PEOPLE,
             (unsigned long long)seed);

    /* Row 2: Column Headers */
    mvprintw(2, 0, "FL ");
    mvaddch(2, x_fl_sep, ACS_VLINE);
    mvaddnstr(2, x_dwell + 1, "Dwelling (Floor)", dwell_w - 1);
    mvaddch(2, x_mid_sep, ACS_VLINE);
    mvaddnstr(2, x_wait + 1, "Waiting (Target)", wait_w - 1);
    mvaddch(2, x_shaft_0, ACS_VLINE);
    mvprintw(2, x_e[0], "   E1   "); mvaddch(2, x_e[0] + 8, ACS_VLINE);
    mvprintw(2, x_e[1], "   E2   "); mvaddch(2, x_e[1] + 8, ACS_VLINE);
    mvprintw(2, x_e[2], "   E3   "); mvaddch(2, x_e[2] + 8, ACS_VLINE);

    /* Row 3: Top Divider */
    draw_hline_ascii(3, 0, cols);
    mvaddch(3, x_fl_sep,  ACS_PLUS);
    mvaddch(3, x_mid_sep, ACS_PLUS);
    mvaddch(3, x_shaft_0, ACS_PLUS);
    mvaddch(3, x_e[0] + 8, ACS_PLUS);
    mvaddch(3, x_e[1] + 8, ACS_PLUS);
    mvaddch(3, x_e[2] + 8, ACS_PLUS);

    /* Rows 4..15: Floors CF (11) down to 1F (0) */
    for (int f = NUM_FLOORS - 1; f >= 0; --f) {
        int row = 4 + (NUM_FLOORS - 1 - f);
        mvprintw(row, 0, "%cF ", floor_to_char(f));
        mvaddch(row, x_fl_sep, ACS_VLINE);

        draw_dwelling_zone(row, x_dwell, dwell_w, sim, f);
        mvaddch(row, x_mid_sep, ACS_VLINE);

        draw_waiting_zone(row, x_wait, wait_w, sim, f);
        mvaddch(row, x_shaft_0, ACS_VLINE);

        for (int e = 0; e < NUM_ELEVATORS; ++e) {
            draw_elevator_cell(row, x_e[e], &sim->elevators[e], f);
            mvaddch(row, x_e[e] + 8, ACS_VLINE);
        }
    }

    /* Row 16: Shaft Bottom Divider */
    draw_hline_ascii(16, 0, cols);
    mvaddch(16, x_fl_sep,  ACS_PLUS);
    mvaddch(16, x_mid_sep, ACS_PLUS);
    mvaddch(16, x_shaft_0, ACS_PLUS);
    mvaddch(16, x_e[0] + 8, ACS_PLUS);
    mvaddch(16, x_e[1] + 8, ACS_PLUS);
    mvaddch(16, x_e[2] + 8, ACS_PLUS);

    /* Row 17: Usage Bar directly under shafts (Slide 12 style |___82___|) */
    mvprintw(17, 0, "USE");
    mvaddch(17, x_fl_sep, ACS_VLINE);
    mvaddnstr(17, x_dwell + 1, "Usage = (riders+3)*fl", dwell_w - 1);
    mvaddch(17, x_mid_sep, ACS_VLINE);
    char carried_buf[48];
    snprintf(carried_buf, sizeof(carried_buf), "Carried:%llu/%llu/%llu",
             (unsigned long long)sim->elevators[0].carried_total,
             (unsigned long long)sim->elevators[1].carried_total,
             (unsigned long long)sim->elevators[2].carried_total);
    mvaddnstr(17, x_wait + 1, carried_buf, wait_w - 1);

    mvaddch(17, x_shaft_0, ACS_VLINE);
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        char ucell[9];
        format_usage_cell(sim->elevators[e].usage, ucell);
        mvaddnstr(17, x_e[e], ucell, 8);
        mvaddch(17, x_e[e] + 8, ACS_VLINE);
    }

    /* Row 18: Elevator live status directly under usage */
    mvprintw(18, 0, "ST ");
    mvaddch(18, x_fl_sep, ACS_VLINE);
    mvaddnstr(18, x_dwell + 1, "E-Status (Live)", dwell_w - 1);
    mvaddch(18, x_mid_sep, ACS_VLINE);
    int total_waiting_now = 0;
    for (int f = 0; f < NUM_FLOORS; ++f) {
        total_waiting_now += sim->wait_count[f];
    }
    char q_buf[48];
    snprintf(q_buf, sizeof(q_buf), "Queue:%d  InCar:%u",
             total_waiting_now,
             (unsigned)(sim->elevators[0].count + sim->elevators[1].count + sim->elevators[2].count));
    mvaddnstr(18, x_wait + 1, q_buf, wait_w - 1);

    mvaddch(18, x_shaft_0, ACS_VLINE);
    for (int e = 0; e < NUM_ELEVATORS; ++e) {
        char scell[9];
        format_elev_status_cell(&sim->elevators[e], scell);
        attr_t st_attr = A_NORMAL;
        if (g_has_color) {
            if (sim->elevators[e].maint_state == MAINT_OFFLINE || sim->elevators[e].full_bypass_flash > 0) {
                st_attr = COLOR_PAIR(CP_OFFLINE) | A_BOLD;
            } else if (sim->elevators[e].maint_state == MAINT_DRAINING) {
                st_attr = COLOR_PAIR(CP_DRAIN) | A_BOLD;
            } else if (sim->elevators[e].state == ELEV_DOOR_OPEN) {
                st_attr = COLOR_PAIR(CP_OPEN) | A_BOLD;
            } else if (sim->elevators[e].state == ELEV_MOVING) {
                st_attr = COLOR_PAIR(CP_MOVING);
            }
        }
        attron(st_attr);
        mvaddnstr(18, x_e[e], scell, 8);
        attroff(st_attr);
        mvaddch(18, x_e[e] + 8, ACS_VLINE);
    }

    /* Row 19: Divider */
    draw_hline_ascii(19, 0, cols);

    /* Rows 20..22: Statistics HUD */
    uint64_t cur_wait_sum = sim_current_waiting_ticks(sim);
    mvprintw(20, 0, " TotalWait: %-7llu | Completed: %-7llu | CurQueueWait: %-6llu | Rides: %llu",
             (unsigned long long)sim->total_wait_ticks,
             (unsigned long long)sim->completed_wait_ticks,
             (unsigned long long)cur_wait_sum,
             (unsigned long long)sim->completed_rides);

    mvprintw(21, 0, " AvgWait/Ride: %6.2f | AvgWait/Exited: %6.2f | Exited: %-5llu | Killed: %llu",
             sim_avg_wait_per_ride(sim),
             sim_avg_wait_per_exited(sim),
             (unsigned long long)sim->exited_people,
             (unsigned long long)sim->killed_people);

    bool all_offline = (sim->elevators[0].maint_state == MAINT_OFFLINE &&
                        sim->elevators[1].maint_state == MAINT_OFFLINE &&
                        sim->elevators[2].maint_state == MAINT_OFFLINE);
    if (all_offline) {
        if (g_has_color) attron(COLOR_PAIR(CP_OFFLINE) | A_BOLD);
        mvprintw(22, 0, " [WARNING] ALL 3 ELEVATORS OFFLINE! Press F1-F3 or !/@/# to restore service.");
        if (g_has_color) attroff(COLOR_PAIR(CP_OFFLINE) | A_BOLD);
    } else {
        mvprintw(22, 0, " Usage -> E1: %-6llu | E2: %-6llu | E3: %-6llu | TotalSpawned: %llu",
                 (unsigned long long)sim->elevators[0].usage,
                 (unsigned long long)sim->elevators[1].usage,
                 (unsigned long long)sim->elevators[2].usage,
                 (unsigned long long)sim->total_spawned);
    }

    /* Row 23: Legend */
    mvprintw(23, 0, " Wait: <20 White  20-39 Yellow  >=40 Red | Car: [N] Open  +N+ Up  -N- Down  A=10");

    /* Row 24: Divider */
    draw_hline_ascii(24, 0, cols);

    /* Row 25: Live status feedback */
    mvaddnstr(25, 0, " Status: ", 9);
    mvaddnstr(25, 9, sim->status_msg, cols - 10);

    /* Rows 26..27: Hotkey bar */
    mvaddnstr(26, 0, " Keys: [1-9,A-C] Add Waiter  [-] Kill 1  [R] Recall 1F  [s] RushMode  [!/@/# or F1-F3] Maint", cols - 1);
    mvaddnstr(27, 0, " Ctrl: [Space] Pause  [n] Step  [[] Slower  []] Faster  [q] Quit", cols - 1);

    wnoutrefresh(stdscr);
    doupdate();
}
