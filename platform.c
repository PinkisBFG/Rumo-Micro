#define _GNU_SOURCE
#include "micro.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <time.h>
#include <glob.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include "session.h"
#include "hotkeys.h"

#include "device.h"
typedef struct {
    int action;
    char exe[RM_MAX_PATH], rom[RM_MAX_PATH], work[RM_MAX_PATH];
} Request;
static volatile sig_atomic_t quit;
static void interrupted(int sig) {
    (void)sig;
    quit = 1;
}
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void delay(unsigned ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    while (nanosleep(&t, &t) && errno == EINTR && !quit) {
    }
}
static int battery_banner(pid_t child, const char *root, const char *state, RmBattery battery) {
    RmApp *a = calloc(1, sizeof(*a));
    size_t size = RM_W * RM_BATTERY_BANNER_ROWS * sizeof(uint32_t);
    uint32_t *pixels = malloc(size);
    unsigned char *backup = malloc(size);
    int shown = 0;
    if (!a || !pixels || !backup ||
        strlen(root) >= sizeof(a->root) || strlen(state) >= sizeof(a->state)) goto done;
    strcpy(a->root, root);
    strcpy(a->state, state);
    rm_load_config(a);
    if (!rm_load_fonts(a)) goto done;
    rm_render_battery_banner(a, pixels, battery);
    if (kill(-child, SIGSTOP)) goto done;
    for (unsigned i = 0; i < 20 && !quit; i++) {
        siginfo_t event = {0};
        if (waitid(P_PID, child, &event, WSTOPPED | WEXITED | WNOWAIT | WNOHANG)) break;
        if (!event.si_pid) {
            delay(10);
            continue;
        }
        Display d;
        if (event.si_code != CLD_STOPPED || event.si_status != SIGSTOP || !display_open(&d))
            break;
        size_t row_size = RM_W * (d.v.bits_per_pixel / 8);
        for (unsigned y = 0; y < RM_BATTERY_BANNER_ROWS; y++)
            memcpy(backup + y * row_size, display_row(&d, y), row_size);
        present_rows(&d, pixels, RM_BATTERY_BANNER_ROWS);
        delay(2300);
        for (unsigned y = 0; y < RM_BATTERY_BANNER_ROWS; y++)
            memcpy(display_row(&d, y), backup + y * row_size, row_size);
        display_close(&d);
        shown = 1;
        break;
    }
    kill(-child, SIGCONT);
done:
    if (a) rm_destroy(a);
    free(a);
    free(pixels);
    free(backup);
    return shown;
}
static void sound_stop(pid_t *pid) {
    if (*pid > 0) {
        if (!waitpid(*pid, NULL, WNOHANG)) {
            kill(*pid, SIGTERM);
            waitpid(*pid, NULL, 0);
        }
        *pid = 0;
    }
}
static void sound_play(RmApp *a, int event, pid_t *pid) {
    sound_stop(pid);
    if (!a->cfg.sound || event < 0 || event >= RM_SOUNDS)
        return;
    char sub[128], path[RM_MAX_PATH];
    snprintf(sub, sizeof(sub), "themes/%s/sounds/%s.wav", rm_theme_ids[a->cfg.theme],
             rm_sound_ids[event]);
    if (!rm_join(path, sizeof(path), a->root, sub) || access(path, R_OK) ||
        access("/usr/bin/aplay", X_OK))
        return;
    *pid = fork();
    if (!*pid) {
        execl("/usr/bin/aplay", "aplay", "-q", path, (char *)NULL);
        _exit(127);
    }
    if (*pid < 0)
        *pid = 0;
}
typedef struct {
    uint32_t magic;
    int32_t percent, millivolts;
    uint32_t checksum;
} BatteryMemo;
typedef struct {
    RmBattery reading;
    int warning;
} BatteryStatus;
static uint32_t battery_checksum(const BatteryMemo *m) {
    uint32_t hash = 2166136261u;
    const unsigned char *bytes = (const unsigned char *)m;
    for (unsigned i = 0; i < 12; i++) hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}
