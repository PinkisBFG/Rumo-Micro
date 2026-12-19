#ifndef RUMO_SESSION_H
#define RUMO_SESSION_H
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <linux/fb.h>

typedef struct {
    int fd, active, keyboard, have_term, have_fb;
    struct termios term;
    struct fb_var_screeninfo fb;
} RmConsole;

static int rm_session_request(int fd, void *request, size_t bytes) {
    struct pollfd pending = {fd, POLLIN, 0};
    return poll(&pending, 1, 0) > 0 && (pending.revents & POLLIN) &&
           read(fd, request, bytes) == (ssize_t)bytes;
}

static void rm_console_open(RmConsole *c) {
    memset(c, 0, sizeof(*c)); c->keyboard = -1;
    int fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    struct vt_stat vt;
    c->active = fd >= 0 && !ioctl(fd, VT_GETSTATE, &vt) ? vt.v_active : 1;
    if (fd >= 0) close(fd);
    char path[64]; snprintf(path, sizeof(path), "/dev/tty%d", c->active);
    c->fd = open(path, O_RDWR | O_CLOEXEC);
    if (c->fd >= 0) {
        ioctl(c->fd, KDGKBMODE, &c->keyboard);
        c->have_term = !tcgetattr(c->fd, &c->term);
    }
    fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd >= 0) { c->have_fb = !ioctl(fd, FBIOGET_VSCREENINFO, &c->fb); close(fd); }
}

static int rm_console_foreground(int fd, pid_t group) {
    sigset_t mask, previous;
    sigemptyset(&mask); sigaddset(&mask, SIGTTOU);
    sigprocmask(SIG_BLOCK, &mask, &previous);
    int result = tcsetpgrp(fd, group);
    sigprocmask(SIG_SETMASK, &previous, NULL);
    return result;
}

static void rm_console_release(RmConsole *c) {
    if (c->fd < 0) return;
    rm_console_foreground(c->fd, getpgrp());
    /* VT_AUTO refuses switching away from KD_GRAPHICS; SDL may wait forever. */
    ioctl(c->fd, KDSETMODE, KD_TEXT);
    if (c->keyboard >= 0) ioctl(c->fd, KDSKBMODE, c->keyboard);
    if (c->have_term) tcsetattr(c->fd, TCSANOW, &c->term);
}

static void rm_console_restore(RmConsole *c) {
    int fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        ioctl(fd, VT_UNLOCKSWITCH, 0);
        ioctl(fd, KDSETMODE, KD_TEXT);
        ioctl(fd, VT_ACTIVATE, c->active);
        close(fd);
    }
    if (c->fd >= 0) {
        rm_console_foreground(c->fd, getpgrp());
        if (c->keyboard >= 0) ioctl(c->fd, KDSKBMODE, c->keyboard);
        if (c->have_term) tcsetattr(c->fd, TCSANOW, &c->term);
        ioctl(c->fd, KDSETMODE, KD_GRAPHICS);
    }
    fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        if (c->have_fb) { struct fb_var_screeninfo mode = c->fb; mode.activate = FB_ACTIVATE_NOW; ioctl(fd, FBIOPUT_VSCREENINFO, &mode); }
        close(fd);
    }
}
#endif
