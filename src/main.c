/* Note: <windows.h> is strictly isolated here and NEVER mixed with <curses.h> */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <unistd.h>
#endif

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sim.h"
#include "ui.h"

static volatile sig_atomic_t g_stop_requested = 0;

#ifdef _WIN32
static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_stop_requested = 1;
            return TRUE;
        default:
            return FALSE;
    }
}

static uint64_t now_ms(void) {
    return (uint64_t)GetTickCount64();
}

static void sleep_ms(int ms) {
    if (ms > 0) {
        Sleep((DWORD)ms);
    }
}
#else
static void posix_sig_handler(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void sleep_ms(int ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}
#endif

static bool parse_u64_strict(const char *str, uint64_t *out) {
    if (str == NULL || str[0] == '\0' || str[0] == '-' || str[0] == '+') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0') {
        return false;
    }
    *out = (uint64_t)val;
    return true;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "Options:\n"
            "  --seed <N>       Set PRNG seed (unsigned 64-bit integer; default: current time)\n"
            "  --max-total <N>  Optional cap on 1F auto-spawned total people (N >= 1)\n"
            "  --speed <ms>     Initial tick interval in ms (40..1000, default: 200)\n"
            "  -h, --help       Show this help message\n",
            prog);
}

int main(int argc, char **argv) {
    uint64_t seed = (uint64_t)time(NULL);
    uint64_t max_total_spawn = 0;
    int tick_ms = 200;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--seed") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &seed)) {
                fprintf(stderr, "Error: invalid value for --seed.\n");
                print_usage(argv[0]);
                return 1;
            }
        } else if (strcmp(argv[i], "--max-total") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &max_total_spawn) || max_total_spawn == 0) {
                fprintf(stderr, "Error: --max-total requires an integer >= 1.\n");
                print_usage(argv[0]);
                return 1;
            }
        } else if (strcmp(argv[i], "--speed") == 0) {
            uint64_t sp = 0;
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &sp) || sp < 40 || sp > 1000) {
                fprintf(stderr, "Error: --speed requires an integer between 40 and 1000.\n");
                print_usage(argv[0]);
                return 1;
            }
            tick_ms = (int)sp;
        } else {
            fprintf(stderr, "Error: unknown argument '%s'.\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

#ifdef _WIN32
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#else
    signal(SIGINT, posix_sig_handler);
    signal(SIGTERM, posix_sig_handler);
#endif

    Sim sim;
    sim_init(&sim, seed, max_total_spawn);

    if (!ui_init()) {
        fprintf(stderr, "Error: failed to initialize terminal UI.\n");
        return 1;
    }

    bool running = true;
    bool paused = false;
    bool need_redraw = true;
    uint64_t last_step_ms = now_ms();

    while (running && !g_stop_requested) {
        /* Drain all queued key events in this 20ms slice */
        UiEvent ev;
        while ((ev = ui_poll_event()).type != UI_EVT_NONE) {
            switch (ev.type) {
                case UI_EVT_QUIT:
                    running = false;
                    break;
                case UI_EVT_RESIZE:
                    ui_handle_resize();
                    need_redraw = true;
                    break;
                case UI_EVT_PAUSE:
                    paused = !paused;
                    last_step_ms = now_ms();
                    need_redraw = true;
                    break;
                case UI_EVT_STEP:
                    if (paused) {
                        sim_step(&sim);
                        need_redraw = true;
                    }
                    break;
                case UI_EVT_SLOWER:
                    if (tick_ms < 1000) {
                        tick_ms += 40;
                        if (tick_ms > 1000) tick_ms = 1000;
                    }
                    need_redraw = true;
                    break;
                case UI_EVT_FASTER:
                    if (tick_ms > 40) {
                        tick_ms -= 40;
                        if (tick_ms < 40) tick_ms = 40;
                    }
                    need_redraw = true;
                    break;
                case UI_EVT_RESET_1F:
                    sim_reset_elevators_to_1f(&sim);
                    need_redraw = true;
                    break;
                case UI_EVT_KILL_PERSON:
                    sim_kill_random_person(&sim);
                    need_redraw = true;
                    break;
                case UI_EVT_CYCLE_MODE:
                    sim_cycle_traffic_mode(&sim);
                    need_redraw = true;
                    break;
                case UI_EVT_TOGGLE_MAINT_1:
                    sim_toggle_maintenance(&sim, 0);
                    need_redraw = true;
                    break;
                case UI_EVT_TOGGLE_MAINT_2:
                    sim_toggle_maintenance(&sim, 1);
                    need_redraw = true;
                    break;
                case UI_EVT_TOGGLE_MAINT_3:
                    sim_toggle_maintenance(&sim, 2);
                    need_redraw = true;
                    break;
                case UI_EVT_ADD_FLOOR:
                    sim_add_waiting_person(&sim, ev.floor);
                    need_redraw = true;
                    break;
                default:
                    break;
            }
            if (!running || g_stop_requested) {
                break;
            }
        }

        if (!running || g_stop_requested) {
            break;
        }

        uint64_t now = now_ms();
        if (!paused && (now - last_step_ms) >= (uint64_t)tick_ms) {
            sim_step(&sim);
            last_step_ms = now;
            need_redraw = true;
        }

        if (need_redraw) {
            ui_render(&sim, paused, tick_ms, seed);
            need_redraw = false;
        }

        sleep_ms(20);
    }

    ui_shutdown();
    return 0;
}
