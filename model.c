#define _POSIX_C_SOURCE 200809L
#include "micro.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#else
#include <unistd.h>
#include <fcntl.h>
#endif

const char *rm_theme_ids[] = {"luma", "chicago", "nitro", "aero"};
const char *rm_system_ids[] = {"GB", "GBC", "NES", "SMS", "GG", "MD", "GBA", "SNES"};
const char *rm_sound_ids[] = {"move",  "confirm", "back",     "page",  "folder",
                              "error", "boot",    "shutdown", "sleep", "wake"};
static const char *system_names[] = {"Game Boy",         "Game Boy Color", "Nintendo",
                                     "Master System",    "Game Gear",      "Mega Drive",
                                     "Game Boy Advance", "Super Nintendo", "Games & ports"};
static void copy(char *out, size_t cap, const char *s) {
    if (cap)
        snprintf(out, cap, "%s", s);
}
uint32_t rm_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}
int rm_join(char *out, size_t cap, const char *base, const char *name) {
    int n = snprintf(out, cap, "%s/%s", base, name);
    return n >= 0 && (size_t)n < cap;
}
const char *rm_text(const RmApp *a, const char *ru, const char *en) {
    return a->cfg.language ? ru : en;
}
void rm_notice(RmApp *a, const char *ru, const char *en) {
    copy(a->message, sizeof(a->message), rm_text(a, ru, en));
    a->message_ticks = 80;
    a->dirty = 1;
}
static char *trim(char *s) {
    while (isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = 0;
    return s;
}
static int clean_path(const char *s) {
    return s && strlen(s) < RM_MAX_PATH && !strchr(s, '\n') && !strchr(s, '\r');
}
static int decimal(const char *s, unsigned max, unsigned *value) {
    char *end;
    errno = 0;
    unsigned long n = strtoul(s, &end, 10);
    if (errno || !*s || *end || n > max)
        return 0;
    *value = (unsigned)n;
    return 1;
}
static int equal(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++))
            return 0;
    }
    return !*a && !*b;
}
static int system_dir(const char *name) {
    for (int i = 0; i < RM_SYSTEMS; i++)
        if (equal(name, rm_system_ids[i]))
            return i;
    if (equal(name, "genesis") || equal(name, "megadrive"))
        return 5;
    if (equal(name, "sfc"))
        return 7;
    if (equal(name, "fc"))
        return 2;
    return -1;
}
static int system_file(const char *name, int parent) {
    const char *ext = strrchr(name, '.');
    if (!ext)
        return -1;
    const char *ends[] = {".gb", ".gbc", ".nes", ".sms", ".gg", ".md", ".gba", ".sfc"};
    for (int i = 0; i < RM_SYSTEMS; i++)
        if (equal(ext, ends[i]))
            return i;
    if (equal(ext, ".smc"))
        return 7;
    if (equal(ext, ".gen"))
        return 5;
    if (parent >= 0 && (equal(ext, ".zip") || equal(ext, ".bin")))
        return parent;
    return -1;
}
static int regular(const char *path, int directory) {
    struct stat st;
    if (stat(path, &st))
        return 0;
    return directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}
