#include "micro.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 6) {
        fprintf(stderr,
                "usage: preview ROOT ROMS STATE OUTPUT THEME [dark] [view] [ru] [battery_root]\n");
        return 2;
    }
    RmApp *a = calloc(1, sizeof(*a));
    uint32_t *pixels = malloc(RM_PIXELS * 4);
    if (!a || !pixels || !rm_init(a, argv[1], argv[2], argv[3])) {
        fprintf(stderr, "Cannot initialize resources\n");
        return 1;
    }
    a->cfg.theme = (unsigned)atoi(argv[5]) % RM_THEMES;
    a->cfg.dark = argc > 6 ? (unsigned)atoi(argv[6]) % 2 : 0;
    a->cfg.language = argc > 8 ? (unsigned)atoi(argv[8]) % 2 : 0;
    if (argc > 9) {
        RmBattery b = rm_battery_read(argv[9]);
        a->status_battery = b.percent;
        a->status_battery_estimated = b.estimated;
        a->status_charging = rm_power_icon(argv[9], argc > 10 ? argv[10] : "/sys/class/udc", 0);
    }
    const char *view = argc > 7 ? argv[7] : "library";
    if (!strcmp(view, "settings")) {
        a->tab = RM_SETTINGS;
        a->view = RM_OPTIONS;
    } else if (!strcmp(view, "settings-icons")) {
        a->view = RM_OPTIONS;
        a->tab = RM_SETTINGS;
    } else if (!strcmp(view, "settings2")) {
        a->view = RM_OPTIONS;
        a->tab = RM_SETTINGS;
        a->selection = 6;
    } else if (!strcmp(view, "themes")) {
        a->tab = RM_SETTINGS;
        a->view = RM_THEME_PICK;
    } else if (!strcmp(view, "ports") || !strcmp(view, "ports2") || !strcmp(view, "list")) {
        a->group = RM_PORTS;
        if (!strcmp(view, "list")) a->cfg.list_mask |= 1u << RM_PORTS;
        rm_filter(a);
        if (!strcmp(view, "ports2") && a->visible > 6) a->selection = 6;
    } else if (!strcmp(view, "games") || !strcmp(view, "games-list")) {
        for (int i = 0; i < RM_SYSTEMS; i++)
            if (a->groups[i]) {
                a->group = i;
                break;
            }
        rm_filter(a);
        if (!strcmp(view, "games-list") && a->group >= 0) a->cfg.list_mask |= 1u << a->group;
    }
    if (!strcmp(view, "icons") || !strcmp(view, "settings-icons"))
        rm_render_gallery(a, pixels, !strcmp(view, "settings-icons"));
    else if (!strcmp(view, "background")) {
        rm_prepare_background(a);
        memcpy(pixels, a->background, RM_PIXELS * 4);
    } else if (!strcmp(view, "splash"))
        rm_render_power(a, pixels, 2, 0);
    else if (!strcmp(view, "boot") || !strcmp(view, "shutdown"))
        rm_render_power(a, pixels, !strcmp(view, "shutdown"), 220);
    else
        rm_render(a, pixels);
    int ok = !strcmp(view, "splash") ? rm_bmp8(argv[4], pixels) : rm_bmp(argv[4], pixels);
    printf("games=%u skipped=%u scan_errors=%u font_bytes=%u\n", a->count, a->skipped,
           a->scan_errors, a->fonts[0].count * 18 * 20 * 3);
    rm_destroy(a);
    free(a);
    free(pixels);
    return ok ? 0 : 1;
}