static const char *battery_memo_name(int kind) {
    return kind == RM_BATTERY_COARSE ? "battery-q20.dat" : "battery-estimate.dat";
}
static int battery_restore(const char *state, RmBatteryFilter *f, RmBattery raw, uint64_t now) {
    char path[RM_MAX_PATH];
    if (raw.estimated == RM_BATTERY_GAUGE ||
        (raw.estimated == RM_BATTERY_COARSE && raw.millivolts >= RM_Q20_FULL_MV) ||
        !rm_join(path, sizeof(path), state, battery_memo_name(raw.estimated))) return 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    BatteryMemo memo;
    struct stat info;
    int ok = !fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size == sizeof(memo) &&
             read(fd, &memo, sizeof(memo)) == sizeof(memo);
    close(fd);
    if (!ok || memo.magic != 0x31424d52u || memo.checksum != battery_checksum(&memo) ||
        memo.millivolts < 2800 || memo.millivolts > 4500 ||
        abs(memo.millivolts - raw.millivolts) > 600)
        return 0;
    /* Keep the charge estimate, but start a fresh voltage window: the old
       charger/load voltage must not become a synthetic sample after boot. */
    int mv = raw.estimated == RM_BATTERY_COARSE ? memo.millivolts : raw.millivolts;
    return rm_battery_resume(f, raw.estimated, memo.percent, mv, now);
}
static int battery_store(const char *state, const RmBatteryFilter *f) {
    char path[RM_MAX_PATH], temp[RM_MAX_PATH];
    int mv = f->estimate_kind == RM_BATTERY_COARSE ? f->reference_mv : f->filtered_mv;
    if (!f->count || f->percent < 0 || f->percent > 100 ||
        mv < 2800 || mv > 4500 ||
        !rm_join(path, sizeof(path), state, battery_memo_name(f->estimate_kind)) ||
        snprintf(temp, sizeof(temp), "%s.new", path) >= (int)sizeof(temp)) return 0;
    BatteryMemo memo = {0x31424d52u, f->percent, mv, 0};
    memo.checksum = battery_checksum(&memo);
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, &memo, sizeof(memo)) == sizeof(memo) && !fsync(fd);
    if (close(fd)) ok = 0;
    if (ok) ok = !rename(temp, path);
    if (ok) {
        fd = open(state, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) { if (fsync(fd)) ok = 0; close(fd); }
    }
    if (!ok) unlink(temp);
    return ok;
}
static BatteryStatus battery_sample(const char *state, int game) {
    static RmBatteryFilter filter;
    static RmBatteryWarning warning;
    static BatteryStatus result = {{-1, 0, -1, 0}, 0};
    static uint64_t next, last_log;
    static int initialized, saved_percent = -2, logged_voltage = -1, logged_percent = -2;
    static int logged_game = -1, logged_usb = -2, logged_charging = -2, logged_warning = -1;
    uint64_t now = now_ms() / 1000;
    if (next && now < next) return result;
    next = now + 10;
    RmBattery raw = rm_battery_read("/sys/class/power_supply");
    int usb = raw.estimated == RM_BATTERY_COARSE ? rm_battery_usb_data("/sys/class/udc") : -1;
    if (!initialized && raw.percent >= 0) {
        int restored = battery_restore(state, &filter, raw, now);
        if (restored) saved_percent = filter.percent;
        fprintf(stderr, "Rumo battery: checkpoint=%s raw_mv=%d\n",
                restored ? "restored"
                : raw.estimated == RM_BATTERY_COARSE && raw.millivolts >= RM_Q20_FULL_MV
                    ? "top-of-scale"
                    : "unavailable", raw.millivolts);
        initialized = 1;
    }
    RmBattery b = rm_battery_filter(&filter, raw, now, !game);
    result.reading = b;
    result.warning = rm_battery_warning(&warning, b, now);
    /* A tiny atomic checkpoint only when the displayed estimate changes. */
    if (raw.estimated && b.percent >= 0 &&
        b.percent != saved_percent && battery_store(state, &filter))
        saved_percent = b.percent;
    int fd = open("/run/rumo-battery.new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
        int ok = write(fd, &result, sizeof(result)) == sizeof(result);
        if (close(fd)) ok = 0;
        if (ok) rename("/run/rumo-battery.new", "/run/rumo-battery");
    }
    if (last_log && now - last_log < 60 && raw.millivolts == logged_voltage &&
        b.percent == logged_percent && game == logged_game && usb == logged_usb &&
        b.charging == logged_charging && result.warning == logged_warning) return result;
    last_log = now;
    logged_voltage = raw.millivolts;
    logged_percent = b.percent;
    logged_game = game;
    logged_usb = usb;
    logged_charging = b.charging;
    logged_warning = result.warning;
    char path[RM_MAX_PATH], previous[RM_MAX_PATH];
    if (rm_join(path, sizeof(path), state, "power-samples.log") &&
        rm_join(previous, sizeof(previous), state, "power-samples.previous.log")) {
        struct stat info;
        if (!lstat(path, &info) && S_ISREG(info.st_mode) && info.st_size > 32768)
            rename(path, previous);
        fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd >= 0) {
            dprintf(fd, "uptime=%llu raw_mv=%d filtered_mv=%d shown=%d estimated=%d charging=%d game=%d usb_data=%d warning=%d\n",
                    (unsigned long long)now, raw.millivolts, b.millivolts, b.percent, b.estimated,
                    b.charging, game, usb, result.warning);
            close(fd);
        }
    }
    return result;
}
static void battery_update(RmApp *a) {
    static int warned;
    BatteryStatus status = {{-1, 0, -1, 0}, 0};
    FILE *saved = fopen("/run/rumo-battery", "rb");
    if (saved) {
        if (fread(&status, sizeof(status), 1, saved) != 1 ||
            status.reading.percent < -1 || status.reading.percent > 100)
            status = (BatteryStatus){{-1, 0, -1, 0}, 0};
        fclose(saved);
    }
    RmBattery b = status.reading;
    static int base_mv, peak_mv;
    static uint64_t stable_since;
    uint64_t now = now_ms();
    /* A wall adapter may have no USB data. Show only a sustained voltage
       trend, resetting on a drop, after a pause or when the menu restarts. */
    if (b.estimated != RM_BATTERY_COARSE || !base_mv || b.millivolts < peak_mv) {
        base_mv = peak_mv = b.millivolts;
        stable_since = now;
    } else if (b.millivolts > peak_mv) {
        peak_mv = b.millivolts;
        stable_since = now;
    }
    int rising = peak_mv >= base_mv + 180 && now - stable_since >= 30000 &&
                 now - stable_since < 180000;
    int icon = rm_power_icon("/sys/class/power_supply", "/sys/class/udc", rising);
    if (!warned && status.warning)
        rm_notice(a, "Низкое напряжение батареи. Подключи питание.",
                     "Low battery voltage. Connect power.");
    warned = status.warning;
    if (b.percent != a->status_battery || b.estimated != a->status_battery_estimated ||
        icon != a->status_charging) {
        a->status_battery = b.percent;
        a->status_battery_estimated = b.estimated;
        a->status_charging = icon;
        a->dirty = 1;
    }
}
static void animate(Display *d, RmApp *a, uint32_t *old, uint32_t *next, uint32_t *scratch,
                    unsigned duration) {
    if (!a->cfg.animation || a->cfg.theme == RM_CHICAGO || a->cfg.theme == RM_NITRO) {
        present(d, next);
        return;
    }
    uint64_t start = now_ms();
    unsigned progress = 0;
    do {
        progress = (unsigned)((now_ms() - start) * 256 / duration);
        if (progress > 256)
            progress = 256;
        rm_transition(a->cfg.theme, old, next, scratch, progress);
        present(d, scratch);
        if (progress < 256) {
            unsigned elapsed = (unsigned)(now_ms() - start);
            unsigned due = ((elapsed / 16) + 1) * 16;
            delay(due - elapsed);
        }
    } while (progress < 256 && !quit);
}
static int send_request(int fd, const Request *r) {
    const char *p = (const char *)r;
    size_t left = sizeof(*r);
    while (left) {
        ssize_t n = write(fd, p, left);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        left -= (size_t)n;
        p += n;
    }
    return 1;
}
static unsigned boot_stamp(const RmApp *a) {
    char value[RM_MAX_PATH + 128];
    snprintf(value, sizeof(value), "%u/%u/%u/%s", a->cfg.theme, a->cfg.dark,
             a->cfg.accent, a->cfg.backgrounds[a->cfg.theme]);
    return rm_hash(value);
}
static void boot_sync(RmApp *a, uint32_t *frame) {
    char temporary[RM_MAX_PATH], path[RM_MAX_PATH];
    if (!rm_join(path, sizeof(path), a->state, "boot.bmp") ||
        !rm_join(temporary, sizeof(temporary), a->state, "boot.tmp")) return;
    rm_render_power(a, frame, 2, 256);
    if (!rm_bmp8(temporary, frame) || rename(temporary, path)) { unlink(temporary); return; }
    pid_t child = fork();
    if (!child) { execl("/usr/lib/rumo/splash-sync.sh", "splash-sync.sh", (char *)NULL); _exit(127); }
    if (child > 0) { int status; while (waitpid(child, &status, 0) < 0 && errno == EINTR) {} }
}
static int run_ui(const char *root, const char *roms, const char *state, int requests,
                  const char *notice, int startup) {
    RmApp *a = calloc(1, sizeof(*a));
    uint32_t *old = calloc(RM_PIXELS, 4), *next = malloc(RM_PIXELS * 4),
             *scratch = malloc(RM_PIXELS * 4);
    Display d = {.fd = -1};
    int input = -1;
    pid_t audio = 0;
    int result = 1;
    if (!a || !old || !next || !scratch || !rm_init(a, root, roms, state) || !display_open(&d) ||
        (input = input_open()) < 0) {
        fprintf(stderr, "Rumo: resources, framebuffer or built-in keypad unavailable\n");
        goto done;
    }
    fprintf(stderr, "Rumo UI: resources, display and keypad ready\n");
    battery_update(a);
    if (notice && *notice)
        rm_notice(a, notice, notice);
    if (startup) {
        if (!rm_boot_frame("/boot/rumo-startup.bmp", next)) rm_render_power(a, next, 2, 256);
        sound_play(a, RM_BOOT, &audio);
        present(&d, next);
        memcpy(old, next, RM_PIXELS * 4);
        delay(160);
    }
    rm_render(a, next);
    if (startup) animate(&d, a, old, next, scratch, 160);
    else present(&d, next);
    memcpy(old, next, RM_PIXELS * 4);
    a->dirty = 0;
    fprintf(stderr, "Rumo UI: menu ready\n");
    uint64_t toast = 0, battery_at = now_ms() + 2000, boot_at = now_ms() + 800, title_at = now_ms() + 3000;
    unsigned saved_boot = boot_stamp(a) ^ 1u;
    while (!quit) {
        int old_view = a->view, old_tab = a->tab, old_group = a->group;
        unsigned old_theme = a->cfg.theme;
        struct pollfd p = {input, POLLIN, 0};
        int ready = poll(&p, 1, a->message_ticks ? 100 : 500);
        if (ready < 0 && errno != EINTR)
            break;
        if (p.revents & POLLIN) {
            struct input_event e;
            while (read(input, &e, sizeof(e)) == sizeof(e)) {
                  if (e.type == EV_KEY && a->view == RM_INPUT) {
                      unsigned char pressed[(KEY_MAX + 8) / 8] = {0};
                      ioctl(input, EVIOCGKEY(sizeof(pressed)), pressed);
                      snprintf(a->input, sizeof(a->input), "Linux code: %u / value: %d", e.code, e.value);
                      snprintf(a->input_held, sizeof(a->input_held), "START:%d SEL:%d L:%d R:%d FN:%d",
                               rm_key_down(pressed, KEY_ENTER), rm_key_down(pressed, KEY_ESC),
                               rm_key_down(pressed, KEY_TAB), rm_key_down(pressed, KEY_BACKSPACE),
                               rm_key_down(pressed, RM_SLEEP_KEY));
                      a->dirty = 1;
                      if (e.code != KEY_LEFTCTRL && e.code != KEY_RIGHTCTRL) continue;
                  }
                  if (e.type == EV_KEY && (e.value == 1 || e.value == 2)) {
                    int key = key_code(e.code);
                    if (key >= 0) {
                        if (e.value == 2 && key > RM_RIGHT)
                            continue;
                        rm_key(a, key);
                        title_at = now_ms() + 3000;
                        if (a->view == RM_INPUT)
                            snprintf(a->input, sizeof(a->input), "Linux code: %u / action: %d",
                                     e.code, key);
                    }
                }
            }
        }
        if (a->message_ticks) {
            if (!toast)
                toast = now_ms() + 3500;
            if (now_ms() >= toast) {
                a->message_ticks = 0;
                toast = 0;
                a->dirty = 1;
            }
        } else
            toast = 0;
        if (now_ms() >= battery_at) {
            battery_update(a);
            battery_at = now_ms() + 2000;
        }
        if (now_ms() >= title_at) {
            title_at = now_ms() + 3000;
            if (a->title_pages > 1 && rm_list_mode(a)) {
                a->title_page = (a->title_page + 1) % a->title_pages;
                a->dirty = 1;
            }
        }
        if (now_ms() >= boot_at && !a->action && boot_stamp(a) != saved_boot) {
            boot_sync(a, scratch);
            saved_boot = boot_stamp(a);
        }
        if (a->action) {
            Request request = {.action = a->action};
            a->action = 0;
            if (request.action == RM_LAUNCH) {
                RmGame *g = &a->games[a->indices[a->selection]];
                if (!rm_profile(a, g, request.exe, sizeof(request.exe), request.work,
                                sizeof(request.work)) ||
                    access(request.exe, X_OK)) {
                    rm_notice(a, "Проверь файлы приложения и права запуска",
                              "Check application files and executable permissions");
                    a->sound_event = RM_ERROR;
                    continue;
                }
                if (g->system != RM_PORTS)
                    snprintf(request.rom, sizeof(request.rom), "%s", g->path);
                g->played = (uint64_t)time(NULL);
                if (!rm_save(a)) {
                    rm_notice(a, "Не удалось сохранить библиотеку", "Could not save library");
                    continue;
                }
            }
            if (request.action == RM_SUSPEND) {
                send_request(requests, &request);
                continue;
            }
            if (request.action == RM_POWER) {
                rm_save(a);
                boot_sync(a, scratch);
                sound_play(a, RM_SHUTDOWN, &audio);
                rm_render_power(a, next, 1, 256);
                animate(&d, a, old, next, scratch, 280);
                delay(150);
            }
            send_request(requests, &request);
            result = 0;
            break;
        }
        if (a->dirty) {
            sound_play(a, a->sound_event, &audio);
            a->sound_event = -1;
            rm_render(a, next);
            if (old_theme == a->cfg.theme &&
                (old_view != a->view || old_tab != a->tab || old_group != a->group))
                animate(&d, a, old, next, scratch, a->cfg.theme == RM_AERO ? 160 : 120);
            else present(&d, next);
            if (boot_stamp(a) != saved_boot) boot_at = now_ms() + 600;
            memcpy(old, next, RM_PIXELS * 4);
            a->dirty = 0;
        }
    }
done:
    sound_stop(&audio);
    if (input >= 0)
        close(input);
    display_close(&d);
    if (a) {
        rm_destroy(a);
        free(a);
    }
    free(old);
    free(next);
    free(scratch);
    return result;
}