static void walk(RmApp *a, const char *path, unsigned depth, int parent) {
    if (depth > 8)
        return;
    DIR *dir = opendir(path);
    if (!dir) {
        a->scan_errors++;
        return;
    }
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.')
            continue;
        char full[RM_MAX_PATH];
        if (!clean_path(e->d_name) || !rm_join(full, sizeof(full), path, e->d_name)) {
            a->skipped++;
            continue;
        }
        struct stat st;
#ifdef _WIN32
        if (stat(full, &st))
            continue;
#else
        if (lstat(full, &st) || S_ISLNK(st.st_mode))
            continue;
#endif
        if (S_ISDIR(st.st_mode)) {
            int next = system_dir(e->d_name);
            walk(a, full, depth + 1, next >= 0 ? next : parent);
            continue;
        }
        int system = system_file(e->d_name, parent);
        if (!S_ISREG(st.st_mode) || system < 0)
            continue;
        if (a->count >= RM_MAX_GAMES) {
            a->skipped++;
            continue;
        }
        RmGame *g = &a->games[a->count++];
        memset(g, 0, sizeof(*g));
        copy(g->path, sizeof(g->path), full);
        copy(g->title, sizeof(g->title), e->d_name);
        char *dot = strrchr(g->title, '.');
        if (dot)
            *dot = 0;
        g->system = (unsigned char)system;
        g->id = rm_hash(full);
    }
    closedir(dir);
}
static int game_order(const void *left, const void *right) {
    const RmGame *a = left, *b = right;
    int d = (int)a->system - b->system;
    return d ? d : strcmp(a->title, b->title);
}
static void restore_library(RmApp *a) {
    char path[RM_MAX_PATH], line[256];
    if (!rm_join(path, sizeof(path), a->state, "library.tsv"))
        return;
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    unsigned lines = 0;
    while (lines++ < RM_MAX_GAMES && fgets(line, sizeof(line), f)) {
        unsigned id, fav;
        unsigned long long played;
        char tail;
        if (sscanf(line, "%x\t%u\t%llu %c", &id, &fav, &played, &tail) != 3 || fav > 1)
            continue;
        for (unsigned i = 0; i < a->count; i++)
            if (a->games[i].id == id) {
                a->games[i].favorite = (unsigned char)fav;
                a->games[i].played = played;
                break;
            }
    }
    fclose(f);
}
int rm_scan(RmApp *a) {
    a->count = a->skipped = a->scan_errors = 0;
    walk(a, a->roms, 0, -1);
    rm_scan_ports(a);
    qsort(a->games, a->count, sizeof(RmGame), game_order);
    restore_library(a);
    a->group_count = 0;
    for (int s = 0; s < RM_GROUPS; s++) {
        a->groups[s] = 0;
        for (unsigned i = 0; i < a->count; i++)
            if (a->games[i].system == s)
                a->groups[s]++;
        if (a->groups[s])
            a->group_count++;
    }
    rm_filter(a);
    a->dirty = 1;
    return a->scan_errors == 0;
}
void rm_filter(RmApp *a) {
    a->visible = 0;
    for (unsigned i = 0; i < a->count; i++) {
        RmGame *g = &a->games[i];
        if (a->tab == RM_FAVORITES && !g->favorite)
            continue;
        if (a->tab == RM_RECENT && !g->played)
            continue;
        if (a->tab == RM_GAMES && a->group >= 0 && g->system != a->group)
            continue;
        a->indices[a->visible++] = i;
    }
    if (a->tab == RM_RECENT)
        for (unsigned i = 1; i < a->visible; i++) {
            unsigned key = a->indices[i], j = i;
            while (j && a->games[a->indices[j - 1]].played < a->games[key].played) {
                a->indices[j] = a->indices[j - 1];
                j--;
            }
            a->indices[j] = key;
        }
    if (a->selection < 0 || (unsigned)a->selection >= rm_items(a))
        a->selection = 0;
}
static FILE *write_temp(const char *path) {
#ifdef _WIN32
    return fopen(path, "wb");
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f)
        close(fd);
    return f;
