#ifndef CP_UI_H
#define CP_UI_H

#include <stdbool.h>

#include "app.h"
#include "canvas.h"

typedef struct {
    int theme;
    GraphStyle graph;
    bool help;
    char flash[160];
    double flash_until;
} UiState;

/* Draw one frame. Takes a snapshot of `a` for the duration of the draw. */
void ui_draw(Canvas *c, App *a, UiState *ui, double now);

/* Returns true when the user asked to quit. */
bool ui_key(App *a, UiState *ui, int key, double now);

void ui_flash(UiState *ui, double now, const char *msg);

#define UI_MIN_COLS 80
#define UI_MIN_ROWS 24

#endif
