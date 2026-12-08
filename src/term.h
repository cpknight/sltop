#ifndef CP_TERM_H
#define CP_TERM_H

#include <stdbool.h>
#include <stddef.h>

/* Raw-mode terminal with an alternate screen, a size query, and key input.
 * Escape sequences (arrows, function keys) are consumed and reported as 0. */

#define KEY_NONE 0
#define KEY_ESC 27
#define KEY_CTRL_C 3

bool term_init(void);
void term_restore(void);
void term_size(int *cols, int *rows);
bool term_take_resize(void);
bool term_take_quit_signal(void);
int term_read_key(int timeout_ms);
bool term_write(const void *data, size_t len);

#endif
