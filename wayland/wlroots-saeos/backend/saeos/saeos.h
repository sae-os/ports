#ifndef BACKEND_SAEOS_H
#define BACKEND_SAEOS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <saeos/display.h>
#include <wayland-server-core.h>
#include <wlr/backend/interface.h>
#include <wlr/backend/saeos.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/interfaces/wlr_pointer.h>

struct wlr_saeos_buffer {
    struct wlr_buffer base;
    int gpu_fd;
    uint32_t handle;
    uint32_t mode_id;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t drm_format;
    size_t size;
    void *data;
    bool in_flight;
    uint64_t cookie;
    uint32_t commit_seq;
    bool active_scanout;
};

struct wlr_saeos_output {
    struct wlr_output wlr_output;
    struct wlr_saeos_backend *backend;
    struct wl_list link;

    uint32_t output_id;
    uint32_t current_mode_id;
    uint32_t saeos_format;
    uint32_t drm_format;
    struct wlr_saeos_buffer *buffers[2];
    int next_buf;
    struct wl_list dmabuf_slots;
    struct wlr_buffer *dmabuf_in_flight;
    uint32_t dmabuf_in_flight_handle;
    uint64_t dmabuf_in_flight_cookie;
    uint32_t dmabuf_in_flight_commit_seq;
    struct wlr_buffer *dmabuf_active;
    uint32_t dmabuf_active_handle;
    struct wl_event_source *frame_timer;
    bool frame_pending;
    bool force_redraw;
    bool disconnected;
};

struct wlr_saeos_backend {
    struct wlr_backend backend;
    struct wl_event_loop *loop;

    int tty_fd;
    int seat_fd;
    int gpu_fd;
    int drm_fd;
    bool started;
    bool seat_active;
    bool async_gpu;
    bool dmabuf_gpu;
    uint64_t topology_gen;
    uint64_t next_cookie;

    struct wl_event_source *seat_source;
    struct wl_event_source *gpu_source;
    struct wl_event_source *topology_timer;
    struct wl_list outputs;

    struct wlr_keyboard keyboard;
    struct wlr_pointer pointer;
    bool input_registered;
    uint32_t prev_buttons;
};

struct wlr_saeos_backend *saeos_backend_from_backend(struct wlr_backend *wlr_backend);
uint32_t saeos_format_to_drm(uint32_t saeos_format);

bool saeos_outputs_init(struct wlr_saeos_backend *backend);
void saeos_outputs_activate(struct wlr_saeos_backend *backend);
void saeos_outputs_deactivate(struct wlr_saeos_backend *backend);
void saeos_outputs_destroy(struct wlr_saeos_backend *backend);
void saeos_outputs_handle_gpu_event(struct wlr_saeos_backend *backend, uint32_t mask);

void saeos_input_init(struct wlr_saeos_backend *backend);
void saeos_input_register(struct wlr_saeos_backend *backend);
void saeos_input_destroy(struct wlr_saeos_backend *backend);
void saeos_input_handle_key(struct wlr_saeos_backend *backend, uint64_t ts_ns,
                            uint32_t scancode, uint32_t pressed);
void saeos_input_handle_pointer(struct wlr_saeos_backend *backend, uint64_t ts_ns,
                                int32_t dx, int32_t dy, uint32_t buttons);
/* A tablet: x and y from 0 to 65535, and the buttons. */
#define SEAT_EVENT_POSITION 6U
void saeos_input_handle_position(struct wlr_saeos_backend *backend, uint64_t ts_ns,
                                 uint32_t x, uint32_t y, uint32_t buttons);
void saeos_input_reset(struct wlr_saeos_backend *backend, uint64_t ts_ns);

#endif
