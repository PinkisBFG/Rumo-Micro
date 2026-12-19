#include "battery.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <dirent.h>

static int attribute(const char *folder, const char *name, char *text, size_t cap) {
    char path[RM_MAX_PATH];
    if (!rm_join(path, sizeof(path), folder, name))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(text, 1, cap - 1, f);
    int ok = !ferror(f) && fgetc(f) == EOF;
    fclose(f);
    text[n] = 0;
    while (n && isspace((unsigned char)text[n - 1]))
        text[--n] = 0;
    return ok && n > 0;
}
static int number(const char *text, long *out) {
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end)
        return 0;
    *out = value;
    return 1;
}
int rm_battery_estimate_mv(int mv) {
    /* Approximate single-cell Li-ion display curve, not a calibrated fuel gauge. */
    static const int volts[] = {3300, 3520, 3700, 3800, 3900, 4100, 4200};
    static const int level[] = {0, 10, 30, 50, 70, 95, 100};
    if (mv < 2800 || mv > 4500)
        return -1;
    if (mv <= volts[0])
        return 0;
    for (unsigned i = 1; i < sizeof(volts) / sizeof(volts[0]); i++)
        if (mv <= volts[i]) {
            int percent = level[i - 1] + (mv - volts[i - 1]) * (level[i] - level[i - 1]) /
                                             (volts[i] - volts[i - 1]);
            return percent;
        }
    return 100;
}
static int q20_percent(int mv) {
    /* Keep the measured low-voltage steps and use the Q20's full-charge
       startup reading for the upper end of the estimate. */
    static const int percent[] = {0, 1, 5, 10, 20, 30, 40, 60, 85, 100};
    if (mv < 2800 || mv > 4500) return -1;
    if (mv <= 3240) return 0;
    if (mv >= RM_Q20_FULL_MV) return 100;
    int steps = (mv - 3240) / 90, remainder = (mv - 3240) % 90;
    return percent[steps] + remainder * (percent[steps + 1] - percent[steps]) / 90;
}
RmBattery rm_battery_read(const char *root) {
    RmBattery fallback = {-1, 0, -1, 0};
    DIR *d = opendir(root);
    if (!d)
        return fallback;
    struct dirent *e;
    unsigned count = 0;
    while (count++ < 64 && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char folder[RM_MAX_PATH], value[96];
        if (!rm_join(folder, sizeof(folder), root, e->d_name))
            continue;
        int miyoo = !strcmp(e->d_name, "miyoo-battery");
        if (attribute(folder, "type", value, sizeof(value))) {
            if (strcmp(value, "Battery"))
                continue;
        } else if (!miyoo)
            continue;
        if (attribute(folder, "present", value, sizeof(value)) && !strcmp(value, "0"))
            continue;
        RmBattery result = {-1, 0, -1, 0};
        if (attribute(folder, "status", value, sizeof(value)))
            result.charging = !strcmp(value, "Charging") ? 1
                              : (!strcmp(value, "Discharging") || !strcmp(value, "Full") ||
                                 !strcmp(value, "Not charging"))
                                  ? 0
                                  : -1;
        long raw;
        if (attribute(folder, "capacity", value, sizeof(value)) && number(value, &raw) &&
            raw >= 0 && raw <= 100) {
            result.percent = (int)raw;
            closedir(d);
            return result;
        }
        if (attribute(folder, "voltage_now", value, sizeof(value)) && number(value, &raw)) {
            int mv = raw >= 2800000 && raw <= 4500000      ? (int)(raw / 1000)
                     : miyoo && raw >= 2800 && raw <= 4500 ? (int)raw
                                                           : -1;
            result.percent = miyoo ? q20_percent(mv) : rm_battery_estimate_mv(mv);
            if (result.percent >= 0)
                result.estimated = miyoo ? RM_BATTERY_COARSE : RM_BATTERY_ESTIMATE;
            result.millivolts = mv;
            if (fallback.percent < 0 && result.percent >= 0)
                fallback = result;
        }
    }
    closedir(d);
    return fallback;
}