static int read_number(const char *path, int *value) {
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int ok = fscanf(f, "%d", value) == 1;
    fclose(f);
    return ok;
}
static int brightness(const char *path, int value) {
    FILE *f = fopen(path, "w");
    if (!f)
        return 0;
    int ok = fprintf(f, "%d\n", value) > 0;
    if (fclose(f))
        ok = 0;
    return ok;
}
static int backlight_path(char *path, size_t cap) {
    glob_t paths;
    if (glob("/sys/class/backlight/*/brightness", 0, NULL, &paths)) return 0;
    int found = paths.gl_pathc == 1 && strlen(paths.gl_pathv[0]) < cap;
    if (found) snprintf(path, cap, "%s", paths.gl_pathv[0]);
    globfree(&paths);
    return found;
}
#define RM_DIM_DELAY_MS 30000
typedef struct {
    char path[RM_MAX_PATH];
    uint64_t deadline;
    int saved, dimmed;
} IdleLight;

static void idle_light_activity(IdleLight *light, uint64_t now) {
    if (light->saved) {
        int current;
        if (read_number(light->path, &current) && current == light->dimmed)
            brightness(light->path, light->saved);
        light->saved = 0;
    }
    light->deadline = now + RM_DIM_DELAY_MS;
}
static void idle_light_tick(IdleLight *light, uint64_t now) {
    if (!*light->path || light->saved || now < light->deadline) return;
    light->deadline = now + RM_DIM_DELAY_MS;
    int current;
    if (!read_number(light->path, &current) || current < 3 || current > 65535) return;
    light->dimmed = (current + 1) / 2;
    if (brightness(light->path, light->dimmed))
        light->saved = current;
}
static int wake_key(unsigned code) {
    return code == RM_SLEEP_KEY || code == KEY_LEFTALT || code == KEY_ENTER;
}
static void hotkey_log(const char *state, unsigned event_mask, unsigned snapshot_mask,
                       int snapshot_ok, const RmSleepHold *hold, int triggered) {
    static unsigned previous = ~0u;
    unsigned mask = snapshot_ok ? snapshot_mask : event_mask;
    if (mask == previous && !triggered) return;
    previous = mask;
    char path[RM_MAX_PATH], backup[RM_MAX_PATH];
    if (!rm_join(path, sizeof(path), state, "hotkeys.log") ||
        !rm_join(backup, sizeof(backup), state, "hotkeys.previous.log")) return;
    struct stat s;
    if (!lstat(path, &s) && S_ISREG(s.st_mode) && s.st_size > 32768) rename(path, backup);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
        dprintf(fd, "uptime_ms=%llu events=%02x snapshot=%02x ioctl=%d pending=%d armed=%d trigger=%d\n",
                (unsigned long long)now_ms(), event_mask, snapshot_mask, snapshot_ok,
                hold->pending, hold->armed, triggered);
        close(fd);
    }
}
static int hotkey_update(int input, unsigned char *keys, RmSleepHold *shortcut, const char *state) {
    struct input_event e;
    while (read(input, &e, sizeof(e)) == sizeof(e)) {
        if (e.type == EV_KEY && e.code <= KEY_MAX) {
            unsigned char mask = (unsigned char)(1u << (e.code % 8));
            if (e.value) keys[e.code / 8] |= mask;
            else keys[e.code / 8] &= (unsigned char)~mask;
        }
    }
    unsigned event_mask = rm_sleep_mask(keys);
    unsigned char snapshot[(KEY_MAX + 8) / 8] = {0};
    int snapshot_ok = ioctl(input, EVIOCGKEY(sizeof(snapshot)), snapshot) >= 0;
    if (snapshot_ok) memcpy(keys, snapshot, sizeof(snapshot));
    int triggered = rm_sleep_tick(shortcut, keys, now_ms());
    hotkey_log(state, event_mask, rm_sleep_mask(snapshot), snapshot_ok, shortcut, triggered);
    return triggered;
}
static pid_t hotkey_daemon(void) {
    DIR *dir = opendir("/proc");
    if (!dir) return -1;
    struct dirent *entry;
    pid_t found = -1;
    while ((entry = readdir(dir))) {
        char *end;
        long pid = strtol(entry->d_name, &end, 10);
        if (*end || pid <= 1) continue;
        char path[80], target[256];
        snprintf(path, sizeof(path), "/proc/%ld/exe", pid);
        ssize_t n = readlink(path, target, sizeof(target) - 1);
        if (n < 0) continue;
        target[n] = 0;
        if (!strcmp(target, "/usr/bin/daemon") || !strcmp(target, "/usr/sbin/daemon")) {
            if (found > 0) { found = -1; break; }
            found = (pid_t)pid;
        }
    }
    closedir(dir);
    return found;
}
static int governor(char *previous, size_t cap, int restore) {
    const char *path = "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor";
    if (!restore) {
        FILE *f = fopen(path, "r");
        if (!f) return 0;
        int ok = fgets(previous, (int)cap, f) != NULL;
        fclose(f);
        if (!ok) return 0;
        previous[strcspn(previous, "\r\n")] = 0;
        if (!*previous) return 0;
    }
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    int ok = fprintf(f, "%s\n", restore ? previous : "powersave") > 0;
    if (fclose(f)) ok = 0;
    return ok;
}
static int pause_session(int input, pid_t child) {
    char path[RM_MAX_PATH] = {0};
    int original = 0;
    if (!backlight_path(path, sizeof(path)) || !read_number(path, &original) ||
        original <= 0 || original > 65535) {
        fprintf(stderr, "Rumo: backlight not available; pause rejected\n");
        return 0;
    }
    unsigned char keys[(KEY_MAX + 8) / 8] = {0};
    if (kill(-child, SIGSTOP)) {
        fprintf(stderr, "Rumo pause: cannot stop app: %s\n", strerror(errno));
        goto failed;
    }
    pid_t daemon = hotkey_daemon();
    int stopped_daemon = daemon > 1 && kill(daemon, SIGSTOP) == 0;
    int audio = open("/dev/miyoo_snd", O_RDWR | O_CLOEXEC);
    unsigned long volume = 0;
    int muted = audio >= 0 && ioctl(audio, _IOWR(0x101, 0, unsigned long), &volume) == 0 && volume <= 10;
    if (muted) ioctl(audio, _IOWR(0x100, 0, unsigned long), 0ul);
    char previous_governor[64] = {0};
    int reduced = governor(previous_governor, sizeof(previous_governor), 0);
    int wake = 0, released = 0, grabbed = 0;
    if (!brightness(path, 0)) {
        goto awake;
    }
    fprintf(stderr, "Rumo pause: app stopped, hotkeys=%d audio=%d cpufreq=%d; wake Lfunction/A/START\n",
            stopped_daemon, muted, reduced);
    /* Go dark while the shortcut is still held. Ignore it until released. */
    while (!quit) {
        struct pollfd p = {input, POLLIN, 0};
        poll(&p, 1, 100);
        struct input_event e;
        while (read(input, &e, sizeof(e)) == sizeof(e)) {
            if (released && e.type == EV_KEY && wake_key(e.code)) {
                if (e.value == 1)
                    wake = 1;
                if (e.value == 0 && wake)
                    goto awake;
            }
        }
        if (ioctl(input, EVIOCGKEY(sizeof(keys)), keys) >= 0) {
            int pressed = rm_sleep_keys(keys) || rm_key_down(keys, KEY_LEFTALT) ||
                          rm_key_down(keys, KEY_ENTER);
            if (!released && !pressed) {
                /* The paused app has its shortcut-release events queued now. */
                released = 1;
                grabbed = ioctl(input, EVIOCGRAB, 1) == 0;
            } else if (released) {
                if (pressed) wake = 1;
                else if (wake) goto awake;
            }
        }
        if (kill(child, 0) && errno == ESRCH)
            break;
    }
awake:
    if (reduced) governor(previous_governor, sizeof(previous_governor), 1);
    if (muted) ioctl(audio, _IOWR(0x100, 0, unsigned long), volume);
    if (audio >= 0) close(audio);
    brightness(path, original);
    if (stopped_daemon) kill(daemon, SIGCONT);
    kill(-child, SIGCONT);
    delay(50);
    if (grabbed) ioctl(input, EVIOCGRAB, 0);
    return 1;
failed:
    ioctl(input, EVIOCGRAB, 0);
    return 0;
}
int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: rumo-micro ROOT ROMS STATE\n");
        return 2;
    }
    signal(SIGINT, interrupted);
    signal(SIGTERM, interrupted);
    signal(SIGPIPE, SIG_IGN);
    int input = input_open();
    if (input < 0) {
        fprintf(stderr, "Rumo: built-in keypad not found\n");
        return 1;
    }
    /* Keep fbcon text out of our frames; retain the last frame during poweroff. */
    RmConsole console;
    rm_console_open(&console);
    if (console.fd >= 0) ioctl(console.fd, KDSETMODE, KD_GRAPHICS);
    char launch_path[RM_MAX_PATH];
    int launches = rm_join(launch_path, sizeof(launch_path), argv[3], "launches.log")
        ? open(launch_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
    if (launches >= 0) dprintf(launches, "\nRumo %s session, tty=%d pid=%ld\n", RM_VERSION, console.active, (long)getpid());
    battery_sample(argv[3], 0);
    int startup = 1;
    int exiting = 0, session_error = 0;
    char notice[128] = {0};
    IdleLight idle = {0};
    backlight_path(idle.path, sizeof(idle.path));
    while (!quit && !exiting) {
        idle_light_activity(&idle, now_ms());
        int channel[2];
        if (pipe2(channel, O_CLOEXEC))
            { perror("Rumo session pipe"); session_error = 1; break; }
        pid_t child = fork();
        if (child < 0) {
            perror("Rumo menu fork");
            session_error = 1;
            close(channel[0]);
            close(channel[1]);
            break;
        }
        if (!child) {
            setpgid(0, 0);
            close(channel[0]);
            close(input);
            _exit(run_ui(argv[1], argv[2], argv[3], channel[1], notice, startup));
        }
        startup = 0;
        setpgid(child, child);
        close(channel[1]);
        notice[0] = 0;
        Request request = {0};
        int running = 1, game = 0, game_warned = 0;
        RmSleepHold shortcut = {.armed = 1};
        unsigned char keys[(KEY_MAX + 8) / 8] = {0};
        while (running && !quit) {
            BatteryStatus battery = battery_sample(argv[3], game);
            if (!battery.warning)
                game_warned = 0;
            else if (game && !game_warned) {
                game_warned = 1;
                int shown = battery_banner(child, argv[1], argv[3], battery.reading);
                fprintf(stderr, "Rumo battery: game warning %s at %d mV\n",
                        shown ? "shown" : "deferred to menu", battery.reading.millivolts);
            }
            struct pollfd p[2] = {{input, POLLIN, 0}, {channel[0], POLLIN, 0}};
            poll(p, game ? 1 : 2, shortcut.pending ? 25 : game ? 100 : 500);
            int triggered = hotkey_update(input, keys, &shortcut, argv[3]);
            if (!game) {
                uint64_t now = now_ms();
                if (triggered || ((p[0].revents | p[1].revents) & POLLIN))
                    idle_light_activity(&idle, now);
                else
                    idle_light_tick(&idle, now);
            }
            if (triggered) {
                fprintf(stderr, "Rumo pause: shortcut detected, mask=%02x\n", rm_sleep_mask(keys));
                pause_session(input, child);
                idle_light_activity(&idle, now_ms());
                memset(keys, 0, sizeof(keys));
            }
            if (!game && (p[1].revents & POLLIN)) {
                ssize_t n = read(channel[0], &request, sizeof(request));
                if (n == sizeof(request) && request.action == RM_SUSPEND) {
                    pause_session(input, child);
                    idle_light_activity(&idle, now_ms());
                    request.action = 0;
                }
            }
            int status;
            pid_t done = waitpid(child, &status, WNOHANG | WUNTRACED);
            if (done == child && WIFSTOPPED(status)) {
                if (launches >= 0) dprintf(launches, "pid=%ld stopped signal=%d\n", (long)child, WSTOPSIG(status));
                if (game && (WSTOPSIG(status) == SIGTTIN || WSTOPSIG(status) == SIGTTOU)) {
                    rm_console_foreground(console.fd, child);
                    kill(-child, SIGCONT);
                }
                continue;
            }
            if (done == child) {
                running = 0;
                if (!game && launches >= 0) {
                    dprintf(launches, "menu pid=%ld exit=%d signal=%d\n", (long)child,
                        WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                        WIFSIGNALED(status) ? WTERMSIG(status) : 0);
                    fsync(launches);
                }
                /* The UI may send and exit between poll() and waitpid(). */
                if (!game && request.action == RM_NONE) {
                    Request final_request;
                    if (rm_session_request(channel[0], &final_request, sizeof(final_request)))
                        request = final_request;
                }
                if (!game && request.action == RM_LAUNCH && WIFEXITED(status) &&
                    !WEXITSTATUS(status)) {
                    idle_light_activity(&idle, now_ms());
                    child = fork();
                    if (!child) {
                        setpgid(0, 0);
                        close(input);
                        close(channel[0]);
                        char name[64], path[RM_MAX_PATH];
                        snprintf(name, sizeof(name), "game-%08x-%08x.log", rm_hash(request.exe), rm_hash(request.rom));
                        if (rm_join(path, sizeof(path), argv[3], name)) {
                            char previous[RM_MAX_PATH];
                            if (snprintf(previous, sizeof(previous), "%s.previous", path) < (int)sizeof(previous))
                                rename(path, previous);
                            int log = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
                            if (log >= 0) { dup2(log, STDOUT_FILENO); dup2(log, STDERR_FILENO); close(log); }
                        }
                        setvbuf(stdout, NULL, _IONBF, 0);
                        setvbuf(stderr, NULL, _IONBF, 0);
                        fprintf(stderr, "Rumo %s launch: %s (cwd=%s) ROM=%s\n", RM_VERSION, request.exe, request.work, request.rom);
                        if (launches >= 0) dprintf(launches, "pid=%ld exec=%s cwd=%s log=%s\n", (long)getpid(), request.exe, request.work, name);
                        fsync(STDERR_FILENO);
                        if (launches >= 0) fsync(launches);
                        rm_console_release(&console);
                        signal(SIGTTIN, SIG_DFL); signal(SIGTTOU, SIG_DFL);
                        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL);
                        if (chdir(request.work))
                            _exit(126);
                        fprintf(stderr, "Rumo launch: %s (cwd=%s)\n", request.exe, request.work);
                        if (*request.rom)
                            execl(request.exe, request.exe, request.rom, (char *)NULL);
                        else
                            execl(request.exe, request.exe, (char *)NULL);
                        fprintf(stderr, "exec failed: %s\n", strerror(errno));
                        _exit(127);
                    }
                    if (child > 0) {
                        setpgid(child, child);
                        game = running = 1;
                        request.action = 0;
                    } else
                        snprintf(notice, sizeof(notice), "Could not start application");
                } else if (game) {
                    if (launches >= 0) dprintf(launches, "pid=%ld exit=%d signal=%d\n", (long)child,
                        WIFEXITED(status) ? WEXITSTATUS(status) : -1, WIFSIGNALED(status) ? WTERMSIG(status) : 0);
                    if (launches >= 0) fsync(launches);
                    rm_console_restore(&console);
                    if (!WIFEXITED(status) || WEXITSTATUS(status))
                        snprintf(notice, sizeof(notice),
                                 "Application exited with an error; see session.log");
                } else if (request.action == RM_POWER) {
                    int stopping = open("/run/rumo-stopping", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
                    if (stopping >= 0) { write(stopping, "poweroff\n", 8); close(stopping); }
                    sync();
                    pid_t power = fork();
                    if (!power) {
                        execl("/sbin/poweroff", "poweroff", (char *)NULL);
                        _exit(127);
                    }
                    int power_status;
                    if (power > 0 && waitpid(power, &power_status, 0) == power &&
                        WIFEXITED(power_status) && !WEXITSTATUS(power_status))
                        exiting = 1;
                    else {
                        unlink("/run/rumo-stopping");
                        snprintf(notice, sizeof(notice), "Poweroff failed; see session.log");
                    }
                } else if (request.action != RM_EXIT && (!WIFEXITED(status) || WEXITSTATUS(status))) {
                    exiting = 1;
                    session_error = 1;
                }
            }
        }
        if (quit && running) {
            kill(-child, SIGCONT);
            kill(-child, SIGTERM);
            waitpid(child, NULL, 0);
        }
        close(channel[0]);
    }
    if (!exiting || session_error) idle_light_activity(&idle, now_ms());
    close(input);
    if (launches >= 0) close(launches);
    if (console.fd >= 0) close(console.fd);
    return session_error;
}
