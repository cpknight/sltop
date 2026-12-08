#ifndef CP_UI_H
#define CP_UI_H

#include <stdbool.h>

#include "app.h"
#include "canvas.h"

typedef struct {
    int theme;
    bool help;
    char flash[160];
    double flash_until;
    double clear_ping_seen;
} UiState;

/* Draw one frame. Locks `a` for the duration of the draw. */
void ui_draw(Canvas *c, App *a, UiState *ui, double now);

/* Returns true when the user asked to quit. */
bool ui_key(App *a, UiState *ui, int key, double now);

void ui_flash(UiState *ui, double now, const char *msg);

#define UI_MIN_COLS 80
#define UI_MIN_ROWS 32

#endif
