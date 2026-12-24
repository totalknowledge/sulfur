#ifndef SULFUR_WAYLAND_CLIPBOARD_H
#define SULFUR_WAYLAND_CLIPBOARD_H

#include <sulfur/input.h>

#include <wayland-client.h>

typedef struct sulfur_wayland_clipboard sulfur_wayland_clipboard;

/* Takes ownership of the manager on success. The seat must outlive the clipboard. */
sulfur_status sulfur_wayland_clipboard_create(struct wl_data_device_manager *manager,
    struct wl_seat *seat, sulfur_wayland_clipboard **clipboard);
void sulfur_wayland_clipboard_destroy(sulfur_wayland_clipboard *clipboard);
sulfur_status sulfur_wayland_clipboard_attach(sulfur_wayland_clipboard *clipboard,
    sulfur_input_context *input, sulfur_event_loop *loop);
void sulfur_wayland_clipboard_detach(sulfur_wayland_clipboard *clipboard);

/* The compositor accepts a copy only with the serial of a recent input event. */
void sulfur_wayland_clipboard_note_serial(sulfur_wayland_clipboard *clipboard, uint32_t serial);
void sulfur_wayland_clipboard_set_focus(sulfur_wayland_clipboard *clipboard, bool focused);

#endif
