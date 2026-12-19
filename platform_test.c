/* Exercise the production UI startup with a file framebuffer and idle keypad. */
#define _GNU_SOURCE
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <glob.h>
#include "hotkeys.h"
static int test_fb = -1, test_polls;
static int test_pause, pause_polls, real_input;
static int test_banner, banner_seen;
static const int banner_pitch = 656, banner_page = 240, banner_offset = 8;
static char pause_brightness[128];
static pid_t pause_child;
static volatile sig_atomic_t *test_quit;
static int test_open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    if (!strcmp(path, "/dev/fb0")) return dup(test_fb);
    if (!real_input && !strncmp(path, "/dev/input/event", 16)) return open("/dev/null", O_RDONLY | O_NONBLOCK);
    return open(path, flags, mode);
}
static int test_ioctl(int fd, unsigned long request, ...) {
    (void)fd;
    if (request == EVIOCGRAB && !real_input) return test_pause ? 0 : -1;
    va_list ap; va_start(ap, request); void *arg = va_arg(ap, void *); va_end(ap);
    if (real_input) return ioctl(fd, request, arg);
    if (test_pause && request == EVIOCGKEY((KEY_MAX + 8) / 8)) {
        unsigned char *keys = arg; memset(keys, 0, (KEY_MAX + 8) / 8);
        unsigned code = pause_polls <= 1 || pause_polls == 3 ? RM_SLEEP_KEY : 0;
        if (code) keys[code / 8] |= 1u << (code % 8);
        return 0;
    }
    if (request == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo *f = arg; memset(f, 0, sizeof(*f));
        f->type = FB_TYPE_PACKED_PIXELS; f->visual = FB_VISUAL_TRUECOLOR;
        f->line_length = test_banner ? banner_pitch : 640;
        f->smem_len = test_banner ? banner_pitch * banner_page * 2 : 320 * 240 * 2;
        return 0;
    }
    if (request == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo *v = arg; memset(v, 0, sizeof(*v));
        v->xres = v->xres_virtual = 320; v->yres = v->yres_virtual = 240;
        if (test_banner) {
            v->xoffset = banner_offset / 2;
            v->xres_virtual = banner_pitch / 2;
            v->yoffset = banner_page;
            v->yres_virtual = banner_page * 2;
        }
        v->bits_per_pixel = 16; v->red.offset = 11; v->red.length = 5;
        v->green.offset = 5; v->green.length = 6; v->blue.length = 5; return 0;
    }
    if (request == EVIOCGNAME(128)) {
        strcpy(arg, "rumo_keypad"); return 11;
    }
    if (request == EVIOCGBIT(EV_KEY, (KEY_MAX + 8) / 8)) {
        unsigned char *keys = arg; memset(keys, 0, (KEY_MAX + 8) / 8);
        unsigned codes[] = {KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_LEFTALT, KEY_LEFTCTRL, KEY_ENTER, KEY_ESC};
        for (unsigned i = 0; i < sizeof(codes)/sizeof(*codes); i++) keys[codes[i]/8] |= 1u << (codes[i]%8);
        return 0;
    }
    return -1;
}
static int test_poll(struct pollfd *fds, nfds_t n, int timeout) {
    (void)timeout; for (nfds_t i=0;i<n;i++) fds[i].revents = 0;
    if (test_pause) {
        pause_polls++;
        CHECK(pause_polls <= 4);
        FILE *f = fopen(pause_brightness, "r"); int value = -1;
        CHECK(f && fscanf(f, "%d", &value) == 1 && value == 0); fclose(f);
        struct timespec wait = {0, 20000000}; nanosleep(&wait, NULL);
        if (pause_polls == 1) {
            int status;
            CHECK(waitpid(pause_child, &status, WUNTRACED | WNOHANG) == pause_child && WIFSTOPPED(status));
        }
        return 0;
    }
    if (++test_polls >= 3) *test_quit = 1;
    struct timespec wait = {0, 450000000}; nanosleep(&wait, NULL); return 0;
}
static int test_glob(const char *pattern, int flags, int (*error)(const char *, int), glob_t *out) {
    return glob(test_pause ? pause_brightness : pattern, flags, error, out);
}
static int test_nanosleep(const struct timespec *request, struct timespec *remaining) {
    if (test_banner && request->tv_sec == 2) {
        unsigned char row[656];
        off_t last_banner_row = (banner_page + 41) * banner_pitch;
        CHECK(pread(test_fb, row, sizeof(row), last_banner_row) == sizeof(row));
        CHECK(row[0] == 0x5a && row[banner_offset] != 0x5a && row[655] == 0x5a);
        CHECK(pread(test_fb, row, sizeof(row), last_banner_row + banner_pitch) == sizeof(row));
        CHECK(row[banner_offset] == 0x5a);
        CHECK(pread(test_fb, row, sizeof(row), 41 * banner_pitch) == sizeof(row));
        CHECK(row[banner_offset] == 0x5a);
        banner_seen++;
        return 0;
    }
    return nanosleep(request, remaining);
}
#define open test_open
#define ioctl test_ioctl
#define poll test_poll
#define glob test_glob
#define nanosleep test_nanosleep
#define main platform_main
#include "platform.c"
#undef main
#undef nanosleep
#undef poll
#undef glob
#undef ioctl
#undef open
static void check_icons(const char *root, const char *roms, const char *state) {
    RmApp *a = calloc(1, sizeof(*a));
    uint32_t *pixels = malloc(RM_PIXELS * 4);
    CHECK(a && pixels && rm_init(a, root, roms, state));
    int puzzle_count = 0, ports = 0;
    for (unsigned i = 0; i < a->count; i++) {
        RmGame *g = &a->games[i];
        if (g->system != RM_PORTS) continue;
        ports++;
        if (!strstr(g->path, "/ports/puzzle-")) continue;
        char exe[RM_MAX_PATH], work[RM_MAX_PATH], icon[RM_MAX_PATH];
        CHECK(rm_profile(a, g, exe, sizeof(exe), work, sizeof(work)));
        CHECK(!access(exe, X_OK) && rm_port_icon_path(a, g, icon, sizeof(icon)));
        CHECK(!access(icon, R_OK));
        puzzle_count++;
    }
    CHECK(puzzle_count == 30 && ports == 57);
    puts("PASS: 57 native entries, 30 puzzle launchers and icons");
    unsigned theme = a->cfg.theme, mode = a->cfg.dark;
    a->cfg.dark = 0; a->cfg.language = 0;
    for (unsigned t = 0; t < RM_THEMES; t++) {
        a->cfg.theme = t;
        a->status_battery = 60;
        a->status_battery_estimated = RM_BATTERY_COARSE;
        a->status_charging = RM_POWER_NONE;
        rm_render(a, pixels);
        uint32_t header[29 * RM_W];
        memcpy(header, pixels, sizeof(header));
        for (int mark = RM_POWER_CHARGING; mark <= RM_POWER_RISING; mark++) {
            a->status_charging = mark;
            rm_render(a, pixels);
            unsigned changed = 0;
            for (int j = 0; j < 29 * RM_W; j++) if (header[j] != pixels[j]) {
                CHECK(j % RM_W >= 229 && j % RM_W < 237);
                changed++;
            }
            CHECK(changed > 12);
        }
        rm_render_gallery(a, pixels, 0);
        char sub[64], path[RM_MAX_PATH];
        snprintf(sub, sizeof(sub), "render-%u.bmp", t);
        CHECK(rm_join(path, sizeof(path), state, sub) && rm_bmp(path, pixels));
    }
    free(a->icons);
    a->icons = malloc(RM_ICON_COUNT * RM_ICON_W * RM_ICON_H * 3); CHECK(a->icons);
    for (unsigned n = 0; n < RM_ICON_COUNT; n++)
        for (unsigned y = 0; y < RM_ICON_H; y++)
            for (unsigned x = 0; x < RM_ICON_W; x++) {
                unsigned at = ((n * RM_ICON_H + y) * RM_ICON_W + x) * 3;
                unsigned value = (y % 32) << 11 | x % 32;
                a->icons[at] = value; a->icons[at + 1] = value >> 8; a->icons[at + 2] = 255;
            }
    for (unsigned t = 0; t < RM_THEMES; t++) {
        a->cfg.theme = t; a->icons_theme = t;
        rm_render_gallery(a, pixels, 0);
        for (unsigned y = 0; y < RM_ICON_H; y++)
            for (unsigned x = 0; x < RM_ICON_W; x++)
                CHECK(pixels[(20 + y) * RM_W + 17 + x] ==
                      ((y % 32 * 255 / 31) << 16 | x % 32 * 255 / 31));
    }
    a->cfg.theme = theme; a->cfg.dark = mode;
    rm_destroy(a); free(a); free(pixels);
    puts("PASS: top-to-bottom icon rows, no wrap in all four themes");
}
static void check_idle_light(const char *path) {
    IdleLight light = {0};
    CHECK(snprintf(light.path, sizeof(light.path), "%s", path) < (int)sizeof(light.path));
    idle_light_activity(&light, 10);
    idle_light_tick(&light, 10 + RM_DIM_DELAY_MS - 1);
    int value;
    CHECK(read_number(path, &value) && value == 9);
    idle_light_tick(&light, 10 + RM_DIM_DELAY_MS);
    CHECK(read_number(path, &value) && value == 5);
    idle_light_activity(&light, 40000);
    CHECK(read_number(path, &value) && value == 9);
    idle_light_tick(&light, 40000 + RM_DIM_DELAY_MS);
    CHECK(read_number(path, &value) && value == 5);
    CHECK(brightness(path, 7));
    idle_light_activity(&light, 80000);
    CHECK(read_number(path, &value) && value == 7);
    puts("PASS: idle backlight dims after 30 s, restores on input, and respects manual changes");
}
static void check_battery_restart(const char *state) {
    RmBatteryFilter previous = {0}, restored = {0};
    /* A higher-resolution voltage sensor can still use a checkpoint. */
    CHECK(rm_battery_resume(&previous, RM_BATTERY_ESTIMATE, 28, 4050, 958));
    CHECK(battery_store(state, &previous));
    RmBattery raw = {46, 1, -1, 3780};
    CHECK(battery_restore(state, &restored, raw, 6));
    CHECK(rm_battery_filter(&restored, raw, 6, 1).percent == 28);
    CHECK(rm_battery_filter(&restored, raw, 56, 1).percent == 28);
    CHECK(restored.filtered_mv == 3780);
    CHECK(rm_battery_filter(&restored, raw, 126, 1).percent == 29);
    CHECK(battery_store(state, &restored));
    memset(&restored, 0, sizeof(restored));
    CHECK(battery_restore(state, &restored, raw, 5) && restored.percent == 29);
    raw.estimated = 0;
    CHECK(!battery_restore(state, &restored, raw, 5));
    raw.estimated = 1;
    char path[RM_MAX_PATH]; CHECK(rm_join(path, sizeof(path), state, "battery-estimate.dat"));
    FILE *f = fopen(path, "r+b"); CHECK(f && !fseek(f, 4, SEEK_SET));
    CHECK(fputc(101, f) != EOF && !fclose(f));
    memset(&restored, 0, sizeof(restored));
    CHECK(!battery_restore(state, &restored, raw, 6) && !restored.count);
    f = fopen(path, "wb"); CHECK(f && fputs("RMB", f) >= 0 && !fclose(f));
    CHECK(!battery_restore(state, &restored, raw, 6));
    CHECK(!unlink(path));

    CHECK(!rm_battery_resume(&previous, RM_BATTERY_COARSE, 46, 3780, 958));
    previous = (RmBatteryFilter){0};
    for (unsigned t = 898; t <= 958; t += 10)
        rm_battery_filter(&previous, (RmBattery){5, RM_BATTERY_COARSE, -1, 3420}, t, 1);
    raw = (RmBattery){60, RM_BATTERY_COARSE, -1, 3870};
    CHECK(previous.percent == 5);
    CHECK(battery_store(state, &previous));
    CHECK(!battery_restore(state, &restored, raw, 8));
    RmBattery shown = rm_battery_filter(&restored, raw, 8, 0);
    CHECK(shown.percent == 60 && shown.millivolts == 3870);
    raw = (RmBattery){100, RM_BATTERY_COARSE, -1, 4050};
    memset(&restored, 0, sizeof(restored));
    CHECK(!battery_restore(state, &restored, raw, 8));
    CHECK(rm_battery_filter(&restored, raw, 8, 1).percent == 100);
    RmBatteryWarning warning = {0};
    RmBattery low = {46, RM_BATTERY_COARSE, -1, 3510};
    for (unsigned t = 10; t <= 40; t += 10)
        CHECK(rm_battery_warning(&warning, low, t) == (t == 40));
    low.millivolts = 3600;
    CHECK(rm_battery_warning(&warning, low, 50));
    low.millivolts = 3690;
    for (unsigned t = 60; t <= 110; t += 10)
        CHECK(rm_battery_warning(&warning, low, t) == (t != 110));
    CHECK(rm_join(path, sizeof(path), state, "battery-q20.dat") && !unlink(path));
    puts("PASS: independent battery checkpoints, Q20 full-charge restart, low-voltage debounce and recovery");
}
static void check_battery_banner(const char *root, const char *state) {
    int go[2], reply[2];
    CHECK(!pipe(go) && !pipe(reply));
    pid_t child = fork(); CHECK(child >= 0);
    if (!child) {
        setpgid(0, 0);
        close(go[1]); close(reply[0]);
        char byte;
        _exit(read(go[0], &byte, 1) != 1 || write(reply[1], &byte, 1) != 1);
    }
    CHECK(!setpgid(child, child));
    close(go[0]); close(reply[1]);
    size_t size = banner_pitch * banner_page * 2;
    CHECK(!ftruncate(test_fb, size));
    unsigned char *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, test_fb, 0);
    CHECK(map != MAP_FAILED);
    memset(map, 0x5a, size);
    test_banner = 1;
    CHECK(battery_banner(child, root, state, (RmBattery){10, RM_BATTERY_COARSE, -1, 3420}));
    test_banner = 0;
    CHECK(banner_seen == 1);
    for (size_t i = 0; i < size; i++) CHECK(map[i] == 0x5a);
    munmap(map, size);
    CHECK(write(go[1], "x", 1) == 1); close(go[1]);
    struct pollfd p = {reply[0], POLLIN, 0};
    char byte;
    CHECK(poll(&p, 1, 1500) == 1 && read(reply[0], &byte, 1) == 1 && byte == 'x');
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(reply[0]);
    puts("PASS: game low-battery banner preserves both framebuffer pages and resumes the child");
}
static void input_event_send(int fd, unsigned code, int down) {
    struct input_event events[2] = {{.type = EV_KEY, .code = code, .value = down}, {.type = EV_SYN, .code = SYN_REPORT}};
    CHECK(write(fd, events, sizeof(events)) == sizeof(events));
}
static void check_real_hotkeys(const char *state) {
    /* The x86 guest supplies a real evdev/uinput kernel. QEMU user-mode does
       not translate raw uinput write layouts for an ARM process. */
    if (sizeof(void *) != 8) return;
    int source = open("/dev/uinput", O_WRONLY | O_NONBLOCK); CHECK(source >= 0);
    CHECK(!ioctl(source, UI_SET_EVBIT, EV_KEY));
    const unsigned codes[] = {KEY_UP,KEY_DOWN,KEY_LEFT,KEY_RIGHT,56,KEY_LEFTCTRL,28,KEY_ESC,15,14,RM_SLEEP_KEY};
    for (unsigned i = 0; i < sizeof(codes)/sizeof(*codes); i++) CHECK(!ioctl(source, UI_SET_KEYBIT, codes[i]));
    struct uinput_setup setup = {.id = {.bustype = BUS_VIRTUAL, .vendor = 0x5255, .product = 0x4d4f}};
    strcpy(setup.name, "Rumo hotkey integration test");
    CHECK(!ioctl(source, UI_DEV_SETUP, &setup) && !ioctl(source, UI_DEV_CREATE));
    real_input = 1;
    int input = -1;
    for (unsigned attempt = 0; attempt < 30 && input < 0; attempt++) {
        input = input_open();
        if (input < 0) usleep(20000);
    }
    CHECK(input >= 0);
    char fdpath[64], device[128]; snprintf(fdpath, sizeof(fdpath), "/proc/self/fd/%d", input);
    ssize_t n = readlink(fdpath, device, sizeof(device)-1); CHECK(n > 0); device[n] = 0;
    char device_name[128] = {0}; CHECK(ioctl(input, EVIOCGNAME(sizeof(device_name)), device_name) >= 0);
    printf("TEST: Linux evdev path=%s name=%s\n", device, device_name); fflush(stdout);
    CHECK(!strcmp(device_name, "Rumo hotkey integration test"));
    int game = open(device, O_RDONLY | O_NONBLOCK); CHECK(game >= 0);
    for (unsigned grabbed = 0; grabbed < 2; grabbed++) {
        if (grabbed) CHECK(!ioctl(game, EVIOCGRAB, 1));
        unsigned char keys[(KEY_MAX+8)/8] = {0};
        RmSleepHold shortcut = {.armed = 1};
        input_event_send(source, 15, 1); input_event_send(source, 28, 1);
        CHECK(!hotkey_update(input, keys, &shortcut, state));
        delay(RM_SLEEP_HOLD_MS + 30);
        CHECK(!hotkey_update(input, keys, &shortcut, state) && !shortcut.pending);
        input_event_send(source, 28, 0); input_event_send(source, 15, 0);
        input_event_send(source, RM_SLEEP_KEY, 1);
        uint64_t started = now_ms(); int triggered = 0;
        while (!triggered && now_ms() - started < 2500) {
            struct pollfd p = {input, POLLIN, 0}; poll(&p, 1, shortcut.pending ? 25 : 100);
            triggered = hotkey_update(input, keys, &shortcut, state);
        }
        printf("TEST: grabbed=%u trigger=%d elapsed_ms=%llu mask=%02x pending=%d armed=%d\n",
               grabbed, triggered, (unsigned long long)(now_ms()-started), rm_sleep_mask(keys), shortcut.pending, shortcut.armed);
        fflush(stdout);
        CHECK(triggered && now_ms() - started >= RM_SLEEP_HOLD_MS && now_ms() - started < 750);
        CHECK(!hotkey_update(input, keys, &shortcut, state));
        input_event_send(source, RM_SLEEP_KEY, 0);
        usleep(40000); CHECK(!hotkey_update(input, keys, &shortcut, state) && shortcut.armed);
        if (grabbed) CHECK(!ioctl(game, EVIOCGRAB, 0));
    }
    close(game); close(input); real_input = 0;
    CHECK(!ioctl(source, UI_DEV_DESTROY)); close(source);
    puts("PASS: real Linux evdev detects left function with and without a grab; START+L stays in the game");
}
static void fixture(const char *file, const char *value) {
    FILE *f = fopen(file, "w");
    CHECK(f && fputs(value, f) >= 0 && !fclose(f));
}
static void check_power_icons(const char *state) {
    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    CHECK(cwd >= 0 && !chdir(state));
    CHECK(!mkdir("ps", 0755) && !mkdir("ps/bat", 0755) && !mkdir("ps/ac", 0755));
    CHECK(!mkdir("udc", 0755) && !mkdir("udc/usb", 0755));
    fixture("ps/bat/type", "Battery\n");
    fixture("ps/bat/status", "Unknown\n");
    fixture("ps/ac/type", "Mains\n");
    fixture("udc/usb/current_speed", "unknown\n");
    CHECK(rm_power_icon("ps","udc",0) == RM_POWER_NONE);
    CHECK(rm_power_icon("ps","udc",1) == RM_POWER_RISING);
    fixture("udc/usb/current_speed", "high-speed\n");
    CHECK(rm_power_icon("ps","udc",0) == RM_POWER_CONNECTED);
    fixture("udc/usb/current_speed", "unknown\n");
    fixture("ps/ac/online", "1\n");
    CHECK(rm_power_icon("ps","udc",0) == RM_POWER_CONNECTED);
    fixture("ps/bat/status", "Charging\n");
    CHECK(rm_power_icon("ps","udc",0) == RM_POWER_CHARGING);
    fixture("ps/bat/status", "Full\n");
    CHECK(rm_power_icon("ps","udc",0) == RM_POWER_CONNECTED);
    fixture("ps/ac/online", "0\n");
    fixture("ps/bat/status", "Discharging\n");
    CHECK(rm_power_icon("ps","udc",1) == RM_POWER_NONE);
    CHECK(!fchdir(cwd));
    close(cwd);
    puts("PASS: charging, USB, mains, full, unknown, rising and disconnect");
}
int main(int argc, char **argv) {
    CHECK(argc == 4);
    CHECK(sizeof(struct input_event) == (sizeof(void *) == 4 ? 16 : 24));
    CHECK(KEY_TAB == 15 && KEY_BACKSPACE == 14 && KEY_ENTER == 28 && KEY_LEFTALT == 56 &&
          RM_SLEEP_KEY == 100);
    unsigned char keys[(KEY_MAX + 8) / 8] = {0};
    unsigned combo[] = {KEY_ENTER, KEY_TAB, KEY_BACKSPACE, KEY_PAGEUP, KEY_RIGHTCTRL};
    for (unsigned i = 0; i < 3; i++) {
        keys[combo[i]/8] |= 1u << (combo[i]%8);
        CHECK(!rm_sleep_keys(keys));
    }
    RmSleepHold hold = {.armed = 1};
    CHECK(!rm_sleep_tick(&hold, keys, 0));
    keys[RM_SLEEP_KEY / 8] |= 1u << (RM_SLEEP_KEY % 8);
    CHECK(!rm_sleep_tick(&hold, keys, 50));
    CHECK(!rm_sleep_tick(&hold, keys, 50 + RM_SLEEP_HOLD_MS - 1));
    keys[RM_SLEEP_KEY / 8] &= ~(1u << (RM_SLEEP_KEY % 8));
    CHECK(!rm_sleep_tick(&hold, keys, 50 + RM_SLEEP_HOLD_MS) && hold.armed);
    keys[RM_SLEEP_KEY / 8] |= 1u << (RM_SLEEP_KEY % 8);
    CHECK(!rm_sleep_tick(&hold, keys, 300));
    CHECK(rm_sleep_tick(&hold, keys, 300 + RM_SLEEP_HOLD_MS));
    CHECK(!rm_sleep_tick(&hold, keys, 2000));
    keys[RM_SLEEP_KEY / 8] &= ~(1u << (RM_SLEEP_KEY % 8));
    CHECK(!rm_sleep_tick(&hold, keys, 2100) && hold.armed);
    keys[RM_SLEEP_KEY / 8] |= 1u << (RM_SLEEP_KEY % 8);
    CHECK(!rm_sleep_tick(&hold, keys, 2200));
    CHECK(rm_sleep_tick(&hold, keys, 2200 + RM_SLEEP_HOLD_MS));
    CHECK(wake_key(RM_SLEEP_KEY) && wake_key(KEY_LEFTALT) && wake_key(KEY_ENTER) && !wake_key(KEY_TAB));
    puts("PASS: Q20 left function code 100, short hold rejection and release rearming");
    snprintf(pause_brightness, sizeof(pause_brightness), "/tmp/rumo-brightness-%ld", (long)getpid());
    FILE *brightness_file = fopen(pause_brightness, "w"); CHECK(brightness_file);
    CHECK(fputs("9\n", brightness_file) >= 0 && !fclose(brightness_file));
    pause_child = fork(); CHECK(pause_child >= 0);
    if (!pause_child) { setpgid(0, 0); for (;;) pause(); }
    CHECK(!setpgid(pause_child, pause_child));
    int input = open("/dev/null", O_RDONLY | O_NONBLOCK); CHECK(input >= 0);
    test_pause = 1;
    CHECK(pause_session(input, pause_child) && pause_polls == 4);
    test_pause = 0; close(input);
    brightness_file = fopen(pause_brightness, "r"); int restored = 0;
    CHECK(brightness_file && fscanf(brightness_file, "%d", &restored) == 1 && restored == 9);
    fclose(brightness_file);
    check_idle_light(pause_brightness);
    unlink(pause_brightness);
    CHECK(!kill(pause_child, SIGTERM)); CHECK(waitpid(pause_child, NULL, 0) == pause_child);
    puts("PASS: pause stops the app and blanks while left function is held; release then press wakes and restores brightness");
    check_power_icons(argv[3]);
    check_battery_restart(argv[3]);
    check_real_hotkeys(argv[3]);
    check_icons(argv[1], argv[2], argv[3]);
    uint32_t *boot = malloc(RM_PIXELS * 4); CHECK(boot);
    CHECK(rm_boot_frame("/boot/rumo-startup.bmp", boot)); free(boot);
    char frame[] = "/tmp/rumo-frame-XXXXXX";
    test_fb = mkstemp(frame); CHECK(test_fb >= 0); unlink(frame);
    check_battery_banner(argv[1], argv[3]);
    CHECK(!ftruncate(test_fb, RM_PIXELS * 2));
    test_quit = &quit;
    int requests[2]; CHECK(!pipe(requests));
    int result = run_ui(argv[1], argv[2], argv[3], requests[1], NULL, 1);
    CHECK(result == 1 && test_polls == 3);
    unsigned char pixels[512]; unsigned colored = 0; lseek(test_fb, 0, SEEK_SET);
    while (read(test_fb, pixels, sizeof(pixels)) > 0)
        for (unsigned i=0;i<sizeof(pixels);i++) colored += pixels[i] != 0;
    CHECK(colored > 1000);
    char path[RM_MAX_PATH]; CHECK(rm_join(path, sizeof(path), argv[3], "boot.bmp"));
    CHECK(!access(path, R_OK));
    puts("PASS: production UI initialized, rendered RGB565 menu, idled and saved boot frame");
    close(test_fb); close(requests[0]); close(requests[1]); return 0;
}
