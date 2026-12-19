#pragma once
typedef struct {
    int fd;
    unsigned char *memory;
    size_t length;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    uint32_t packed[3][256];
} Display;
static int input_open(void) {
    for (int i = 0; i < 16; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        unsigned char keys[(KEY_MAX + 8) / 8] = {0};
        const unsigned required[] = {KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
                                     KEY_LEFTALT, KEY_LEFTCTRL, KEY_ENTER, KEY_ESC};
        int matches = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0;
        for (unsigned k = 0; k < sizeof(required) / sizeof(*required); k++)
            matches = matches && (keys[required[k] / 8] & (1u << (required[k] % 8)));
        if (matches)
            return fd;
        close(fd);
    }
    return -1;
}
static int key_code(unsigned code) {
    switch (code) {
    case KEY_UP:
        return RM_UP;
    case KEY_DOWN:
        return RM_DOWN;
    case KEY_LEFT:
        return RM_LEFT;
    case KEY_RIGHT:
        return RM_RIGHT;
    case KEY_LEFTALT:
        return RM_A;
    case KEY_LEFTCTRL:
        return RM_B;
    case KEY_LEFTSHIFT:
        return RM_X;
    case KEY_SPACE:
        return RM_Y;
    case KEY_TAB:
        return RM_L;
    case KEY_BACKSPACE:
        return RM_R;
    case KEY_ENTER:
        return RM_START;
    case KEY_ESC:
        return RM_SELECT;
    case KEY_RIGHTCTRL:
        return RM_HOME;
    default:
        return -1;
    }
}
static int display_open(Display *d) {
    memset(d, 0, sizeof(*d));
    d->fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (d->fd < 0)
        return 0;
    if (ioctl(d->fd, FBIOGET_FSCREENINFO, &d->f) || ioctl(d->fd, FBIOGET_VSCREENINFO, &d->v))
        goto fail;
    unsigned bytes = d->v.bits_per_pixel / 8;
    if (d->v.xres != RM_W || d->v.yres != RM_H || (bytes != 2 && bytes != 4) ||
        d->f.type != FB_TYPE_PACKED_PIXELS || d->f.visual != FB_VISUAL_TRUECOLOR ||
        d->v.grayscale || d->v.nonstd)
        goto fail;
    if (d->v.red.length > 8 || d->v.green.length > 8 || d->v.blue.length > 8 || !d->v.red.length ||
        !d->v.green.length || !d->v.blue.length || d->v.red.msb_right || d->v.green.msb_right ||
        d->v.blue.msb_right)
        goto fail;
    if (d->v.red.offset + d->v.red.length > bytes * 8 ||
        d->v.green.offset + d->v.green.length > bytes * 8 ||
        d->v.blue.offset + d->v.blue.length > bytes * 8)
        goto fail;
    uint64_t edge = ((uint64_t)d->v.yoffset + RM_H - 1) * d->f.line_length +
                    ((uint64_t)d->v.xoffset + RM_W) * bytes;
    if (((uint64_t)d->v.xoffset + RM_W) * bytes > d->f.line_length || edge > d->f.smem_len ||
        d->f.smem_len > 8 * 1024 * 1024)
        goto fail;
    d->length = d->f.smem_len;
    d->memory = mmap(NULL, d->length, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, 0);
    if (d->memory == MAP_FAILED) {
        d->memory = NULL;
        goto fail;
    }
    for (unsigned i = 0; i < 256; i++) {
        d->packed[0][i] = ((i * ((1u << d->v.red.length) - 1) + 127) / 255) << d->v.red.offset;
        d->packed[1][i] = ((i * ((1u << d->v.green.length) - 1) + 127) / 255) << d->v.green.offset;
        d->packed[2][i] = ((i * ((1u << d->v.blue.length) - 1) + 127) / 255) << d->v.blue.offset;
    }
    return 1;
fail:
    fprintf(stderr, "Rumo framebuffer: %ux%u bpp=%u pitch=%u memory=%u errno=%d\n",
            d->v.xres, d->v.yres, d->v.bits_per_pixel, d->f.line_length, d->f.smem_len, errno);
    close(d->fd);
    d->fd = -1;
    return 0;
}
static void display_close(Display *d) {
    if (d->memory)
        munmap(d->memory, d->length);
    if (d->fd >= 0)
        close(d->fd);
}
static unsigned char *display_row(Display *d, unsigned y) {
    return d->memory + (y + d->v.yoffset) * d->f.line_length +
           d->v.xoffset * (d->v.bits_per_pixel / 8);
}
static void present_rows(Display *d, const uint32_t *p, unsigned rows) {
    unsigned bytes = d->v.bits_per_pixel / 8;
    for (unsigned y = 0; y < rows; y++) {
        unsigned char *row = display_row(d, y);
        for (unsigned x = 0; x < RM_W; x++) {
            uint32_t c = p[y * RM_W + x];
            uint32_t v = d->packed[0][c >> 16 & 255] | d->packed[1][c >> 8 & 255] |
                         d->packed[2][c & 255];
            if (bytes == 4)
                memcpy(row + x * 4, &v, 4);
            else {
                uint16_t s = (uint16_t)v;
                memcpy(row + x * 2, &s, 2);
            }
        }
    }
}
static void present(Display *d, const uint32_t *p) {
    present_rows(d, p, RM_H);
}
