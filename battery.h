#ifndef RUMO_BATTERY_H
#define RUMO_BATTERY_H

#include <stddef.h>
#include <stdint.h>

#define RM_MAX_PATH 512
#define RM_Q20_FULL_MV 4050

typedef struct {
    int percent, estimated, charging, millivolts;
} RmBattery;
enum { RM_BATTERY_GAUGE, RM_BATTERY_ESTIMATE, RM_BATTERY_COARSE };
enum { RM_POWER_NONE, RM_POWER_CHARGING, RM_POWER_CONNECTED, RM_POWER_RISING };
int rm_power_icon(const char *supplies, const char *udc, int rising);
typedef struct {
    int percent, filtered_mv, samples[8], estimate_kind, trend, reference_mv;
    unsigned count, index;
    uint64_t changed_at, sampled_at, trend_since, rise_until;
} RmBatteryFilter;
typedef struct {
    uint64_t sampled_at;
    unsigned streak;
    int active;
} RmBatteryWarning;

int rm_join(char *out, size_t cap, const char *base, const char *name);
RmBattery rm_battery_read(const char *power_supply_root);
int rm_battery_usb_data(const char *udc_root);
int rm_battery_estimate_mv(int millivolts);
RmBattery rm_battery_filter(RmBatteryFilter *filter, RmBattery sample, uint64_t seconds, int resting);
int rm_battery_resume(RmBatteryFilter *filter, int kind, int percent, int millivolts, uint64_t seconds);
int rm_battery_warning(RmBatteryWarning *warning, RmBattery sample, uint64_t seconds);

#endif
