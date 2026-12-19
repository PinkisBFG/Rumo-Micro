/* Native Q20 frontend for Simon Tatham's Portable Puzzle Collection. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "micro.h"
#include "device.h"
#include "puzzles.h"

static const char *ids[] = {
#define GAME(id) #id,
#include "generated-games.h"
#undef GAME
};
static const char *hints[][2] = {
#include "hints.h"
};
struct frontend {
    int timer;
};
struct blitter {
    int w, h;
    uint32_t data[];
};
static RmApp ui;
static struct frontend fe;
static uint32_t board[RM_PIXELS], frame[RM_PIXELS], colors[256];
static int left, top, right, bottom, ox, oy, dirty;
static char status[256];

void fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(1);
}
void frontend_default_colour(frontend *f, float *rgb) {
    rgb[0] = .89f;
    rgb[1] = .92f;
    rgb[2] = .94f;
}
void activate_timer(frontend *f) {
    f->timer = 1;
}
void deactivate_timer(frontend *f) {
    f->timer = 0;
}
void get_random_seed(void **seed, int *size) {
    struct timespec *v = calloc(2, sizeof(*v));
    if (!v)
        fatal("Cannot allocate seed");
    clock_gettime(CLOCK_REALTIME, v);
    clock_gettime(CLOCK_MONOTONIC, v + 1);
    *size = sizeof(*v) * 2;
    *seed = v;
}
static uint32_t rgb(int c) {
    return colors[(unsigned)c & 255];
}
static void noclip(drawing *d) {
    left = top = 0;
    right = RM_W;
    bottom = RM_H;
}
static void setclip(drawing *d, int x, int y, int w, int h) {
    left = max(0, ox + x);
    top = max(0, oy + y);
    right = min(RM_W, ox + x + w);
    bottom = min(RM_H, oy + y + h);
}
static void dot(int x, int y, uint32_t color) {
    x += ox;
    y += oy;
    if (x >= left && x < right && y >= top && y < bottom)
        board[y * RM_W + x] = color;
}
static void box(drawing *d, int x, int y, int w, int h, int c) {
    uint32_t color = rgb(c);
    for (int j = max(top, oy + y); j < min(bottom, oy + y + h); j++)
        for (int i = max(left, ox + x); i < min(right, ox + x + w); i++)
            board[j * RM_W + i] = color;
}
static void stroke(drawing *d, int x, int y, int x2, int y2, int c) {
    int dx = abs(x2 - x), dy = -abs(y2 - y), err = dx + dy;
    for (;;) {
        dot(x, y, rgb(c));
        if (x == x2 && y == y2)
            break;
        int e = 2 * err;
        if (e >= dy) {
            err += dy;
            x += x < x2 ? 1 : -1;
        }
        if (e <= dx) {
            err += dx;
            y += y < y2 ? 1 : -1;
        }
    }
}
static void polygon(drawing *d, const int *v, int n, int fill, int edge) {
    if (n < 2)
        return;
    if (fill >= 0) {
        int *xs = snewn(n, int);
        int lo = v[1], hi = v[1];
        for (int i = 1; i < n; i++) {
            lo = min(lo, v[i * 2 + 1]);
            hi = max(hi, v[i * 2 + 1]);
        }
        for (int y = max(lo, top - oy); y < min(hi, bottom - oy); y++) {
            int m = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                int a = v[2 * i + 1], b = v[2 * j + 1];
                if ((a > y) == (b > y))
                    continue;
                int x = v[2 * i] + (y - a) * (v[2 * j] - v[2 * i]) / (b - a);
                int k = m++;
                while (k && xs[k - 1] > x) {
                    xs[k] = xs[k - 1];
                    k--;
                }
                xs[k] = x;
            }
            for (int i = 1; i < m; i += 2)
                box(d, xs[i - 1], y, xs[i] - xs[i - 1] + 1, 1, fill);
        }
        sfree(xs);
    }
    if (edge >= 0)
        for (int i = 0, j = n - 1; i < n; j = i++)
            stroke(d, v[i * 2], v[i * 2 + 1], v[j * 2], v[j * 2 + 1], edge);
}
static void disk(drawing *d, int cx, int cy, int r, int fill, int edge) {
    for (int j = -r; j <= r; j++) {
        int dx = (int)(sqrt(r * r - j * j) + .5);
        if (fill >= 0)
            box(d, cx - dx, cy + j, dx * 2 + 1, 1, fill);
        if (edge >= 0) {
            dot(cx - dx, cy + j, rgb(edge));
            dot(cx + dx, cy + j, rgb(edge));
            dot(cx + j, cy - dx, rgb(edge));
            dot(cx + j, cy + dx, rgb(edge));
        }
    }
}
static void label(drawing *d, int x, int y, int ft, int sz, int align, int c, const char *s) {
    int size = sz < 12 ? 0 : sz < 16 ? 1 : 2;
    int yy = oy + y - ((align & ALIGN_VCENTRE) ? 9 : 13);
    if (yy + 20 <= top || yy >= bottom)
        return;
    rm_label(&ui, board, ox + x, yy, align & 3, size, rgb(c), s);
}
static void begin(drawing *d) {
    noclip(d);
}
static void end(drawing *d) {
    dirty = 1;
}
static void message(drawing *d, const char *s) {
    if (strcmp(status, s)) {
        snprintf(status, sizeof(status), "%s", s);
        dirty = 1;
    }
}
static blitter *new_blit(drawing *d, int w, int h) {
    if (w < 1 || h < 1 || w > 1024 || h > 1024)
        fatal("Invalid blitter");
    blitter *b = smalloc(sizeof(*b) + w * h * 4);
    b->w = w;
    b->h = h;
    return b;
}
static void free_blit(drawing *d, blitter *b) {
    sfree(b);
}
static void save_blit(drawing *d, blitter *b, int x, int y) {
    for (int j = 0; j < b->h; j++)
        for (int i = 0; i < b->w; i++) {
            unsigned xx = x + ox + i, yy = y + oy + j;
            b->data[j * b->w + i] = (xx < RM_W && yy < RM_H) ? board[yy * RM_W + xx] : 0;
        }
}
static void load_blit(drawing *d, blitter *b, int x, int y) {
    for (int j = 0; j < b->h; j++)
        for (int i = 0; i < b->w; i++)
            dot(x + i, y + j, b->data[j * b->w + i]);
}
static const drawing_api api = {.version = 1,
                                .draw_text = label,
                                .draw_rect = box,
                                .draw_line = stroke,
                                .draw_polygon = polygon,
                                .draw_circle = disk,
                                .clip = setclip,
                                .unclip = noclip,
                                .start_draw = begin,
                                .end_draw = end,
                                .status_bar = message,
                                .blitter_new = new_blit,
                                .blitter_free = free_blit,
                                .blitter_save = save_blit,
                                .blitter_load = load_blit};

static void write_part(void *f, const void *buf, int n) {
    fwrite(buf, 1, n, f);
}
static bool read_part(void *f, void *buf, int n) {
    return fread(buf, 1, n, f) == (size_t)n;
}
static int store_game(midend *me) {
    FILE *f = fopen("session.tmp", "wb");
    if (!f)
        return 0;
    midend_serialise(me, write_part, f);
    int ok = !ferror(f) && !fflush(f) && !fsync(fileno(f));
    if (fclose(f))
        ok = 0;
    return ok && rename("session.tmp", "session.sav") == 0;
}
static int load_game(midend *me) {
    FILE *f = fopen("session.sav", "rb");
    if (!f)
        return 0;
    struct stat s;
    int ok = !fstat(fileno(f), &s) && s.st_size > 0 && s.st_size <= 1024 * 1024 &&
             !midend_deserialise(me, read_part, f);
    fclose(f);
    return ok;
}
static void fit(midend *me) {
    int n, w = 318, h = 200;
    float *pal = midend_colours(me, &n);
    if (n < 1 || n > 256)
        fatal("Invalid palette");
    for (int i = 0; i < n; i++) {
        uint32_t c = 0;
        for (int j = 0; j < 3; j++) {
            int v = (int)(pal[3 * i + j] * 255 + .5);
            c = (c << 8) | min(255, max(v, 0));
        }
        colors[i] = c;
    }
    sfree(pal);
    midend_size(me, &w, &h, true, 1);
    if (w < 1 || h < 1 || w > 320 || h > 202)
        fatal("Invalid board size %dx%d", w, h);
    ox = (RM_W - w) / 2;
    oy = (RM_H - h) / 2;
    for (int i = 0; i < RM_PIXELS; i++)
        board[i] = colors[0];
    status[0] = 0;
    midend_force_redraw(me);
    dirty = 1;
}
static const char *tr(const char *ru, const char *en) {
    return rm_text(&ui, ru, en);
}
static void bar(int y, int h, uint32_t c) {
    for (int i = y * RM_W; i < (y + h) * RM_W; i++)
        frame[i] = c;
}
static void center(int y, const char *s, uint32_t c) {
    rm_label(&ui, frame, 160, y, 1, 1, c, s);
}
static void compose(int idx, midend *me, int menu, int save_failed) {
    memcpy(frame, board, sizeof(frame));
    bar(0, 19, 0x102436);
    bar(221, 19, 0x102436);
    rm_label(&ui, frame, 6, 0, 0, 1, 0x78edcd, gamelist[idx]->name);
    rm_label(&ui, frame, 314, 0, 2, 0, 0xffffff, tr("START  Меню", "START  Menu"));
    int solved = midend_status(me);
    rm_label(&ui, frame, 6, 221, 0, 0, 0xffffff,
             solved > 0 ? tr("Готово!  START  Новая игра", "Solved!  START  New game")
             : solved < 0 ? tr("Попробуй ещё раз   X  Отмена", "Try again   X  Undo")
             : *status ? status
                       : tr("A / B  Действие     X / Y  Отмена и повтор",
                            "A / B  Action     X / Y  Undo and redo"));
    if (menu) {
        bar(28, 182, 0x152f45);
        bar(28, 2, 0x78edcd);
        center(39, hints[idx][!!ui.cfg.language], 0x92f6db);
        center(65,
               tr("A / B   Действия     X / Y   Отмена и повтор",
                  "A / B   Actions     X / Y   Undo and redo"),
               0xffffff);
        center(85, tr("L / R   Сочетания со стрелками", "L / R   Hold with directions"), 0xffffff);
        center(109, tr("A   Продолжить       X   Начать сначала", "A   Resume       X   Restart"),
               0xffffff);
        center(130, tr("START   Новая партия", "START   New puzzle"), 0xffffff);
        center(151, tr("B   Сохранить и выйти", "B   Save and exit"), 0xffffff);
        if (save_failed)
            center(179,
                   tr("Ошибка записи. Y   Выйти без сохранения",
                      "Save failed. Y   Exit without saving"),
                   0xffbf93);
    }
    dirty = 0;
}
static int input_key(int key, int mod) {
    switch (key) {
    case KEY_UP:
        return CURSOR_UP | mod;
    case KEY_DOWN:
        return CURSOR_DOWN | mod;
    case KEY_LEFT:
        return CURSOR_LEFT | mod;
    case KEY_RIGHT:
        return CURSOR_RIGHT | mod;
    case KEY_LEFTALT:
        return CURSOR_SELECT;
    case KEY_LEFTCTRL:
        return CURSOR_SELECT2;
    case KEY_LEFTSHIFT:
        return UI_UNDO;
    case KEY_SPACE:
        return UI_REDO;
    default:
        return 0;
    }
}
static int play(int idx, int fd, Display *display) {
    midend *me = midend_new(&fe, gamelist[idx], &api, NULL);
    if (!load_game(me))
        midend_new_game(me);
    fit(me);
    int menu = 0, mod = 0, failed = 0;
    struct pollfd poller = {fd, POLLIN, 0};
    struct timespec last;
    clock_gettime(CLOCK_MONOTONIC, &last);
    for (;;) {
        if (dirty) {
            compose(idx, me, menu, failed);
            present(display, frame);
        }
        int r = poll(&poller, 1, fe.timer && !menu ? 40 : -1);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0 || (poller.revents & (POLLERR | POLLNVAL | POLLHUP))) {
            store_game(me);
            break;
        }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        float dt = (now.tv_sec - last.tv_sec) + (now.tv_nsec - last.tv_nsec) * 1e-9f;
        last = now;
        if (!menu && fe.timer)
            midend_timer(me, dt > .15f ? .04f : dt);
        struct input_event ev;
        if (!r || read(fd, &ev, sizeof(ev)) != sizeof(ev) || ev.type != EV_KEY)
            continue;
        int k = ev.code;
        if (k == KEY_TAB || k == KEY_BACKSPACE) {
            int bit = k == KEY_TAB ? MOD_SHFT : MOD_CTRL;
            if (ev.value)
                mod |= bit;
            else
                mod &= ~bit;
            continue;
        }
        if (!ev.value || (ev.value == 2 && (menu || !(k == KEY_UP || k == KEY_DOWN ||
                                                      k == KEY_LEFT || k == KEY_RIGHT))))
            continue;
        if (k == KEY_ESC || (menu && k == KEY_LEFTCTRL)) {
            if (store_game(me))
                break;
            failed = menu = dirty = 1;
        } else if (menu) {
            if (failed && k == KEY_SPACE)
                break;
            if (k == KEY_ENTER) {
                midend_new_game(me);
                fit(me);
            } else if (k == KEY_LEFTSHIFT)
                midend_restart_game(me);
            else if (k != KEY_LEFTALT && k != KEY_RIGHTCTRL)
                continue;
            menu = 0;
            dirty = 1;
        } else if (k == KEY_ENTER || k == KEY_RIGHTCTRL) {
            menu = dirty = 1;
        } else {
            int key = input_key(k, mod);
            if (key)
                midend_process_key(me, 0, 0, key);
        }
    }
    midend_free(me);
    return 0;
}
static int smoke(void) {
    for (int i = 0; i < gamecount; i++) {
        printf("TEST %s\n", ids[i]);
        fflush(stdout);
        midend *me = midend_new(&fe, gamelist[i], &api, NULL);
        midend_new_game(me);
        fit(me);
        int moves[] = {KEY_RIGHT,     KEY_DOWN,  KEY_LEFTALT, KEY_LEFTCTRL,
                       KEY_LEFTSHIFT, KEY_SPACE, KEY_UP};
        for (unsigned j = 0; j < lenof(moves); j++) {
            midend_process_key(me, 0, 0, input_key(moves[j], 0));
            midend_timer(me, .4f);
        }
        compose(i, me, 0, 0);
        unsigned seen = 0;
        for (int k = RM_W * 20; k < RM_W * 220; k++)
            seen += frame[k] != colors[0];
        if (seen < 20 || !store_game(me))
            fatal("Empty board or save error");
        char *id = midend_get_game_id(me);
        midend_free(me);
        me = midend_new(&fe, gamelist[i], &api, NULL);
        if (!load_game(me))
            fatal("Load failed");
        char *restored = midend_get_game_id(me);
        if (strcmp(id, restored))
            fatal("Wrong game restored");
        sfree(restored);
        sfree(id);
        fit(me);
        compose(i, me, 1, 0);
        midend_free(me);
    }
    puts("PASS: puzzles render, key input, save and reload");
    return 0;
}
int main(int argc, char **argv) {
    if (argc != 2 || gamecount != (int)lenof(ids) || gamecount != (int)lenof(hints))
        return 2;
    setenv("PUZZLES_SHOW_CURSOR", "1", 1);
    int testing = !strcmp(argv[1], "--test");
    strcpy(ui.root, testing ? "/m/RumoMicro" : "../..");
    if (!rm_join(ui.state, sizeof(ui.state), ui.root, "state") || !rm_load_fonts(&ui))
        return 2;
    rm_load_config(&ui);
    if (testing) {
        if (!mkdtemp(strcpy(ui.state, "/tmp/puzzles-XXXXXX")) || chdir(ui.state))
            return 2;
        return smoke();
    }
    int idx = 0;
    while (idx < gamecount && strcmp(argv[1], ids[idx]))
        idx++;
    if (idx == gamecount)
        return 2;
    Display d;
    int fd = input_open();
    if (fd < 0 || !display_open(&d))
        return 1;
    bar(0, RM_H, 0x102436);
    center(100, gamelist[idx]->name, 0x78edcd);
    center(126, tr("Подготовка поля...", "Preparing board..."), 0xffffff);
    present(&d, frame);
    int result = play(idx, fd, &d);
    display_close(&d);
    close(fd);
    rm_destroy(&ui);
    return result;
}
