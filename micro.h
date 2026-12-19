#ifndef RUMO_MICRO_H
#define RUMO_MICRO_H
#include <stdint.h>
#include <stddef.h>

#define RM_W 320
#define RM_H 240
#define RM_PIXELS (RM_W * RM_H)
#define RM_MAX_GAMES 2048
#define RM_MAX_ITEMS 32
#define RM_SYSTEMS 8
#define RM_PORTS RM_SYSTEMS
#define RM_GROUPS (RM_SYSTEMS + 1)
#define RM_MAX_PORTS 64
#define RM_VERSION "0.2.16"
#define RM_ICON_W 48
#define RM_ICON_H 36

enum { RM_LUMA, RM_CHICAGO, RM_NITRO, RM_AERO, RM_THEMES };
enum { RM_GAMES, RM_FAVORITES, RM_RECENT, RM_SETTINGS, RM_TABS };
enum {
    RM_ICON_THEME = RM_SYSTEMS,
    RM_ICON_DARK,
    RM_ICON_ACCENT,
    RM_ICON_WALLPAPER,
    RM_ICON_SOUNDS,
    RM_ICON_ANIMATION,
    RM_ICON_LANGUAGE,
    RM_ICON_RESCAN,
    RM_ICON_INPUT,
    RM_ICON_CONTROLS,
    RM_ICON_POWER_SETTING,
    RM_ICON_EXIT_SETTING,
    RM_ICON_GAMES,
    RM_ICON_FAVORITE,
    RM_ICON_RECENT,
    RM_ICON_SETTINGS,
    RM_ICON_GAME,
    RM_ICON_SLEEP,
    RM_ICON_POWER,
    RM_ICON_EXIT,
    RM_ICON_INFO,
    RM_ICON_CHECK,
    RM_ICON_CANCEL,
    RM_ICON_COUNT
};
enum {
    RM_UP,
    RM_DOWN,
    RM_LEFT,
    RM_RIGHT,
    RM_A,
    RM_B,
    RM_X,
    RM_Y,
    RM_L,
    RM_R,
    RM_START,
    RM_SELECT,
    RM_HOME
};
enum {
    RM_MOVE,
    RM_CONFIRM,
    RM_BACK,
    RM_PAGE,
    RM_FOLDER,
    RM_ERROR,
    RM_BOOT,
    RM_SHUTDOWN,
    RM_SLEEP,
    RM_WAKE,
    RM_SOUNDS
};
enum { RM_NONE, RM_LAUNCH, RM_EXIT, RM_POWER, RM_SUSPEND };
enum {
    RM_LIBRARY,
    RM_OPTIONS,
    RM_THEME_PICK,
    RM_WALLPAPERS,
    RM_POWER_MENU,
    RM_INFO,
    RM_INPUT,
    RM_POWER_CONFIRM
};

typedef struct {
    uint32_t code;
    uint16_t advance;
} RmGlyph;
typedef struct {
    unsigned count, width, height;
    RmGlyph *glyphs;
    unsigned char *pixels;
} RmFont;
typedef struct {
    char name[32];
    unsigned style, duration;
    uint32_t accent;
} RmTheme;
#include "battery.h"

typedef struct {
    char path[RM_MAX_PATH], title[256];
    uint32_t id;
    unsigned char system, favorite;
    uint64_t played;
} RmGame;
typedef struct {
    char title[256], executable[RM_MAX_PATH], workdir[RM_MAX_PATH];
    char description[192], controls[192];
} RmPort;
typedef struct {
    unsigned theme, dark, accent, sound, animation, language, list_mask;
    char backgrounds[RM_THEMES][RM_MAX_PATH];
} RmConfig;
typedef struct {
    char root[RM_MAX_PATH], roms[RM_MAX_PATH], state[RM_MAX_PATH];
    RmConfig cfg;
    RmTheme themes[RM_THEMES];
    RmFont fonts[3];
    RmGame *games;
    unsigned count, skipped, scan_errors;
    int tab, view, selection, group, groups[RM_GROUPS], group_count;
    unsigned indices[RM_MAX_GAMES], visible;
    unsigned title_page, title_pages;
    char item_paths[RM_MAX_ITEMS][RM_MAX_PATH];
    unsigned item_count;
    char message[192], input[80], input_held[80];
    unsigned message_ticks;
    int action, sound_event, dirty, status_battery;
    int status_battery_estimated, status_charging;
    uint32_t *background;
    int background_theme, background_dark;
    uint32_t background_accent;
    char background_path[RM_MAX_PATH];
    unsigned char *icons;
    int icons_theme;
} RmApp;

extern const char *rm_theme_ids[RM_THEMES], *rm_system_ids[RM_SYSTEMS], *rm_sound_ids[RM_SOUNDS];
int rm_join(char *out, size_t cap, const char *base, const char *name);
int rm_init(RmApp *app, const char *root, const char *roms, const char *state);
void rm_load_config(RmApp *app);
void rm_destroy(RmApp *app);
int rm_scan(RmApp *app);
void rm_scan_ports(RmApp *app);
int rm_port_read(const char *manifest, RmPort *port);
int rm_port_icon_path(const RmApp *app, const RmGame *game, char *path, size_t cap);
void rm_filter(RmApp *app);
void rm_key(RmApp *app, int key);
int rm_save(RmApp *app);
void rm_notice(RmApp *app, const char *ru, const char *en);
const char *rm_text(const RmApp *app, const char *ru, const char *en);
const char *rm_item_title(RmApp *app, unsigned index, char *buffer, size_t cap);
unsigned rm_items(const RmApp *app);
int rm_list_mode(const RmApp *app);
int rm_item_system(const RmApp *app, unsigned index);
int rm_load_theme(RmApp *app, unsigned index);
int rm_prepare_background(RmApp *app);
void rm_render(RmApp *app, uint32_t *frame);
void rm_render_power(RmApp *app, uint32_t *frame, int shutdown, unsigned progress);
void rm_render_gallery(RmApp *app, uint32_t *frame, int settings);
void rm_transition(unsigned theme, const uint32_t *old, const uint32_t *next, uint32_t *out,
                   unsigned progress);
int rm_bmp(const char *path, const uint32_t *pixels);
int rm_bmp8(const char *path, const uint32_t *pixels);
int rm_boot_frame(const char *path, uint32_t *pixels);
int rm_profile(const RmApp *app, const RmGame *game, char *executable, size_t cap, char *workdir,
               size_t workcap);
int rm_load_fonts(RmApp *app);
uint32_t rm_hash(const char *s);
void rm_label(RmApp *a, uint32_t *p, int x, int y, int align, unsigned size,
              uint32_t color, const char *s);
#define RM_BATTERY_BANNER_ROWS 42
void rm_render_battery_banner(RmApp *app, uint32_t *pixels, RmBattery battery);
#endif