#endif
}
static int atomic_finish(FILE *f, const char *temp, const char *path) {
    int ok = !ferror(f) && fflush(f) == 0;
#ifndef _WIN32
    if (ok)
        ok = fsync(fileno(f)) == 0;
#endif
    if (fclose(f))
        ok = 0;
    if (!ok)
        return 0;
#ifdef _WIN32
    return MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (rename(temp, path))
        return 0;
    char parent[RM_MAX_PATH];
    copy(parent, sizeof(parent), path);
    char *end = strrchr(parent, '/');
    if (end) {
        *end = 0;
        int d = open(parent, O_RDONLY | O_DIRECTORY);
        if (d >= 0) {
            fsync(d);
            close(d);
        }
    }
    return 1;
#endif
}
int rm_save(RmApp *a) {
    char path[RM_MAX_PATH], temp[RM_MAX_PATH];
    if (!regular(a->state, 1) && mkdir(a->state, 0755))
        return 0;
    if (!rm_join(path, sizeof(path), a->state, "settings.ini") ||
        !rm_join(temp, sizeof(temp), a->state, "settings.ini.new"))
        return 0;
    FILE *f = write_temp(temp);
    if (!f)
        return 0;
    fprintf(f, "theme=%u\ndark=%u\naccent=%u\nsound=%u\nanimation=%u\nlanguage=%u\n", a->cfg.theme,
            a->cfg.dark, a->cfg.accent, a->cfg.sound, a->cfg.animation, a->cfg.language);
    fprintf(f, "list_mask=%u\n", a->cfg.list_mask);
    for (int i = 0; i < RM_THEMES; i++)
        fprintf(f, "background.%s=%s\n", rm_theme_ids[i], a->cfg.backgrounds[i]);
    if (!atomic_finish(f, temp, path))
        return 0;
    if (!rm_join(path, sizeof(path), a->state, "library.tsv") ||
        !rm_join(temp, sizeof(temp), a->state, "library.tsv.new"))
        return 0;
    f = write_temp(temp);
    if (!f)
        return 0;
    for (unsigned i = 0; i < a->count; i++) {
        RmGame *g = &a->games[i];
        if (g->favorite || g->played)
            fprintf(f, "%08x\t%u\t%llu\n", g->id, g->favorite, (unsigned long long)g->played);
    }
    return atomic_finish(f, temp, path);
}
void rm_load_config(RmApp *a) {
    char path[RM_MAX_PATH], line[1024];
    if (!rm_join(path, sizeof(path), a->state, "settings.ini"))
        return;
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    unsigned lines = 0;
    while (lines++ < 128 && fgets(line, sizeof(line), f)) {
        char *key = trim(line), *value = strchr(key, '=');
        if (!value)
            continue;
        *value++ = 0;
        value = trim(value);
        unsigned n;
        if (!strcmp(key, "theme") && decimal(value, 3, &n))
            a->cfg.theme = n;
        else if (!strcmp(key, "dark") && decimal(value, 1, &n))
            a->cfg.dark = n;
        else if (!strcmp(key, "accent") && decimal(value, 5, &n))
            a->cfg.accent = n;
        else if (!strcmp(key, "sound") && decimal(value, 1, &n))
            a->cfg.sound = n;
        else if (!strcmp(key, "animation") && decimal(value, 1, &n))
            a->cfg.animation = n;
        else if (!strcmp(key, "language") && decimal(value, 1, &n))
            a->cfg.language = n;
        else if (!strcmp(key, "list_mask") && decimal(value, (1u << (RM_GROUPS + 2)) - 1, &n))
            a->cfg.list_mask = n;
        else
            for (int i = 0; i < RM_THEMES; i++) {
                char wanted[48];
                snprintf(wanted, sizeof(wanted), "background.%s", rm_theme_ids[i]);
                if (!strcmp(key, wanted) && clean_path(value))
                    copy(a->cfg.backgrounds[i], RM_MAX_PATH, value);
            }
    }
    fclose(f);
}
int rm_load_theme(RmApp *a, unsigned index) {
    static const uint32_t accents[] = {0x00aeba, 0x008080, 0x647b87, 0x228dd0};
    static const unsigned durations[] = {160, 100, 120, 200};
    RmTheme *t = &a->themes[index];
    memset(t, 0, sizeof(*t));
    copy(t->name, sizeof(t->name), rm_theme_ids[index]);
    t->style = index;
    t->accent = accents[index];
    t->duration = durations[index];
    char sub[96], path[RM_MAX_PATH], line[256];
    snprintf(sub, sizeof(sub), "themes/%s/theme.ini", rm_theme_ids[index]);
    if (!rm_join(path, sizeof(path), a->root, sub))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return index == 0;
    unsigned lines = 0;
    while (lines++ < 64 && fgets(line, sizeof(line), f)) {
        char *key = trim(line), *value = strchr(key, '=');
        if (!value || *key == '#' || *key == ';')
            continue;
        *value++ = 0;
        value = trim(value);
        unsigned n;
        if (!strcmp(key, "name") && strlen(value) < 32)
            copy(t->name, sizeof(t->name), value);
        else if (!strcmp(key, "accent")) {
            char *end;
            unsigned long c = strtoul(value, &end, 16);
            if (strlen(value) == 6 && !*end)
                t->accent = (uint32_t)c;
        } else if (!strcmp(key, "duration_ms") && decimal(value, 240, &n) && n >= 60)
            t->duration = n;
    }
    fclose(f);
    return 1;
}
int rm_init(RmApp *a, const char *root, const char *roms, const char *state) {
    memset(a, 0, sizeof(*a));
    if (!clean_path(root) || !clean_path(roms) || !clean_path(state))
        return 0;
    copy(a->root, sizeof(a->root), root);
    copy(a->roms, sizeof(a->roms), roms);
    copy(a->state, sizeof(a->state), state);
    a->cfg.sound = a->cfg.animation = 1;
    a->group = -1;
    a->status_battery = -1;
    a->background_theme = -1;
    a->icons_theme = -1;
    a->sound_event = -1;
    a->games = calloc(RM_MAX_GAMES, sizeof(RmGame));
    a->background = calloc(RM_PIXELS, sizeof(uint32_t));
    if (!a->games || !a->background) {
        rm_destroy(a);
        return 0;
    }
    rm_load_config(a);
    for (int i = 0; i < RM_THEMES; i++)
        rm_load_theme(a, i);
    if (!rm_load_fonts(a)) {
        rm_destroy(a);
        return 0;
    }
    rm_scan(a);
    return 1;
}
void rm_destroy(RmApp *a) {
    free(a->games);
    free(a->background);
    free(a->icons);
    a->icons = NULL;
    for (int i = 0; i < 3; i++) {
        free(a->fonts[i].glyphs);
        free(a->fonts[i].pixels);
        memset(&a->fonts[i], 0, sizeof(a->fonts[i]));
    }
    a->games = NULL;
    a->background = NULL;
}
unsigned rm_items(const RmApp *a) {
    switch (a->view) {
    case RM_OPTIONS:
        return 12;
    case RM_THEME_PICK:
        return RM_THEMES;
    case RM_WALLPAPERS:
        return a->item_count + 1;
    case RM_POWER_MENU:
        return 2;
    case RM_POWER_CONFIRM:
        return 2;
    case RM_INFO:
    case RM_INPUT:
        return 1;
    default:
        return a->tab == RM_GAMES && a->group < 0 ? (unsigned)a->group_count : a->visible;
    }
}
static int list_bit(const RmApp *a) {
    if (a->view != RM_LIBRARY || a->tab == RM_SETTINGS)
        return -1;
    if (a->tab == RM_GAMES)
        return a->group >= 0 && a->group < RM_GROUPS ? a->group : -1;
    return a->tab == RM_FAVORITES ? RM_GROUPS : RM_GROUPS + 1;
}
int rm_list_mode(const RmApp *a) {
    int bit = list_bit(a);
    return bit >= 0 && (a->cfg.list_mask & (1u << bit));
}
static int group_at(const RmApp *a, unsigned index) {
    for (int i = 0; i < RM_GROUPS; i++)
        if (a->groups[i] && index-- == 0)
            return i;
    return -1;
}
int rm_item_system(const RmApp *a, unsigned index) {
    if (a->view != RM_LIBRARY)
        return -1;
    if (a->tab == RM_GAMES && a->group < 0)
        return group_at(a, index);
    return index < a->visible ? a->games[a->indices[index]].system : -1;
}
const char *rm_item_title(RmApp *a, unsigned index, char *buffer, size_t cap) {
    if (a->view == RM_THEME_PICK)
        return a->themes[index % RM_THEMES].name;
    if (a->view == RM_POWER_CONFIRM)
        return index ? rm_text(a, "Да, выключить", "Yes, power off")
                     : rm_text(a, "Отмена", "Cancel");
    if (a->view == RM_WALLPAPERS) {
        if (!index)
            return rm_text(a, "Стандартный фон", "Default background");
        const char *n = strrchr(a->item_paths[index - 1], '/');
        return n ? n + 1 : a->item_paths[index - 1];
    }
    if (a->view == RM_POWER_MENU) {
        const char *ru[] = {"Пауза и экран", "Выключить"},
                   *en[] = {"Pause and screen off", "Power off"};
        return rm_text(a, ru[index % 2], en[index % 2]);
    }
    if (a->view == RM_OPTIONS) {
        const char *ru[] = {
            "Тема", "Тёмный вариант", "Основной цвет",   "Фон",           "Звуки",   "Анимации",
            "Язык", "Обновить игры",  "Проверка кнопок", "Об управлении", "Питание", "Перезапуск меню"};
        const char *en[] = {"Theme",      "Dark variant", "Accent color", "Wallpaper",
                            "Sounds",     "Animations",   "Language",     "Rescan games",
                            "Input test", "Controls",     "Power",        "Restart menu"};
        const char *label = rm_text(a, ru[index % 12], en[index % 12]);
        const char *value = "";
        if (index == 0)
            value = a->themes[a->cfg.theme].name;
        else if (index == 1)
            value = rm_text(a, a->cfg.dark ? "вкл." : "выкл.", a->cfg.dark ? "on" : "off");
        else if (index == 4)
            value = rm_text(a, a->cfg.sound ? "вкл." : "выкл.", a->cfg.sound ? "on" : "off");
        else if (index == 5)
            value =
                rm_text(a, a->cfg.animation ? "вкл." : "выкл.", a->cfg.animation ? "on" : "off");
        else if (index == 6)
            value = a->cfg.language ? "Русский" : "English";
        snprintf(buffer, cap, "%s%s%s", label, *value ? ": " : "", value);
        return buffer;
    }
    if (a->tab == RM_GAMES && a->group < 0) {
        int s = group_at(a, index);
        if (s < 0)
            return "";
        snprintf(buffer, cap, "%s (%d)", s == RM_PORTS ? rm_text(a, "Игры и порты", "Games & ports") : system_names[s], a->groups[s]);
        return buffer;
    }
    return index < a->visible ? a->games[a->indices[index]].title : "";
}
static void backgrounds(RmApp *a) {
    char path[RM_MAX_PATH];
    a->item_count = 0;
    if (!rm_join(path, sizeof(path), a->root, "wallpapers"))
        return;
    DIR *d = opendir(path);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) && a->item_count < RM_MAX_ITEMS) {
        if (e->d_name[0] == '.' || !clean_path(e->d_name))
            continue;
        char full[RM_MAX_PATH];
        const char *ext = strrchr(e->d_name, '.');
        if (!ext || (!equal(ext, ".png") && !equal(ext, ".jpg") && !equal(ext, ".jpeg") &&
                     !equal(ext, ".bmp")))
            continue;
        if (rm_join(full, sizeof(full), path, e->d_name) && regular(full, 0))
            copy(a->item_paths[a->item_count++], RM_MAX_PATH, full);
    }
    closedir(d);
}
static void changed(RmApp *a) {
    a->background_theme = -1;
    if (!rm_save(a))
        rm_notice(a, "Не удалось сохранить настройки", "Could not save settings");
}
void rm_key(RmApp *a, int key) {
    a->title_page = 0;
    unsigned count = rm_items(a);
    a->sound_event = RM_MOVE;
    a->dirty = 1;
    if (a->view == RM_INPUT) {
        snprintf(a->input, sizeof(a->input), "KEY %d", key);
        if (key != RM_B && key != RM_HOME)
            return;
    }
    if (key == RM_L || key == RM_R) {
        a->tab = (a->tab + (key == RM_R ? 1 : RM_TABS - 1)) % RM_TABS;
        a->view = a->tab == RM_SETTINGS ? RM_OPTIONS : RM_LIBRARY;
        a->group = -1;
        a->selection = 0;
        rm_filter(a);
        a->sound_event = RM_PAGE;
        return;
    }
    if (key == RM_HOME) {
        a->view = RM_POWER_MENU;
        a->selection = 0;
        a->sound_event = RM_FOLDER;
        return;
    }
    if (key == RM_START) {
        a->tab = RM_SETTINGS;
        a->view = RM_OPTIONS;
        a->selection = 0;
        return;
    }
    if (key == RM_SELECT && list_bit(a) >= 0) {
        a->cfg.list_mask ^= 1u << list_bit(a);
        changed(a);
        a->sound_event = RM_PAGE;
        return;
    }
    if (key == RM_B) {
        a->sound_event = RM_BACK;
        if (a->view != RM_LIBRARY && a->view != RM_OPTIONS) {
            a->view = a->tab == RM_SETTINGS ? RM_OPTIONS : RM_LIBRARY;
            a->selection = 0;
        } else if (a->group >= 0) {
            a->group = -1;
            a->selection = 0;
            rm_filter(a);
        } else if (a->tab != RM_GAMES) {
            a->tab = RM_GAMES;
            a->view = RM_LIBRARY;
            a->selection = 0;
            rm_filter(a);
        } else {
            a->view = RM_POWER_MENU;
            a->selection = 0;
        }
        return;
    }
    if (!count)
        return;
    if (key >= RM_UP && key <= RM_RIGHT) {
        int columns = a->cfg.theme == RM_NITRO ? 2 : 3;
        int delta = rm_list_mode(a)
            ? (key == RM_LEFT ? -3 : key == RM_RIGHT ? 3 : key == RM_UP ? -1 : 1)
            : (key == RM_LEFT ? -1 : key == RM_RIGHT ? 1 : key == RM_UP ? -columns : columns);
        int next = a->selection + delta;
        if (next < 0)
            next = (int)count - 1;
        if ((unsigned)next >= count)
            next = 0;
        a->selection = next;
        return;
    }
    if ((key == RM_X || key == RM_Y) && a->view == RM_LIBRARY &&
        !(a->tab == RM_GAMES && a->group < 0)) {
        RmGame *g = &a->games[a->indices[a->selection]];
        if (key == RM_X) {
            g->favorite = !g->favorite;
            changed(a);
            rm_filter(a);
            a->sound_event = RM_CONFIRM;
        } else {
            RmPort port;
            if (g->system == RM_PORTS && rm_port_read(g->path, &port))
                snprintf(a->message, sizeof(a->message), "%s · %s", g->title,
                         *port.controls ? port.controls : port.description);
            else
                snprintf(a->message, sizeof(a->message), "%s · %s", g->title, system_names[g->system]);
            a->message_ticks = 120;
        }
        return;
    }
    if (key != RM_A)
        return;
    a->sound_event = RM_CONFIRM;
    if (a->view == RM_INFO || a->view == RM_INPUT) {
        a->view = RM_OPTIONS;
        a->selection = 0;
        return;
    }
    if (a->view == RM_THEME_PICK) {
        a->cfg.theme = (unsigned)a->selection;
        a->view = RM_OPTIONS;
        a->selection = 0;
        changed(a);
        return;
    }
    if (a->view == RM_WALLPAPERS) {
        copy(a->cfg.backgrounds[a->cfg.theme], RM_MAX_PATH,
             a->selection ? a->item_paths[a->selection - 1] : "");
        a->view = RM_OPTIONS;
        a->selection = 3;
        changed(a);
        return;
    }
    if (a->view == RM_POWER_CONFIRM) {
        if (a->selection)
            a->action = RM_POWER;
        else {
            a->view = RM_POWER_MENU;
            a->selection = 0;
        }
        return;
    }
    if (a->view == RM_POWER_MENU) {
        if (a->selection == 1) {
            a->view = RM_POWER_CONFIRM;
            a->selection = 0;
        } else
            a->action = a->selection == 0 ? RM_SUSPEND : RM_EXIT;
        return;
    }
    if (a->view == RM_OPTIONS) {
        switch (a->selection) {
        case 0:
            a->view = RM_THEME_PICK;
            a->selection = (int)a->cfg.theme;
            break;
        case 1:
            if (a->cfg.theme == RM_LUMA || a->cfg.theme == RM_NITRO) {
                a->cfg.dark ^= 1;
                changed(a);
            } else
                rm_notice(a, "У этой темы меняется основной цвет", "This theme uses accent colors");
            break;
        case 2:
            a->cfg.accent = (a->cfg.accent + 1) % 6;
            changed(a);
            break;
        case 3:
            backgrounds(a);
            a->view = RM_WALLPAPERS;
            a->selection = 0;
            break;
        case 4:
            a->cfg.sound ^= 1;
            changed(a);
            break;
        case 5:
            a->cfg.animation ^= 1;
            changed(a);
            break;
        case 6:
            a->cfg.language ^= 1;
            changed(a);
            break;
        case 7:
            rm_scan(a);
            rm_notice(a, "Библиотека обновлена", "Library refreshed");
            break;
        case 8:
            a->view = RM_INPUT;
            a->selection = 0;
            break;
        case 9:
            a->view = RM_INFO;
            a->selection = 0;
            break;
        case 10:
            a->view = RM_POWER_MENU;
            a->selection = 0;
            break;
        case 11:
            a->action = RM_EXIT;
            break;
        }
        return;
    }
    if (a->tab == RM_GAMES && a->group < 0) {
        a->group = group_at(a, (unsigned)a->selection);
        a->selection = 0;
        rm_filter(a);
        a->sound_event = RM_FOLDER;
        return;
    }
    a->action = RM_LAUNCH;
}
int rm_profile(const RmApp *a, const RmGame *g, char *exe, size_t cap, char *work, size_t workcap) {
    if (g->system == RM_PORTS) {
        RmPort port;
        if (!rm_port_read(g->path, &port) || strlen(port.executable) >= cap || strlen(port.workdir) >= workcap)
            return 0;
        copy(exe, cap, port.executable);
        copy(work, workcap, port.workdir);
        return 1;
    }
    if (g->system >= RM_SYSTEMS) return 0;
    char sub[96], path[RM_MAX_PATH], line[1024], required[RM_MAX_PATH] = {0};
    snprintf(sub, sizeof(sub), "emulators/%s.ini", rm_system_ids[g->system]);
    if (!rm_join(path, sizeof(path), a->root, sub))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    exe[0] = work[0] = 0;
    unsigned lines = 0;
    while (lines++ < 32 && fgets(line, sizeof(line), f)) {
        char *key = trim(line), *v = strchr(key, '=');
        if (!v)
            continue;
        *v++ = 0;
        v = trim(v);
        if (!clean_path(v))
            continue;
        if (!strcmp(key, "executable")) {
            if (v[0] == '/')
                copy(exe, cap, v);
            else
                rm_join(exe, cap, a->root, v);
        } else if (!strcmp(key, "workdir")) {
            if (v[0] == '/')
                copy(work, workcap, v);
            else
                rm_join(work, workcap, a->root, v);
        } else if (!strcmp(key, "required_file")) {
            if (!rm_join(required, sizeof(required), a->root, v)) {
                fclose(f);
                return 0;
            }
        }
    }
    fclose(f);
    if (!*work)
        copy(work, workcap, a->root);
    return *exe && regular(exe, 0) && regular(work, 1) && (!*required || regular(required, 0));
}
