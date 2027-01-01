#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <wlr/config.h>
#include <wlr/util/log.h>
#if WLR_HAS_GBM_ALLOCATOR
#include <xf86drm.h>
#endif
#include "saeos.h"

#if WLR_HAS_GBM_ALLOCATOR
static int open_matching_render_node(uint32_t target_pci) {
    char path[64];
    for (int minor = 128; minor < 136; minor++) {
        snprintf(path, sizeof(path), "/dev/dri/renderD%d", minor);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        drmDevicePtr dev = NULL;
        if (drmGetDevice2(fd, 0, &dev) == 0 && dev != NULL) {
            bool match = dev->bustype == DRM_BUS_PCI &&
                (((uint32_t)dev->businfo.pci->bus << 16) |
                 ((uint32_t)dev->businfo.pci->dev << 8) |
                 (uint32_t)dev->businfo.pci->func) == target_pci;
            drmFreeDevice(&dev);
            if (match) {
                wlr_log(WLR_INFO, "SaeOS backend: matched DRM render node %s (pci=0x%x)",
                        path, target_pci);
                return fd;
            }
        }
        close(fd);
    }
    return -1;
}
#endif

uint32_t saeos_format_to_drm(uint32_t saeos_format) {
    switch (saeos_format) {
    case SAEOS_FORMAT_RGBX8888:
        return DRM_FORMAT_XBGR8888;
    case SAEOS_FORMAT_BGRX8888:
    default:
        return DRM_FORMAT_XRGB8888;
    }
}

static int handle_seat_event(int fd, uint32_t mask, void *data) {
    struct wlr_saeos_backend *backend = data;
    if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
        wlr_log(WLR_INFO, "SaeOS seat closed or revoked");
        backend->seat_active = false;
        saeos_outputs_deactivate(backend);
        saeos_input_reset(backend, 0);
        wl_event_source_remove(backend->seat_source);
        backend->seat_source = NULL;
        return 0;
    }
    struct saeos_seat_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        switch (ev.kind) {
        case SAEOS_SEAT_EVENT_ACTIVATE:
            wlr_log(WLR_INFO, "SaeOS seat activated");
            saeos_outputs_activate(backend);
            break;
        case SAEOS_SEAT_EVENT_DEACTIVATE:
            wlr_log(WLR_INFO, "SaeOS seat deactivated");
            backend->seat_active = false;
            saeos_input_reset(backend, ev.timestamp_ns);
            saeos_outputs_deactivate(backend);
            break;
        case SAEOS_SEAT_EVENT_KEY:
            saeos_input_handle_key(backend, ev.timestamp_ns, ev.a, ev.b);
            break;
        case SAEOS_SEAT_EVENT_POINTER:
            saeos_input_handle_pointer(backend, ev.timestamp_ns,
                                       (int32_t)ev.a, (int32_t)ev.b, ev.c);
            break;
        case SEAT_EVENT_POSITION:
            saeos_input_handle_position(backend, ev.timestamp_ns, ev.a, ev.b, ev.c);
            break;
        case SAEOS_SEAT_EVENT_RESET:
            saeos_input_reset(backend, ev.timestamp_ns);
            break;
        default:
            break;
        }
    }
    return 0;
}

static int handle_gpu_event(int fd, uint32_t mask, void *data) {
    (void)fd;
    struct wlr_saeos_backend *backend = data;
    saeos_outputs_handle_gpu_event(backend, mask);
    return 0;
}

static bool backend_start(struct wlr_backend *wlr_backend) {
    struct wlr_saeos_backend *backend = saeos_backend_from_backend(wlr_backend);
    wlr_log(WLR_INFO, "Starting SaeOS backend (async=%d, seat=%d)",
            backend->async_gpu, backend->seat_fd >= 0);

    if (!saeos_outputs_init(backend)) {
        wlr_log(WLR_ERROR, "Failed to initialize SaeOS GPU outputs");
        return false;
    }
    saeos_input_register(backend);
    backend->started = true;

    if (backend->seat_fd >= 0) {
        /* Drain any initial activation event queued on VT_ACQUIRE. */
        handle_seat_event(backend->seat_fd, WL_EVENT_READABLE, backend);
    } else {
        /* Direct /dev/gpu/N/modeset mode (no VT seat): activate immediately. */
        saeos_outputs_activate(backend);
    }
    return true;
}

static void backend_destroy(struct wlr_backend *wlr_backend) {
    struct wlr_saeos_backend *backend = saeos_backend_from_backend(wlr_backend);
    if (!backend) {
        return;
    }
    wlr_backend_finish(wlr_backend);
    saeos_outputs_destroy(backend);
    saeos_input_destroy(backend);
    if (backend->seat_source) {
        wl_event_source_remove(backend->seat_source);
    }
    if (backend->gpu_source) {
        wl_event_source_remove(backend->gpu_source);
    }
    if (backend->gpu_fd >= 0) {
        ioctl(backend->gpu_fd, SAEOS_DISPLAY_RELEASE, 0);
        close(backend->gpu_fd);
    }
    if (backend->drm_fd >= 0) {
        close(backend->drm_fd);
    }
    if (backend->seat_fd >= 0) {
        close(backend->seat_fd);
    }
    if (backend->tty_fd >= 0) {
        close(backend->tty_fd);
    }
    free(backend);
}

