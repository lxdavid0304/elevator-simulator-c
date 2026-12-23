#ifndef ELEVATOR_UI_H
#define ELEVATOR_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "sim.h"

#define UI_MIN_COLS 80
#define UI_MIN_ROWS 28

typedef enum {
    UI_EVT_NONE = 0,
    UI_EVT_QUIT,
    UI_EVT_PAUSE,
    UI_EVT_STEP,
    UI_EVT_SLOWER,
    UI_EVT_FASTER,
    UI_EVT_RESET_1F,
    UI_EVT_KILL_PERSON,
    UI_EVT_CYCLE_MODE,
    UI_EVT_TOGGLE_MAINT_1,
    UI_EVT_TOGGLE_MAINT_2,
    UI_EVT_TOGGLE_MAINT_3,
    UI_EVT_ADD_FLOOR,
    UI_EVT_RESIZE
} UiEventType;

typedef struct {
    UiEventType type;
    int         floor; /* 0..11 when type == UI_EVT_ADD_FLOOR */
} UiEvent;

bool    ui_init(void);
void    ui_shutdown(void);
UiEvent ui_poll_event(void);
void    ui_handle_resize(void);
void    ui_render(const Sim *sim, bool paused, int tick_ms, uint64_t seed);

#endif /* ELEVATOR_UI_H */
