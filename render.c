#include "micro.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "nitro_nav.h"
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_HDR
#define STBI_NO_LINEAR
/* The renderer is single-threaded. Avoid compiler-rt's ARMv6 TLS accessor on ARMv5. */
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 1024
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

static unsigned char *wallpaper(const char *path, int *w, int *h) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END)) {
        fclose(f);
        return NULL;
    }
    long bytes = ftell(f);
    if (bytes <= 0 || bytes > 2 * 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    unsigned char *encoded = malloc((size_t)bytes), *decoded = NULL;
    int channels;
    if (encoded && fread(encoded, 1, (size_t)bytes, f) == (size_t)bytes &&
        stbi_info_from_memory(encoded, (int)bytes, w, h, &channels) && *w > 0 && *h > 0 &&
        *w <= 640 && *h <= 640 && *w * *h <= 640 * 480)
        decoded = stbi_load_from_memory(encoded, (int)bytes, w, h, &channels, 3);
    fclose(f);
    free(encoded);
    return decoded;
}

static uint32_t mix(uint32_t a, uint32_t b, unsigned t) {
    unsigned s = 256 - t;
    return (((((a >> 16) & 255) * s + ((b >> 16) & 255) * t) >> 8) << 16) |
           ((((((a >> 8) & 255) * s + ((b >> 8) & 255) * t) >> 8)) << 8) |
           (((a & 255) * s + (b & 255) * t) >> 8);
}
static void rect(uint32_t *p, int x, int y, int w, int h, uint32_t c) {
    int x1 = x + w, y1 = y + h;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x1 > RM_W)
        x1 = RM_W;
    if (y1 > RM_H)
        y1 = RM_H;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++)
            p[j * RM_W + i] = c;
}
static void border(uint32_t *p, int x, int y, int w, int h, uint32_t c) {
    rect(p, x, y, w, 1, c);
    rect(p, x, y + h - 1, w, 1, c);
    rect(p, x, y, 1, h, c);
    rect(p, x + w - 1, y, 1, h, c);
}
static void rounded(uint32_t *p, int x, int y, int w, int h, int r, uint32_t c) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int dx = i < r ? r - i : i >= w - r ? i - (w - r - 1) : 0;
            int dy = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0;
            if (dx * dx + dy * dy <= r * r && x + i >= 0 && x + i < RM_W && y + j >= 0 &&
                y + j < RM_H)
                p[(y + j) * RM_W + x + i] = c;
        }
}
static void gradient(uint32_t *p, int x, int y, int w, int h, uint32_t a, uint32_t b) {
    for (int i = 0; i < h; i++)
        rect(p, x, y + i, w, 1, mix(a, b, (unsigned)i * 256 / (h ? h : 1)));
}
static void bevel(uint32_t *p, int x, int y, int w, int h, uint32_t face, int pressed) {
    rect(p, x, y, w, h, face);
    uint32_t top = pressed ? 0x454545 : 0xffffff, bot = pressed ? 0xffffff : 0x454545;
    rect(p, x, y, w - 1, 1, top);
    rect(p, x, y, 1, h - 1, top);
    rect(p, x + w - 1, y, 1, h, bot);
    rect(p, x, y + h - 1, w, 1, bot);
}
static unsigned read32(FILE *f) {
    unsigned char b[4];
    return fread(b, 1, 4, f) == 4
               ? (unsigned)b[0] | (unsigned)b[1] << 8 | (unsigned)b[2] << 16 | (unsigned)b[3] << 24
               : 0;
}
static uint32_t rgb565(unsigned value) {
    return ((value >> 11) * 255 / 31) << 16 | ((value >> 5 & 63) * 255 / 63) << 8 |
           (value & 31) * 255 / 31;
}
static int prepare_icons(RmApp *a) {
    if (a->icons_theme == (int)a->cfg.theme)
        return a->icons != NULL;
    free(a->icons);
    a->icons = NULL;
    a->icons_theme = (int)a->cfg.theme;
    char sub[96], path[RM_MAX_PATH], magic[4];
    snprintf(sub, sizeof(sub), "themes/%s/icons.rmi", rm_theme_ids[a->cfg.theme]);
    if (!rm_join(path, sizeof(path), a->root, sub))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "RMI1", 4);
    unsigned w = read32(f), h = read32(f), count = read32(f);
    size_t bytes = RM_ICON_W * RM_ICON_H * RM_ICON_COUNT * 3;
    if (ok && w == RM_ICON_W && h == RM_ICON_H && count == RM_ICON_COUNT) {
        a->icons = malloc(bytes);
        ok = a->icons && fread(a->icons, 1, bytes, f) == bytes && fgetc(f) == EOF;
    } else
        ok = 0;
    fclose(f);
    if (!ok) {
        free(a->icons);
        a->icons = NULL;
    }
    return ok;
}
static int icon_pixels(uint32_t *p, const unsigned char *source, int x, int y, int w, int h) {
    if (!source || w <= 0 || h <= 0)
        return 0;
    for (int j = 0; j < h; j++) {
        if (y + j < 0 || y + j >= RM_H)
            continue;
        unsigned sy = h == RM_ICON_H ? (unsigned)j : (unsigned)(2 * j + 1) * RM_ICON_H / (2 * h);
        const unsigned char *row = source + sy * RM_ICON_W * 3;
        for (int i = 0; i < w; i++) {
            if (x + i < 0 || x + i >= RM_W)
                continue;
            unsigned sx = w == RM_ICON_W ? (unsigned)i : (unsigned)(2 * i + 1) * RM_ICON_W / (2 * w);
            const unsigned char *s = row + sx * 3;
            if (s[2]) {
                unsigned at = (unsigned)((y + j) * RM_W + x + i);
                p[at] = mix(p[at], rgb565(s[0] | s[1] << 8), s[2] + 1);
            }
        }
    }
    return 1;
}
static int icon(RmApp *a, uint32_t *p, unsigned id, int x, int y, int w, int h) {
    return id < RM_ICON_COUNT && a->icons
               ? icon_pixels(p, a->icons + id * RM_ICON_W * RM_ICON_H * 3, x, y, w, h)
               : 0;
}
static int port_icon(RmApp *a, const RmGame *g, uint32_t *p, int x, int y) {
    char path[RM_MAX_PATH], magic[4];
    if (!rm_port_icon_path(a, g, path, sizeof(path))) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char pixels[RM_ICON_W * RM_ICON_H * 3];
    int ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "RMI1", 4);
    if (ok) {
        unsigned w = read32(f), h = read32(f), count = read32(f);
        ok = w == RM_ICON_W && h == RM_ICON_H && count == 1 &&
             fread(pixels, 1, sizeof(pixels), f) == sizeof(pixels) && fgetc(f) == EOF;
        fclose(f);
        return ok ? icon_pixels(p, pixels, x, y, RM_ICON_W, RM_ICON_H) : 0;
    }
    /* User PNG overrides are deliberately small; inspect before allocating. */
    if (fseek(f, 0, SEEK_END)) { fclose(f); return 0; }
    long bytes = ftell(f);
    if (bytes <= 0 || bytes > 65536 || fseek(f, 0, SEEK_SET)) { fclose(f); return 0; }
    unsigned char *encoded = malloc((size_t)bytes), *decoded = NULL;
    int w, h, channels;
    if (encoded && fread(encoded, 1, (size_t)bytes, f) == (size_t)bytes &&
        stbi_info_from_memory(encoded, (int)bytes, &w, &h, &channels) &&
        w > 0 && h > 0 && w <= 64 && h <= 64)
        decoded = stbi_load_from_memory(encoded, (int)bytes, &w, &h, &channels, 4);
    fclose(f); free(encoded);
    if (!decoded) return 0;
    memset(pixels, 0, sizeof(pixels));
    int dw = w >= h ? 32 : 32 * w / h, dh = h >= w ? 32 : 32 * h / w;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    for (int j = 0; j < dh; j++) for (int i = 0; i < dw; i++) {
        const unsigned char *c = decoded + ((j * h / dh) * w + i * w / dw) * 4;
        unsigned at = (unsigned)(((RM_ICON_H - dh) / 2 + j) * RM_ICON_W + (RM_ICON_W - dw) / 2 + i) * 3;
        unsigned color = ((unsigned)(c[0] >> 3) << 11) | ((unsigned)(c[1] >> 2) << 5) | (c[2] >> 3);
        pixels[at] = (unsigned char)color; pixels[at + 1] = (unsigned char)(color >> 8);
        pixels[at + 2] = c[3];
    }
    stbi_image_free(decoded);
    return icon_pixels(p, pixels, x, y, RM_ICON_W, RM_ICON_H);
}
static void nitro_navigation(uint32_t *p, unsigned tab, int x, int y) {
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++) {
            unsigned color = (unsigned)(nitro_nav_pixels[tab][j][i] - '0');
            if (color > 0 && color < 4)
                rect(p, x + i, y + j, 1, 1, nitro_nav_colors[tab][color]);
        }
}
static int aero_background(RmApp *a, uint32_t ac) {
    char path[RM_MAX_PATH], magic[4];
    if (!rm_join(path, sizeof(path), a->root, "themes/aero/background.rmb"))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "RMB1", 4);
    unsigned w = read32(f), h = read32(f);
    if (!ok || w != RM_W || h != RM_H) {
        fclose(f);
        return 0;
    }
    unsigned char row[RM_W * 2];
    for (int y = 0; y < RM_H; y++) {
        if (fread(row, 1, sizeof(row), f) != sizeof(row)) {
            fclose(f);
            return 0;
        }
        for (int x = 0; x < RM_W; x++) {
            uint32_t c = rgb565(row[x * 2] | row[x * 2 + 1] << 8);
            if (a->cfg.accent) {
                unsigned light =
                    ((c >> 16 & 255) * 54 + (c >> 8 & 255) * 183 + (c & 255) * 19) >> 8;
                c = mix(c, mix(0x071529, ac, light), 142);
            }
            a->background[y * RM_W + x] = c;
        }
    }
    ok = fgetc(f) == EOF;
    fclose(f);
    return ok;
}
int rm_load_fonts(RmApp *a) {
    char path[RM_MAX_PATH];
    if (!rm_join(path, sizeof(path), a->root, "font.rmf"))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    char magic[4];
    int ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "RMF1", 4);
    unsigned fonts = read32(f), count = read32(f), w = read32(f), h = read32(f);
    if (!ok || fonts != 3 || count < 96 || count > 384 || w != 18 || h != 20) {
        fclose(f);
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        RmFont *font = &a->fonts[i];
        font->count = count;
        font->width = w;
        font->height = h;
        font->glyphs = calloc(count, sizeof(RmGlyph));
        font->pixels = malloc(count * w * h);
        if (!font->glyphs || !font->pixels) {
            fclose(f);
            return 0;
        }
        unsigned previous = 0;
        for (unsigned j = 0; j < count; j++) {
            font->glyphs[j].code = read32(f);
            unsigned char bytes[2];
            if (fread(bytes, 1, 2, f) != 2) {
                fclose(f);
                return 0;
            }
            font->glyphs[j].advance = (uint16_t)(bytes[0] | bytes[1] << 8);
            if (font->glyphs[j].advance > 24 || font->glyphs[j].code <= previous) {
                fclose(f);
                return 0;
            }
            previous = font->glyphs[j].code;
        }
        if (fread(font->pixels, 1, count * w * h, f) != count * w * h) {
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    return 1;
}
static unsigned utf8(const char **text) {
    const unsigned char *s = (const unsigned char *)*text;
    unsigned c = *s++;
    if (c < 128) {
        *text = (const char *)s;
        return c;
    }
    unsigned n = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc2 ? 1 : 0;
    if (!n) {
        *text = (const char *)s;
        return '?';
    }
    c &= (1u << (6 - n)) - 1;
    for (unsigned i = 0; i < n; i++) {
        if ((*s & 0xc0) != 0x80) {
            *text = (const char *)s;
            return '?';
        }
        c = c << 6 | (*s++ & 63);
    }
    *text = (const char *)s;
    return c;
}
static unsigned glyph(const RmFont *f, unsigned code) {
    unsigned lo = 0, hi = f->count;
    while (lo < hi) {
        unsigned m = (lo + hi) / 2;
        if (f->glyphs[m].code < code)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < f->count && f->glyphs[lo].code == code ? lo : ('?' - 32);
}
static void text(RmApp *a, uint32_t *p, int x, int y, int width, unsigned size, uint32_t color,
                 const char *s) {
    const RmFont *f = &a->fonts[size];
    int end = x + width, crisp = a->cfg.theme == RM_CHICAGO || a->cfg.theme == RM_NITRO;
    while (*s) {
        unsigned g = glyph(f, utf8(&s)), advance = f->glyphs[g].advance;
        if (x + (int)advance > end)
            break;
        const unsigned char *cell = f->pixels + g * f->width * f->height;
        for (unsigned j = 0; j < f->height; j++)
            for (unsigned i = 0; i < f->width; i++) {
                int xx = x + (int)i, yy = y + (int)j;
                unsigned alpha = cell[j * f->width + i];
                if (crisp)
                    alpha = alpha > 110 ? 255 : 0;
                if (xx >= 0 && xx < end && xx < RM_W && yy >= 0 && yy < RM_H && alpha)
                    p[yy * RM_W + xx] = mix(p[yy * RM_W + xx], color, alpha + 1);
            }
        x += (int)advance;
    }
}
static int text_width(RmApp *a, unsigned size, const char *s) {
    const RmFont *f = &a->fonts[size];
    int width = 0;
    while (*s)
        width += (int)f->glyphs[glyph(f, utf8(&s))].advance;
    return width;
}
void rm_label(RmApp *a, uint32_t *p, int x, int y, int align, unsigned size,
              uint32_t color, const char *s) {
    if (align) x -= text_width(a, size, s) / (align == 1 ? 2 : 1);
    text(a, p, x, y, RM_W - x, size, color, s);
}
static void centered_text(RmApp *a, uint32_t *p, int x, int y, int width, unsigned size,
                          uint32_t color, const char *s) {
    int used = text_width(a, size, s);
    int padding = used < width ? (width - used) / 2 : 0;
    text(a, p, x + padding, y, width - padding, size, color, s);
}
void rm_render_battery_banner(RmApp *a, uint32_t *p, RmBattery battery) {
    char hint[64];
    if (battery.millivolts > 0)
        snprintf(hint, sizeof(hint), "%s  ·  %d.%02d V",
                 rm_text(a, "Подключи питание", "Connect power"),
                 battery.millivolts / 1000, battery.millivolts % 1000 / 10);
    else
        snprintf(hint, sizeof(hint), "%s", rm_text(a, "Подключи питание", "Connect power"));
    rect(p, 0, 0, RM_W, RM_BATTERY_BANNER_ROWS, 0x241a14);
    rect(p, 0, RM_BATTERY_BANNER_ROWS - 2, RM_W, 2, 0xffad60);
    centered_text(a, p, 0, 1, RM_W, 1, 0xffe2b9,
                  rm_text(a, "Низкий заряд", "Low battery"));
    centered_text(a, p, 0, 20, RM_W, 0, 0xffffff, hint);
}
static unsigned wrapped(RmApp *a, uint32_t *p, int x, int y, int width, unsigned lines,
                        unsigned size, uint32_t color, const char *s, unsigned page) {
    const char *begin = s;
    const RmFont *f = &a->fonts[size];
    unsigned row = 0;
    for (; row < 256 && *s; row++) {
        while (*s == ' ') s++;
        const char *end = s, *space = NULL;
        unsigned used = 0;
        while (*end) {
            const char *next = end;
            unsigned advance = f->glyphs[glyph(f, utf8(&next))].advance;
            if (used + advance > (unsigned)width) break;
            used += advance;
            if (*end == ' ') space = end;
            end = next;
        }
        if (*end && space && space > s) end = space;
        if (end == s) break;
        char line[256]; size_t n = (size_t)(end - s);
        if (n >= sizeof(line)) break;
        memcpy(line, s, n); line[n] = 0;
        if (row >= page * lines && row < (page + 1) * lines)
            text(a, p, x, y + (int)(row % lines) * 12, width, size, color, line);
        s = end;
    }
    unsigned pages = (row + lines - 1) / lines;
    if (page && page >= pages) return wrapped(a, p, x, y, width, lines, size, color, begin, 0);
    return pages;
}
static void centered(RmApp *a, uint32_t *p, int y, unsigned size, uint32_t color, const char *s) {
    const char *cursor = s;
    unsigned width = 0;
    while (*cursor) width += a->fonts[size].glyphs[glyph(&a->fonts[size], utf8(&cursor))].advance;
    int x = ((int)RM_W - (int)width) / 2;
    text(a, p, x < 58 ? 58 : x, y, 204, size, color, s);
}
static uint32_t accent(const RmApp *a) {
    static const uint32_t colors[] = {0, 0x218bdd, 0x37a665, 0xe28c25, 0xc66aaf, 0x8a71d0};
    return a->cfg.accent ? colors[a->cfg.accent % 6] : a->themes[a->cfg.theme].accent;
}
static int dark(const RmApp *a) {
    return a->cfg.dark && (a->cfg.theme == RM_LUMA || a->cfg.theme == RM_NITRO);
}
int rm_prepare_background(RmApp *a) {
    const char *custom = a->cfg.backgrounds[a->cfg.theme];
    uint32_t ac = accent(a);
    int isdark = dark(a);
    if (a->background_theme == (int)a->cfg.theme && a->background_dark == isdark &&
        a->background_accent == ac && !strcmp(a->background_path, custom))
        return 1;
    unsigned theme = a->cfg.theme;
    uint32_t top = 0xe9f4ee, bottom = 0xfaf8ef;
    if (isdark) {
        top = 0x050505;
        bottom = 0x111111;
    } else if (theme == RM_CHICAGO) {
        top = bottom = ac;
    } else if (theme == RM_NITRO) {
        top = 0xf5f5f5;
        bottom = 0xe8e8e8;
    } else if (theme == RM_AERO) {
        top = 0x092c68;
        bottom = 0x087599;
    }
    gradient(a->background, 0, 0, RM_W, RM_H, top, bottom);
    if (theme == RM_NITRO)
        for (int y = 25; y < RM_H; y += 3)
            rect(a->background, 0, y, RM_W, 1, isdark ? 0x1b1b1b : 0xdedede);
    if (theme == RM_AERO && !aero_background(a, ac))
        gradient(a->background, 0, 0, RM_W, RM_H, top, bottom);
    if (*custom) {
        int w, h;
        unsigned char *image = wallpaper(custom, &w, &h);
        if (image) {
            int crop_w = w, crop_h = h;
            if (w * RM_H > h * RM_W)
                crop_w = h * RM_W / RM_H;
            else
                crop_h = w * RM_H / RM_W;
            if (crop_w < 1)
                crop_w = 1;
            if (crop_h < 1)
                crop_h = 1;
            for (int y = 0; y < RM_H; y++)
                for (int x = 0; x < RM_W; x++) {
                    int sx = (w - crop_w) / 2 + x * crop_w / RM_W,
                        sy = (h - crop_h) / 2 + y * crop_h / RM_H;
                    unsigned char *v = image + (sy * w + sx) * 3;
                    a->background[y * RM_W + x] = (uint32_t)v[0] << 16 | (uint32_t)v[1] << 8 | v[2];
                }
            stbi_image_free(image);
        } else
            rm_notice(a, "Фон не прочитан: нужен PNG/JPG до 640x480, 2 МБ",
                      "Unreadable wallpaper: use up to 640x480, 2 MB");
    }
    a->background_theme = (int)theme;
    a->background_dark = isdark;
    a->background_accent = ac;
    snprintf(a->background_path, sizeof(a->background_path), "%s", custom);
    return 1;
}
static void cartridge(uint32_t *p, int x, int y, int scale, uint32_t ac, int face) {
    int w = 30 * scale, h = 32 * scale;
    rounded(p, x, y, w, h, 3 * scale, ac);
    rect(p, x + 5 * scale, y + 4 * scale, 20 * scale, 18 * scale, 0xf6f5dc);
    rect(p, x + 7 * scale, y + 27 * scale, 16 * scale, 3 * scale, 0xb4a772);
    if (face) {
        rect(p, x + 10 * scale, y + 10 * scale, 2 * scale, 4 * scale, 0x273d41);
        rect(p, x + 19 * scale, y + 10 * scale, 2 * scale, 4 * scale, 0x273d41);
        rect(p, x + 12 * scale, y + 17 * scale, 7 * scale, 2 * scale, 0x273d41);
    } else {
        rect(p, x + 9 * scale, y + 9 * scale, 12 * scale, 9 * scale, mix(ac, 0xffffff, 100));
    }
}
static void folder(uint32_t *p, int x, int y, uint32_t ac, unsigned type) {
    rect(p, x + 2, y, 15, 6, ac);
    rounded(p, x, y + 4, 38, 25, 3, mix(ac, 0xffffff, 35));
    rect(p, x + 5, y + 10, 28, 12, 0xf0f5ed);
    if (type < 2) {
        rect(p, x + 10, y + 12, 15, 5, 0x687f80);
        rect(p, x + 11, y + 20, 3, 3, ac);
    } else {
        rect(p, x + 10, y + 13, 4, 7, ac);
        rect(p, x + 8, y + 15, 8, 3, ac);
        rect(p, x + 24, y + 14, 3, 3, ac);
        rect(p, x + 28, y + 18, 3, 3, ac);
    }
}
static void panel(RmApp *a, uint32_t *p, int x, int y, int w, int h, int selected) {
    unsigned theme = a->cfg.theme;
    uint32_t ac = accent(a), face = dark(a) ? 0x202020 : 0xf3f7f4;
    int surface = selected < 0;
    selected = selected > 0;
    if (theme == RM_AERO) {
        if (selected)
            rounded(p, x - 2, y - 2, w + 4, h + 4, 10, 0xe9f9ff);
        else if (surface)
            rounded(p, x + 1, y + 2, w, h, 8, 0x183e58);
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) {
                int dx = i < 8 ? 8 - i : i >= w - 8 ? i - (w - 9) : 0;
                int dy = j < 8 ? 8 - j : j >= h - 8 ? j - (h - 9) : 0;
                int xx = x + i, yy = y + j;
                if (dx * dx + dy * dy > 64 || xx < 0 || xx >= RM_W || yy < 0 || yy >= RM_H)
                    continue;
                uint32_t base = a->background[yy * RM_W + xx];
                int edge = i < 2 || i >= w - 2 || j < 2 || j >= h - 2 || dx * dx + dy * dy > 36;
                uint32_t tint = edge ? (selected ? ac : 0xe9f9ff) : mix(ac, 0xffffff, 224);
                unsigned opacity = selected ? (edge ? 256 : j < h / 3 ? 244 : 228)
                                            : surface ? (edge ? 212 : j < h / 3 ? 214 : 162)
                                            : (edge ? 64 : j < h / 3 ? 34 : 18);
                p[yy * RM_W + xx] = mix(base, tint, opacity);
            }
    } else if (theme == RM_CHICAGO) {
        bevel(p, x, y, w, h, 0xc0c0c0, selected);
        if (selected) {
            rect(p, x + 3, y + 3, w - 6, 12, ac);
        }
    } else if (theme == RM_NITRO) {
        rect(p, x, y, w, h, face);
        border(p, x, y, w, h, selected ? ac : 0x8b9295);
        if (selected) {
            border(p, x - 2, y - 2, w + 4, h + 4, ac);
            rect(p, x - 3, y - 3, 7, 3, ac);
            rect(p, x + w - 4, y + h, 7, 3, ac);
        }
    } else {
        rounded(p, x + 1, y + 2, w, h, 9, dark(a) ? 0x080808 : 0xa8bbb8);
        rounded(p, x, y, w, h, 9, selected ? ac : 0xc5d5d3);
        rounded(p, x + 2, y + 2, w - 4, h - 4, 7, selected ? mix(ac, face, 200) : face);
        if (theme == RM_AERO || !dark(a))
            rounded(p, x + 4, y + 3, w - 8, 7, 4, selected ? mix(ac, 0xffffff, 200) : 0xffffff);
    }
}
static const char *heading(RmApp *a) {
    if (a->view == RM_POWER_CONFIRM)
        return rm_text(a, "Выключить консоль?", "Power off the console?");
    if (a->view == RM_OPTIONS)
        return rm_text(a, "Настройки", "Settings");
    if (a->view == RM_THEME_PICK)
        return rm_text(a, "Оформление", "Appearance");
    if (a->view == RM_WALLPAPERS)
        return rm_text(a, "Выбери фон", "Choose wallpaper");
    if (a->view == RM_POWER_MENU)
        return rm_text(a, "Питание", "Power");
    if (a->view == RM_INPUT)
        return rm_text(a, "Проверка кнопок", "Input test");
    if (a->view == RM_INFO)
        return rm_text(a, "Управление", "Controls");
    if (a->tab == RM_FAVORITES)
        return rm_text(a, "Избранное", "Favorites");
    if (a->tab == RM_RECENT)
        return rm_text(a, "Недавние", "Recent");
    if (a->group >= 0)
        return a->group == RM_PORTS ? rm_text(a, "Игры и порты", "Games & ports") : rm_system_ids[a->group];
    return rm_text(a, "Библиотека", "Library");
}
void rm_render(RmApp *a, uint32_t *p) {
    prepare_icons(a);
    rm_prepare_background(a);
    memcpy(p, a->background, RM_PIXELS * 4);
    uint32_t ac = accent(a), ink = dark(a) ? 0xefefef : 0x2c4148,
             sub = dark(a) ? 0xaaaaaa : 0x52686a;
    unsigned theme = a->cfg.theme;
    if (theme == RM_CHICAGO) {
        bevel(p, 4, 4, 312, 210, 0xc0c0c0, 0);
        rect(p, 7, 7, 306, 19, ac);
        text(a, p, 12, 8, 204, 1, 0xffffff, "Rumo Micro");
    } else {
        if (theme == RM_AERO) {
            for (int y = 0; y < 29; y++)
                for (int x = 0; x < RM_W; x++)
                    p[y * RM_W + x] = mix(p[y * RM_W + x], 0x061c42, 102);
            rect(p, 0, 28, RM_W, 1, 0x6199bd);
        } else
            rect(p, 0, 0, 320, 29, dark(a) ? 0x101010 : 0xf1f6f3);
        cartridge(p, 9, 5, 0, ac, 0);
        rect(p, 9, 7, 14, 14, ac);
        rect(p, 12, 10, 3, 3, 0xffffff);
        rect(p, 18, 10, 3, 3, 0xffffff);
        text(a, p, 29, 4, 190, 2, theme == RM_AERO ? 0xedfaff : ink, "Rumo Micro");
    }
    uint32_t battery_ink = theme == RM_CHICAGO || theme == RM_AERO ? 0xedfaff : sub;
    int battery_valid = a->status_battery >= 0 && a->status_battery <= 100;
    if (theme == RM_CHICAGO && battery_valid && a->status_battery <= 15)
        battery_ink = 0xffb19e;
    border(p, 242, 11, 20, 10, battery_ink);
    rect(p, 262, 14, 2, 4, battery_ink);
    if (theme == RM_CHICAGO)
        rect(p, 243, 12, 18, 8, 0x243b35);
    if (battery_valid)
        rect(p, 244, 13, (a->status_battery * 16 + (theme == RM_CHICAGO ? 99 : 0)) / 100, 6,
             a->status_battery <= 15 ? 0xe77c67
             : theme == RM_CHICAGO   ? 0xa8e887
                                     : ac);
    char percent[16];
    if (battery_valid)
        snprintf(percent, sizeof(percent), "%s%d%%", a->status_battery_estimated ? "~" : "",
                 a->status_battery);
    else
        snprintf(percent, sizeof(percent), "--%%");
    text(a, p, 267, 7, 49, 1, battery_ink, percent);
    if (a->status_charging > 0 && a->status_charging <= RM_POWER_RISING) {
        static const uint8_t marks[][11] = {
            { 6, 12, 28, 56, 120, 254, 30, 28, 56, 48, 96 },
            { 36, 36, 36, 255, 255, 255, 126, 60, 24, 24, 24 },
            { 0, 24, 60, 126, 255, 24, 24, 24, 24, 24, 0 }
        };
        uint32_t color = theme == RM_CHICAGO || theme == RM_AERO || dark(a)
                             ? 0xffea83 : 0x086251;
        for (int y = 0; y < 11; y++)
            for (int x = 0; x < 8; x++)
                if (marks[a->status_charging - 1][y] & (128 >> x))
                    rect(p, 229 + x, 10 + y, 1, 1, color);
    }
    text(a, p, theme == RM_CHICAGO ? 12 : 13, 30, 272, 0,
         theme == RM_CHICAGO ? 0x202020
         : theme == RM_AERO  ? 0xd4efff
                             : sub,
         heading(a));
    int list = rm_list_mode(a);
    a->title_pages = 1;
    unsigned per_page = list ? 3 : 6;
    unsigned count = rm_items(a), page = (unsigned)a->selection / per_page, start = page * per_page;
    if (a->view == RM_INFO || a->view == RM_INPUT) {
        panel(a, p, 13, 52, 294, 138, -1);
        if (a->view == RM_INFO) {
            const char *ru[] = {"A: открыть   B: назад",
                                "X: избранное   Y: сведения",
                                "L / R: разделы   START: настройки",
                                "Левая доп. (удержать): пауза",
                                "SELECT: плитки / список игр",
                                "Левая доп. / A / START: будить"};
            const char *en[] = {"A: open   B: back",
                                "X: favorite   Y: details",
                                "L / R: tabs   START: settings",
                                "Hold left function to pause",
                                "SELECT: game tiles / list",
                                "Left function / A / START: wake"};
            for (int i = 0; i < 6; i++)
                text(a, p, 22, 62 + i * 18, 280, 1, ink, rm_text(a, ru[i], en[i]));
        } else {
            if (!icon(a, p, RM_ICON_INPUT, 135, 66, 48, 36))
                cartridge(p, 144, 65, 1, ac, 1);
            text(a, p, 28, 109, 265, 1, ink,
                 rm_text(a, "Нажми кнопку. B: назад", "Press a button. B: back"));
              text(a, p, 28, 137, 265, 1, ink, a->input);
            text(a, p, 28, 160, 265, 0, ink, a->input_held);
        }
    } else if (!count) {
        if (theme == RM_AERO)
            panel(a, p, 26, 50, 268, 131, -1);
        cartridge(p, 145, 66, 1, ac, 1);
        centered_text(a, p, 26, 108, 268, 2, ink,
                      rm_text(a, "Пока ничего нет", "Nothing here yet"));
        const char *hint = a->tab == RM_FAVORITES
            ? rm_text(a, "Нажми X на игре, чтобы добавить её", "Press X on a game to add it")
            : a->tab == RM_RECENT
                ? rm_text(a, "Здесь появятся запущенные игры", "Games you launch will appear here")
                : rm_text(a, "Добавь свои ROM на карту памяти", "Copy your ROM files to the SD card");
        centered_text(a, p, 26, 137, 268, 1, sub, hint);
        if (a->tab == RM_GAMES)
            centered_text(a, p, 26, 155, 268, 0, sub,
                          rm_text(a, "Настройки → Обновить игры", "Settings → Rescan games"));
    } else
        for (unsigned slot = 0; slot < per_page && start + slot < count; slot++) {
            unsigned i = start + slot;
            int nitro = theme == RM_NITRO;
            int x = 13 + (int)(slot % (nitro ? 2 : 3)) * (nitro ? 153 : 102),
                y = 48 + (int)(slot / (nitro ? 2 : 3)) * (nitro ? 47 : 69);
            int cardw = nitro ? 141 : 90, cardh = nitro ? 39 : 62;
            if (list) { x = 13; y = 48 + (int)slot * 45; cardw = 294; cardh = 41; }
            int selected = (int)i == a->selection;
            uint32_t card_ink = theme == RM_AERO && !selected ? 0xedfaff : ink;
            panel(a, p, x, y, cardw, cardh, selected);
            char title[160];
            const char *label = rm_item_title(a, i, title, sizeof(title));
            int lib = a->view == RM_LIBRARY;
            if (lib) {
                if (a->tab == RM_GAMES && a->group < 0) {
                    int system = rm_item_system(a, i);
                    if (!icon(a, p, system == RM_PORTS ? RM_ICON_GAMES : (unsigned)system, x + (nitro ? 0 : 21), y + (nitro ? 1 : 6), 48,
                              36))
                        folder(p, x + (nitro ? 7 : 26), y + (nitro ? 6 : 12), ac, i);
                } else {
                    RmGame *g = &a->games[a->indices[i]];
                    int ix = x + (list ? 1 : nitro ? 0 : 21), iy = y + (list ? 2 : nitro ? 1 : 6);
                    if (!port_icon(a, g, p, ix, iy) &&
                        !icon(a, p, RM_ICON_GAME, ix, iy, 48,
                              36))
                        cartridge(p, x + (nitro ? 10 : 31), y + (nitro ? 4 : 10), 1,
                                  mix(ac, 0x608c89, g->system * 22), 0);
                    if (g->favorite)
                        text(a, p, x + (list ? 37 : 73), y + (list ? 2 : 16), 12, 1, ac, "*");
                }
                if (list) {
                    unsigned pages = wrapped(a, p, x + 53, y + 1, 232, 3, 0,
                            theme == RM_CHICAGO ? 0x202020 : card_ink, label, selected ? a->title_page : 0);
                    if (selected) a->title_pages = pages;
                }
                else
                    text(a, p, x + (nitro ? 48 : 5), y + (nitro ? 12 : 45), nitro ? 86 : 80, 0,
                         theme == RM_CHICAGO ? 0x202020 : card_ink, label);
            } else if (a->view == RM_THEME_PICK) {
                if (!icon(a, p, RM_ICON_THEME, x + (nitro ? 0 : 21), y + (nitro ? 1 : 6), 48, 36))
                    cartridge(p, x + (nitro ? 9 : 31), y + (nitro ? 4 : 11), 1, a->themes[i].accent,
                              1);
                text(a, p, x + (nitro ? 48 : 7), y + (nitro ? 12 : 45), nitro ? 85 : 76, 0,
                     theme == RM_CHICAGO ? 0x202020 : card_ink, label);
            } else {
                unsigned art = RM_ICON_INFO;
                if (a->view == RM_OPTIONS)
                    art = i == 11 ? RM_ICON_RESCAN : RM_ICON_THEME + i;
                else if (a->view == RM_WALLPAPERS)
                    art = RM_ICON_WALLPAPER;
                else if (a->view == RM_POWER_MENU)
                    art = i == 0 ? RM_ICON_SLEEP : i == 1 ? RM_ICON_POWER : RM_ICON_EXIT;
                else if (a->view == RM_POWER_CONFIRM)
                    art = i ? RM_ICON_CHECK : RM_ICON_CANCEL;
                icon(a, p, art, x + (nitro ? 0 : 21), y + (nitro ? 1 : 6), 48, 36);
                text(a, p, x + (nitro ? 48 : 5), y + (nitro ? 8 : 45), cardw - (nitro ? 53 : 10), 0,
                     theme == RM_CHICAGO ? 0x202020 : card_ink, label);
                if (a->view == RM_OPTIONS && nitro)
                    text(a, p, x + 48, y + 23, cardw - 53, 0, sub,
                         rm_text(a, "A: изменить", "A: change"));
            }
            if (theme == RM_AERO && !selected)
                for (int yy = y; yy < y + cardh; yy++)
                    for (int xx = x; xx < x + cardw; xx++) {
                        unsigned at = (unsigned)(yy * RM_W + xx);
                        p[at] = mix(a->background[at], p[at], 160);
                    }
        }
    if (count) {
        char title[160];
        const char *s = list ? rm_text(a, "SELECT: плитки · Влево/вправо: страница", "SELECT: tiles · Left/right: page")
                             : rm_item_title(a, (unsigned)a->selection, title, sizeof(title));
        rect(p, 13, 190, 294, 18, dark(a) ? 0x171717 : 0xf5f7f1);
        text(a, p, 19, 191, 282, 1, ink, s);
        if (count > per_page) {
            char page_info[32];
            snprintf(page_info, sizeof(page_info), "%u/%u", page + 1, (count + per_page - 1) / per_page);
            text(a, p, 279, 30, 35, 0,
                 theme == RM_CHICAGO ? 0x202020
                 : theme == RM_AERO  ? 0xd4efff
                                     : sub,
                 page_info);
        }
    }
    const char *ru[] = {"Игры", "Избранное", "Недавние", "Настройки"},
               *en[] = {"Games", "Favorites", "Recent", "Settings"};
    for (int i = 0; i < 4; i++) {
        int x = i * 80;
        if (theme == RM_CHICAGO)
            bevel(p, x, 217, 80, 23, 0xc0c0c0, a->tab == i);
        else
            rounded(p, x + 1, 217, 78, 22, 5, a->tab == i ? ac : dark(a) ? 0x171717 : 0xe5efec);
        if (theme == RM_NITRO)
            nitro_navigation(p, (unsigned)i, x + 3, 220);
        else
            icon(a, p, RM_ICON_GAMES + (unsigned)i, x + 2, 219, 19, 15);
        centered_text(a, p, x + 22, 222, 56, 0,
             theme == RM_CHICAGO ? 0x202020
             : a->tab == i       ? 0xffffff
                                 : sub,
             rm_text(a, ru[i], en[i]));
    }
    if (a->message_ticks) {
        rect(p, 6, 169, 308, 40, dark(a) ? 0x303030 : 0xfff8d9);
        border(p, 6, 169, 308, 40, ac);
        text(a, p, 12, 179, 296, 0, dark(a) ? 0xffffff : 0x202020, a->message);
    }
}
void rm_render_gallery(RmApp *a, uint32_t *p, int settings) {
    rm_prepare_background(a);
    prepare_icons(a);
    memcpy(p, a->background, RM_PIXELS * 4);
    unsigned count = settings ? 12 : RM_SYSTEMS;
    for (unsigned i = 0; i < count; i++) {
        int x = 7 + (int)(i % 4) * 79, y = 13 + (int)(i / 4) * (settings ? 72 : 105);
        panel(a, p, x, y, 69, settings ? 64 : 91, -1);
        icon(a, p, settings ? RM_ICON_THEME + i : i, x + 10, y + 7, 48, 36);
        char label[160];
        const char *name = settings ? rm_item_title(a, i, label, sizeof(label)) : rm_system_ids[i];
        text(a, p, x + 5, y + 47, 59, 0, dark(a) ? 0xefefef : 0x2c4148, name);
    }
}
void rm_render_power(RmApp *a, uint32_t *p, int shutdown, unsigned progress) {
    int neutral = shutdown == 2;
    shutdown = shutdown == 1;
    rm_prepare_background(a);
    memcpy(p, a->background, RM_PIXELS * 4);
    uint32_t ac = accent(a), ink = dark(a) ? 0xeeeeee : 0x304b52;
    panel(a, p, 52, 45, 216, 146, -1);
    cartridge(p, 130, 62, 2, ac, 1);
    centered(a, p, 133, 2, ink, "Rumo Micro");
    if (!neutral) centered(a, p, 158, 0, ink,
         shutdown ? rm_text(a, "До следующей игры", "See you next game")
                  : rm_text(a, "Маленькая консоль. Твои игры.", "Small console. Your games."));
    unsigned width = progress * 180 / 256;
    if (!neutral) rect(p, 70, 182, (int)width, 2, ac);
}
void rm_transition(unsigned theme, const uint32_t *old, const uint32_t *next, uint32_t *out,
                   unsigned progress) {
    if (progress > 256)
        progress = 256;
    for (int y = 0; y < RM_H; y++)
        for (int x = 0; x < RM_W; x++) {
            unsigned at = (unsigned)(y * RM_W + x);
            if (theme == RM_CHICAGO || theme == RM_NITRO)
                out[at] = progress ? next[at] : old[at];
            else
                out[at] = mix(old[at], next[at], progress);
        }
}
int rm_bmp(const char *path, const uint32_t *pixels) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    unsigned char header[54] = {0x42, 0x4d};
    unsigned values[] = {54 + RM_PIXELS * 3, 54, 40, RM_W, RM_H, RM_PIXELS * 3};
    unsigned offsets[] = {2, 10, 14, 18, 22, 34};
    for (int i = 0; i < 6; i++)
        for (int b = 0; b < 4; b++)
            header[offsets[i] + b] = (unsigned char)(values[i] >> (b * 8));
    header[26] = 1;
    header[28] = 24;
    int ok = fwrite(header, 1, 54, f) == 54;
    for (int y = RM_H - 1; y >= 0; y--)
        for (int x = 0; x < RM_W; x++) {
            uint32_t c = pixels[y * RM_W + x];
            unsigned char b[3] = {(unsigned char)c, (unsigned char)(c >> 8),
                                  (unsigned char)(c >> 16)};
            if (fwrite(b, 1, 3, f) != 3)
                ok = 0;
        }
    if (fclose(f))
        ok = 0;
    return ok;
}
typedef struct { unsigned count, r, g, b, bin; } BootColor;
static unsigned color_bin(uint32_t c) {
    return ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
}
int rm_bmp8(const char *path, const uint32_t *pixels) {
    BootColor *colors = calloc(65536, sizeof(*colors));
    unsigned char *map = calloc(65536, 1), palette[1024] = {0}, row[RM_W];
    if (!colors || !map) { free(colors); free(map); return 0; }
    for (unsigned i = 0; i < RM_PIXELS; i++) {
        uint32_t c = pixels[i]; BootColor *v = &colors[color_bin(c)];
        v->count++; v->r += c >> 16 & 255; v->g += c >> 8 & 255; v->b += c & 255;
    }
    unsigned used = 0, selected = 0;
    for (unsigned i = 0; i < 65536; i++) if (colors[i].count) {
        colors[used] = colors[i]; colors[used].bin = i;
        colors[used].r /= colors[used].count; colors[used].g /= colors[used].count;
        colors[used].b /= colors[used].count;
        if (colors[used].count > colors[selected].count) selected = used;
        used++;
    }
    unsigned *error = malloc(used * sizeof(*error));
    if (!error) { free(colors); free(map); return 0; }
    for (unsigned i = 0; i < used; i++) error[i] = UINT32_MAX;
    /* Keep gradient coverage as well as frequent colors in a small 8-bit palette. */
    for (unsigned j = 0; j < 256; j++) {
        BootColor chosen = colors[selected];
        palette[j * 4] = (unsigned char)chosen.b;
        palette[j * 4 + 1] = (unsigned char)chosen.g;
        palette[j * 4 + 2] = (unsigned char)chosen.r;
        unsigned worst = 0;
        for (unsigned i = 0; i < used; i++) {
            int r = (int)colors[i].r - (int)chosen.r, g = (int)colors[i].g - (int)chosen.g;
            int b = (int)colors[i].b - (int)chosen.b;
            unsigned distance = (unsigned)(r * r + 2 * g * g + b * b);
            if (distance < error[i]) { error[i] = distance; map[colors[i].bin] = (unsigned char)j; }
            unsigned score = error[i] * (4 + (colors[i].count < 64 ? colors[i].count : 64));
            if (score > worst) { worst = score; selected = i; }
        }
        if (!worst) break;
    }
    free(colors); free(error);
    FILE *f = fopen(path, "wb");
    if (!f) { free(map); return 0; }
    unsigned char header[54] = {0x42, 0x4d};
    unsigned values[] = {1078 + RM_PIXELS, 1078, 40, RM_W, RM_H, RM_PIXELS, 256};
    unsigned offsets[] = {2, 10, 14, 18, 22, 34, 46};
    for (unsigned i = 0; i < 7; i++) for (unsigned b = 0; b < 4; b++)
        header[offsets[i] + b] = (unsigned char)(values[i] >> (b * 8));
    header[26] = 1; header[28] = 8;
    int ok = fwrite(header, 1, 54, f) == 54 && fwrite(palette, 1, 1024, f) == 1024;
    for (int y = RM_H - 1; y >= 0 && ok; y--) {
        for (unsigned x = 0; x < RM_W; x++) row[x] = map[color_bin(pixels[y * RM_W + x])];
        ok = fwrite(row, 1, RM_W, f) == RM_W;
    }
    if (fflush(f)) ok = 0;
    if (fclose(f)) ok = 0;
    free(map);
    return ok;
}
int rm_boot_frame(const char *path, uint32_t *pixels) {
    int w, h;
    unsigned char *image = wallpaper(path, &w, &h);
    if (!image) return 0;
    int ok = w == RM_W && h == RM_H;
    if (ok) for (unsigned i = 0; i < RM_PIXELS; i++)
        pixels[i] = (uint32_t)image[i * 3] << 16 | (uint32_t)image[i * 3 + 1] << 8 | image[i * 3 + 2];
    stbi_image_free(image);
    return ok;
}

