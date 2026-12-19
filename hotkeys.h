#ifndef RUMO_HOTKEYS_H
#define RUMO_HOTKEYS_H
#include <stdint.h>
#include <linux/input.h>

#define RM_SLEEP_KEY KEY_RIGHTALT
#define RM_SLEEP_HOLD_MS 160

typedef struct {
    uint64_t since;
    int pending, armed;
} RmSleepHold;
static int rm_key_down(const unsigned char *keys, unsigned code) {
    return (keys[code / 8] >> (code % 8)) & 1;
}
static unsigned rm_sleep_mask(const unsigned char *keys) {
    const unsigned codes[] = {KEY_ENTER, KEY_ESC, KEY_TAB, KEY_BACKSPACE,
                              KEY_PAGEUP, KEY_PAGEDOWN, RM_SLEEP_KEY};
    unsigned mask = 0;
    for (unsigned i = 0; i < sizeof(codes) / sizeof(*codes); i++)
        mask |= (unsigned)rm_key_down(keys, codes[i]) << i;
    return mask;
}
static int rm_sleep_keys(const unsigned char *keys) {
    return rm_key_down(keys, RM_SLEEP_KEY);
}
static int rm_sleep_tick(RmSleepHold *hold, const unsigned char *keys, uint64_t now) {
    if (!rm_sleep_keys(keys)) {
        hold->armed = 1;
        hold->pending = 0;
        return 0;
    }
    if (!hold->armed) return 0;
    if (!hold->pending || now < hold->since) { hold->since = now; hold->pending = 1; }
    if (now - hold->since < RM_SLEEP_HOLD_MS) return 0;
    hold->armed = hold->pending = 0;
    return 1;
}
#endif