int rm_battery_usb_data(const char *root) {
    DIR *d = opendir(root);
    if (!d) return -1;
    int known = -1;
    struct dirent *entry;
    unsigned count = 0;
    while (count++ < 32 && (entry = readdir(d))) {
        if (entry->d_name[0] == '.') continue;
        char folder[RM_MAX_PATH], speed[48];
        if (!rm_join(folder, sizeof(folder), root, entry->d_name) ||
            !attribute(folder, "current_speed", speed, sizeof(speed))) continue;
        /* MUSB clears the negotiated speed on disconnect. It does not
           report charge-only cables through this attribute. */
        if (!strcmp(speed, "full-speed") || !strcmp(speed, "high-speed") ||
            !strcmp(speed, "low-speed") || !strcmp(speed, "super-speed") ||
            !strcmp(speed, "super-speed-plus")) {
            known = 1;
            break;
        }
        if (!strcmp(speed, "unknown") || !strcmp(speed, "UNKNOWN"))
            known = 0;
    }
    closedir(d);
    return known;
}

/* UI only. USB enumeration and rising voltage are not charge-current sensors. */
int rm_power_icon(const char *supplies, const char *udc, int rising) {
    int connected = 0, known = 0;
    DIR *d = opendir(supplies);
    if (d) {
        struct dirent *e;
        unsigned count = 0;
        while (count++ < 64 && (e = readdir(d))) {
            char folder[RM_MAX_PATH], type[48], value[48];
            if (e->d_name[0] == '.' || !rm_join(folder, sizeof(folder), supplies, e->d_name))
                continue;
            if (!attribute(folder, "type", type, sizeof(type))) {
                if (strcmp(e->d_name, "miyoo-battery")) continue;
                strcpy(type, "Battery");
            }
            if (!strcmp(type, "Battery")) {
                if (attribute(folder, "present", value, sizeof(value)) && !strcmp(value, "0"))
                    continue;
                if (!attribute(folder, "status", value, sizeof(value))) continue;
                if (!strcmp(value, "Charging")) {
                    closedir(d);
                    return RM_POWER_CHARGING;
                }
                if (!strcmp(value, "Discharging") || !strcmp(value, "Full") ||
                    !strcmp(value, "Not charging")) known = 1;
            } else if ((!strncmp(type, "USB", 3) || !strcmp(type, "Mains")) &&
                       attribute(folder, "online", value, sizeof(value)) && !strcmp(value, "1"))
                connected = 1;
        }
        closedir(d);
    }
    if (connected || rm_battery_usb_data(udc) == 1) return RM_POWER_CONNECTED;
    return rising && !known ? RM_POWER_RISING : RM_POWER_NONE;
}

int rm_battery_resume(RmBatteryFilter *f, int kind, int percent, int mv, uint64_t seconds) {
    /* Q20 voltage and the displayed estimate can diverge under load.
       Start each power session from its first live reading. */
    if (kind != RM_BATTERY_ESTIMATE || percent < 0 || percent > 100 ||
        mv < 2800 || mv > 4500)
        return 0;
    memset(f, 0, sizeof(*f));
    f->percent = percent;
    f->filtered_mv = f->samples[0] = mv;
    f->count = f->index = 1;
    f->changed_at = f->sampled_at = seconds;
    f->estimate_kind = kind;
    return 1;
}

