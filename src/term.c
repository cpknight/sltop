#include "term.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "util.h"

static struct termios saved;
static bool have_saved = false;
static bool active = false;
static atomic_bool resized = false;
static atomic_bool quit_signal = false;
static unsigned char queued[64];
static int queued_n;
static int queued_i;
static bool atexit_armed = false;

static void on_winch(int sig) {
    (void)sig;
    atomic_store(&resized, true);
}

static void on_quit(int sig) {
    (void)sig;
    atomic_store(&quit_signal, true);
}

bool term_write(const void *data, size_t len) {
    const char *p = data;
    while (len) {
        ssize_t n = write(STDOUT_FILENO, p, len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        p += n;
        len -= (size_t)n;
    }
    return true;
}

static void term_puts(const char *s) {
    term_write(s, strlen(s));
}

static void term_atexit(void) {
    term_restore();
}

bool term_init(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &saved) != 0) {
        return false;
    }
    have_saved = true;

    struct termios raw = saved;
    raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
    raw.c_oflag &= (tcflag_t) ~(OPOST);
    raw.c_cflag |= CS8;
    raw.c_lflag &= (tcflag_t) ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        return false;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, NULL);
    sa.sa_handler = on_quit;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    /* alt screen, hide cursor, no autowrap, clear */
    term_puts("\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[2J");
    active = true;
    queued_n = queued_i = 0;
    if (!atexit_armed) {
        atexit(term_atexit);
        atexit_armed = true;
    }
    return true;
}

void term_restore(void) {
    if (!active) {
        return;
    }
    term_puts("\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l");
    active = false;
    if (have_saved) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
        have_saved = false;
    }
}

void term_size(int *cols, int *rows) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
        return;
    }
    const char *c = getenv("COLUMNS");
    const char *r = getenv("LINES");
    *cols = c ? atoi(c) : 120;
    *rows = r ? atoi(r) : 40;
    if (*cols <= 0) *cols = 120;
    if (*rows <= 0) *rows = 40;
}

bool term_take_resize(void) {
    return atomic_exchange(&resized, false);
}

bool term_take_quit_signal(void) {
    return atomic_load(&quit_signal);
}

static int dequeue_key(void) {
    if (queued_i >= queued_n) {
        queued_i = queued_n = 0;
        return -1;
    }
    int k = queued[queued_i++];
    if (queued_i >= queued_n) {
        queued_i = queued_n = 0;
    }
    return k;
}

int term_read_key(int timeout_ms) {
    int pending = dequeue_key();
    if (pending >= 0) {
        return pending;
    }
    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
    int ready = poll(&pfd, 1, timeout_ms);
    if (ready <= 0) {
        return -1;
    }
    unsigned char buf[32];
    ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    if (n <= 0) {
        return -1;
    }
    if (buf[0] == 0x1b) {
        /* Skip the rest of a CSI/SS3 sequence such as arrows or F-keys. */
        return n == 1 ? KEY_ESC : KEY_NONE;
    }
    queued_i = 0;
    queued_n = 0;
    for (ssize_t i = 0; i < n && queued_n < (int)sizeof queued; i++) {
        if (buf[i] == 0x1b) {
            break;
        }
        queued[queued_n++] = buf[i];
    }
    return dequeue_key();
}