static int backend_get_drm_fd(struct wlr_backend *wlr_backend) {
    struct wlr_saeos_backend *backend = saeos_backend_from_backend(wlr_backend);
    return backend->drm_fd;
}

static uint32_t backend_get_buffer_caps(struct wlr_backend *wlr_backend) {
    struct wlr_saeos_backend *backend = saeos_backend_from_backend(wlr_backend);
    uint32_t caps = WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_SHM;
    if (backend->dmabuf_gpu) {
        caps |= WLR_BUFFER_CAP_DMABUF;
    }
    return caps;
}

static const struct wlr_backend_impl backend_impl = {
    .start = backend_start,
    .destroy = backend_destroy,
    .get_drm_fd = backend_get_drm_fd,
    .get_buffer_caps = backend_get_buffer_caps,
};

bool wlr_backend_is_saeos(const struct wlr_backend *backend) {
    return backend && backend->impl == &backend_impl;
}

struct wlr_saeos_backend *saeos_backend_from_backend(struct wlr_backend *wlr_backend) {
    return (struct wlr_saeos_backend *)wlr_backend;
}

static bool wants_dmabuf(void) {
#if WLR_HAS_GBM_ALLOCATOR
    const char *forced_renderer = getenv("WLR_RENDERER");
    return !forced_renderer || strcmp(forced_renderer, "pixman") != 0;
#else
    return false;
#endif
}

/* The first GPU, or one that can render what it shows. */
static int open_seat_gpu(int seat_fd) {
    int first = ioctl(seat_fd, SAEOS_VT_OPEN_GPU, 0);
    if (first < 0 || !wants_dmabuf()) {
        return first;
    }
    int fd = first;
    for (int i = 1; fd >= 0; ++i) {
        struct saeos_gpu_info info = {0};
        if (ioctl(fd, SAEOS_GPU_INFO, &info) == 0 &&
                (info.capabilities & SAEOS_CAP_DMABUF) != 0) {
            if (fd != first) {
                close(first);
            }
            return fd;
        }
        if (fd != first) {
            close(fd);
        }
        fd = ioctl(seat_fd, SAEOS_VT_OPEN_GPU, (void *)(uintptr_t)i);
    }
    return first;
}

struct wlr_backend *wlr_saeos_backend_create(struct wl_event_loop *loop) {
    struct wlr_saeos_backend *backend = calloc(1, sizeof(*backend));
    if (!backend) {
        return NULL;
    }
    wlr_backend_init(&backend->backend, &backend_impl);
    backend->loop = loop;
    backend->tty_fd = -1;
    backend->seat_fd = -1;
    backend->gpu_fd = -1;
    backend->drm_fd = -1;
    wl_list_init(&backend->outputs);

    const char *direct_gpu = getenv("SAEOS_GPU_DEV");
    if (direct_gpu && direct_gpu[0] != '\0') {
        backend->gpu_fd = open(direct_gpu, O_RDWR | O_CLOEXEC | O_NONBLOCK);
        if (backend->gpu_fd < 0) {
            wlr_log_errno(WLR_ERROR, "Failed to open %s", direct_gpu);
            goto err;
        }
    } else {
        const char *tty_path = getenv("SAEOS_VT_TTY");
        if (!tty_path || tty_path[0] == '\0') {
            tty_path = "/dev/tty";
        }
        backend->tty_fd = open(tty_path, O_RDWR | O_CLOEXEC);
        if (backend->tty_fd >= 0) {
            int sfd = ioctl(backend->tty_fd, SAEOS_VT_ACQUIRE, 0);
            if (sfd >= 0) {
                backend->seat_fd = sfd;
                int flags = fcntl(backend->seat_fd, F_GETFL, 0);
                if (flags >= 0) {
                    fcntl(backend->seat_fd, F_SETFL, flags | O_NONBLOCK);
                }
                backend->gpu_fd = open_seat_gpu(backend->seat_fd);
            }
        }
        if (backend->gpu_fd < 0) {
            wlr_log_errno(WLR_ERROR, "Could not acquire local graphical seat on %s", tty_path);
            goto err;
        }
    }

    struct saeos_gpu_info info;
    memset(&info, 0, sizeof(info));
    if (ioctl(backend->gpu_fd, SAEOS_GPU_INFO, &info) < 0) {
        wlr_log_errno(WLR_ERROR, "SAEOS_GPU_INFO failed");
        goto err;
    }
    backend->async_gpu = (info.capabilities & SAEOS_CAP_ASYNC) != 0;
#if WLR_HAS_GBM_ALLOCATOR
    if (wants_dmabuf() && (info.capabilities & SAEOS_CAP_DMABUF) != 0) {
        backend->drm_fd = open_matching_render_node(info.pci);
        if (backend->drm_fd >= 0) {
            backend->dmabuf_gpu = true;
        }
    }
#endif

    if (backend->seat_fd >= 0) {
        backend->seat_source = wl_event_loop_add_fd(
            loop, backend->seat_fd, WL_EVENT_READABLE, handle_seat_event, backend);
        if (!backend->seat_source) {
            goto err;
        }
    }
    backend->gpu_source = wl_event_loop_add_fd(
        loop, backend->gpu_fd, WL_EVENT_READABLE, handle_gpu_event, backend);
    if (!backend->gpu_source) {
        goto err;
    }

    saeos_input_init(backend);
    return &backend->backend;

err:
    backend_destroy(&backend->backend);
    return NULL;
}