RmBattery rm_battery_filter(RmBatteryFilter *f, RmBattery b, uint64_t seconds, int resting) {
    if (b.percent < 0) {
        if (f->estimate_kind == RM_BATTERY_COARSE) {
            f->trend_since = seconds;
            b.percent = f->percent;
            b.estimated = RM_BATTERY_COARSE;
        }
        return b;
    }
    if (!b.estimated) {
        memset(f, 0, sizeof(*f));
        return b; /* A real fuel gauge already accounts for charge and load. */
    }
    if (f->estimate_kind != b.estimated || seconds < f->sampled_at) {
        memset(f, 0, sizeof(*f));
        f->estimate_kind = b.estimated;
        f->percent = -1;
    }
    if (b.estimated == RM_BATTERY_COARSE) {
        if (f->count && seconds - f->sampled_at > 30) {
            f->count = f->index = 0;
            f->trend_since = seconds;
        }
        int previous_mv = f->count ? f->filtered_mv : 0;
        f->samples[f->index] = b.millivolts;
        f->index = (f->index + 1) % 5;
        if (f->count < 5) f->count++;
        int sorted[5];
        for (unsigned i = 0; i < f->count; i++) {
            int value = f->samples[i];
            unsigned j = i;
            while (j && sorted[j - 1] > value) { sorted[j] = sorted[j - 1]; j--; }
            sorted[j] = value;
        }
        f->filtered_mv = sorted[(f->count - 1) / 2];
        int target = q20_percent(f->filtered_mv);
        if (f->percent < 0) {
            f->percent = target;
            f->changed_at = f->trend_since = seconds;
        }
        /* Voltage rebounds at game exit or when USB power raises the ADC reading. */
        if (previous_mv && f->filtered_mv - previous_mv >= 180)
            f->rise_until = seconds + 180;
        int trend = target > f->percent && resting ? 1
                  : target < f->percent && b.charging != 1 ? -1 : 0;
        if (trend != f->trend) {
            f->trend = trend;
            f->trend_since = seconds;
        }
        uint64_t sustained = seconds - f->trend_since;
        unsigned interval = trend < 0 && (f->filtered_mv <= 3420 || f->percent - target >= 20)
                            ? 30 : 60;
        if (target == f->percent && sustained >= 60 && f->count == 5)
            f->reference_mv = f->filtered_mv;
        if (trend && f->count == 5 && sustained >= (trend > 0 || !resting ? 180 : 120) &&
            (trend < 0 || seconds >= f->rise_until) &&
            seconds - f->changed_at >= interval) {
            f->percent += trend;
            f->reference_mv = f->filtered_mv;
            f->changed_at = seconds;
        }
        f->sampled_at = seconds;
        b.percent = f->percent;
        b.millivolts = f->filtered_mv;
        return b;
    }
    if (!f->count) {
        f->percent = b.percent;
        f->filtered_mv = b.millivolts;
        f->changed_at = seconds;
    }
    f->samples[f->index] = b.millivolts;
    f->index = (f->index + 1) % 8;
    if (f->count < 8) f->count++;
    int total = 0;
    for (unsigned i = 0; i < f->count; i++) total += f->samples[i];
    f->filtered_mv = total / (int)f->count;
    int target = rm_battery_estimate_mv(f->filtered_mv);
    /* Bound display changes for voltage-only supplies. */
    unsigned interval = target > f->percent ? 120 : 60;
    uint64_t elapsed = seconds - f->changed_at;
    if (target != f->percent && elapsed >= interval) {
        /* Do not catch up with a large jump after a game or a suspended process. */
        int step = 1;
        if (target > f->percent) {
            if (b.charging != 0) f->percent += target - f->percent < step ? target - f->percent : step;
        } else
            f->percent -= f->percent - target < step ? f->percent - target : step;
        f->changed_at = seconds;
    } else if (target == f->percent) f->changed_at = seconds;
    f->sampled_at = seconds;
    b.percent = f->percent;
    b.millivolts = f->filtered_mv;
    return b;
}

int rm_battery_warning(RmBatteryWarning *w, RmBattery b, uint64_t seconds) {
    int low = b.charging != 1 && (b.millivolts > 0 ? b.millivolts <= 3550
              : !b.estimated && b.percent >= 0 && b.percent <= 10);
    int recovered = b.charging == 1 || (b.millivolts > 0 ? b.millivolts >= 3690
                    : !b.estimated && b.percent >= 15);
    if (!w->streak || seconds - w->sampled_at > 20) w->streak = 0;
    if (w->active ? recovered : low) {
        if (++w->streak >= (w->active ? 6u : 4u)) {
            w->active = !w->active;
            w->streak = 0;
        }
    } else w->streak = 0;
    w->sampled_at = seconds;
    return w->active;
}
