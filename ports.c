#define _POSIX_C_SOURCE 200809L
#include "micro.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

static int port_regular(const char *path, int directory) {
    struct stat s;
    return !stat(path, &s) && (directory ? S_ISDIR(s.st_mode) : S_ISREG(s.st_mode));
}
static char *port_trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
    return s;
}
static int port_relative(const char *s) {
    if (!*s || *s == '/' || strchr(s, '\\') || strchr(s, ':') || strlen(s) >= RM_MAX_PATH)
        return 0;
    for (const char *p = s; *p; p++) {
        if ((unsigned char)*p < 32) return 0;
        if ((p == s || p[-1] == '/') && p[0] == '.' && p[1] == '.' &&
            (!p[2] || p[2] == '/')) return 0;
    }
    return 1;
}
static int port_parent(const char *manifest, char *parent, size_t cap) {
    const char *slash = strrchr(manifest, '/');
    if (!slash || (size_t)(slash - manifest) >= cap) return 0;
    memcpy(parent, manifest, (size_t)(slash - manifest));
    parent[slash - manifest] = 0;
    return 1;
}
int rm_port_read(const char *manifest, RmPort *port) {
    memset(port, 0, sizeof(*port));
    struct stat st;
    if (stat(manifest, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 8192)
        return 0;
    FILE *f = fopen(manifest, "rb");
    if (!f) return 0;
    char line[1024], executable[RM_MAX_PATH] = {0}, cwd[RM_MAX_PATH] = ".";
    unsigned lines = 0;
    int version = 0, valid = 1;
    while (fgets(line, sizeof(line), f)) {
        if (++lines > 48 || (!strchr(line, '\n') && !feof(f))) { valid = 0; break; }
        char *key = port_trim(line), *value = strchr(key, '=');
        if (*key == '#' || *key == ';' || !value) continue;
        *value++ = 0;
        key = port_trim(key); value = port_trim(value);
        for (char *p = value; *p; p++) if ((unsigned char)*p < 32) valid = 0;
        if (!strcmp(key, "format")) version = !strcmp(value, "1");
        else if (!strcmp(key, "title")) {
            if (strlen(value) >= sizeof(port->title)) valid = 0;
            snprintf(port->title, sizeof(port->title), "%s", value);
        } else if (!strcmp(key, "executable")) {
            if (!port_relative(value)) valid = 0;
            snprintf(executable, sizeof(executable), "%s", value);
        } else if (!strcmp(key, "workdir")) {
            if (!port_relative(value)) valid = 0;
            snprintf(cwd, sizeof(cwd), "%s", value);
        } else if (!strcmp(key, "description"))
            snprintf(port->description, sizeof(port->description), "%s", value);
        else if (!strcmp(key, "controls"))
            snprintf(port->controls, sizeof(port->controls), "%s", value);
    }
    if (ferror(f)) valid = 0;
    fclose(f);
    char parent[RM_MAX_PATH];
    return valid && version && *port->title && *executable &&
           port_parent(manifest, parent, sizeof(parent)) &&
           rm_join(port->executable, sizeof(port->executable), parent, executable) &&
           rm_join(port->workdir, sizeof(port->workdir), parent, cwd) &&
           port_regular(port->executable, 0) && port_regular(port->workdir, 1);
}
void rm_scan_ports(RmApp *a) {
    char root[RM_MAX_PATH];
    if (!rm_join(root, sizeof(root), a->root, "ports")) return;
    DIR *dir = opendir(root);
    if (!dir) return;
    struct dirent *e;
    unsigned seen = 0;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.') continue;
        char folder[RM_MAX_PATH], manifest[RM_MAX_PATH];
        if (!rm_join(folder, sizeof(folder), root, e->d_name)) { a->skipped++; continue; }
        struct stat st;
#ifdef _WIN32
        if (stat(folder, &st)) continue;
#else
        if (lstat(folder, &st) || S_ISLNK(st.st_mode)) continue;
#endif
        if (!S_ISDIR(st.st_mode)) continue;
        if (++seen > RM_MAX_PORTS || a->count >= RM_MAX_GAMES) { a->skipped++; continue; }
        RmPort port;
        if (!rm_join(manifest, sizeof(manifest), folder, "game.ini") ||
            !rm_port_read(manifest, &port)) { a->skipped++; continue; }
        RmGame *g = &a->games[a->count++];
        memset(g, 0, sizeof(*g));
        snprintf(g->path, sizeof(g->path), "%s", manifest);
        snprintf(g->title, sizeof(g->title), "%s", port.title);
        g->system = RM_PORTS;
        g->id = rm_hash(manifest);
    }
    closedir(dir);
}
int rm_port_icon_path(const RmApp *a, const RmGame *g, char *path, size_t cap) {
    char parent[RM_MAX_PATH], sub[64];
    if (g->system != RM_PORTS || !port_parent(g->path, parent, sizeof(parent))) return 0;
    if (rm_join(path, cap, parent, "icon.png") && port_regular(path, 0)) return 1;
    snprintf(sub, sizeof(sub), "icons/%s.rmi", rm_theme_ids[a->cfg.theme]);
    return rm_join(path, cap, parent, sub) && port_regular(path, 0);
}
