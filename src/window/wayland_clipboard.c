#define _GNU_SOURCE

#include "input/input_internal.h"
#include "window/wayland_clipboard.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

enum {
    MIME_LIMIT = 256,
    READ_BYTES = 65536,
};

/* Names the application's own source, so that its offer can be told apart from others. */
static const char marker_prefix[] = "application/x-sulfur-clipboard-";

typedef struct clipboard_offer {
    struct wl_data_offer *proxy;
    char **mimes;
    size_t count;
} clipboard_offer;

typedef struct clipboard_source {
    struct wl_data_source *proxy;
    sulfur_input_clipboard_selection *selection;
    char marker[sizeof(marker_prefix) + 32U];
} clipboard_source;

typedef struct clipboard_transfer {
    struct clipboard_transfer *next;
    sulfur_wayland_clipboard *clipboard;
    int fd;
    sulfur_event_source source;
    sulfur_input_clipboard_request_id request;
    /* The remaining fields belong to outgoing transfers. */
    sulfur_event_timer timer;
    sulfur_input_clipboard_selection *selection;
    const unsigned char *data;
    size_t size;
} clipboard_transfer;

struct sulfur_wayland_clipboard {
    struct wl_data_device_manager *manager;
    struct wl_data_device *device;
    sulfur_input_context *input;
    sulfur_event_loop *loop;
    clipboard_offer *incoming;
    clipboard_offer *offer;
    clipboard_source *source;
    clipboard_transfer *transfers;
    uint32_t serial;
    bool has_serial;
    bool focused;
    bool owned;
};

static bool is_utf8_text(const char *mime)
{
    return strcasecmp(mime, SULFUR_CLIPBOARD_TEXT) == 0 || strcmp(mime, "UTF8_STRING") == 0;
}

/* Resolves a requested type to the name that the other application advertised. */
static const char *offered_mime(const clipboard_offer *offer, const char *mime)
{
    const char *alias = NULL;
    for (size_t i = 0U; i < offer->count; ++i) {
        if (strcmp(offer->mimes[i], mime) == 0) {
            return offer->mimes[i];
        }
        if (alias == NULL && is_utf8_text(offer->mimes[i])) {
            alias = offer->mimes[i];
        }
    }
    return strcmp(mime, SULFUR_CLIPBOARD_TEXT) == 0 ? alias : NULL;
}

static void destroy_offer(clipboard_offer *offer)
{
    if (offer == NULL) {
        return;
    }
    wl_data_offer_destroy(offer->proxy);
    for (size_t i = 0U; i < offer->count; ++i) {
        free(offer->mimes[i]);
    }
    free(offer->mimes);
    free(offer);
}

static void destroy_source(sulfur_wayland_clipboard *clipboard)
{
    clipboard_source *source = clipboard->source;
    if (source == NULL) {
        return;
    }
    clipboard->source = NULL;
    clipboard->owned = false;
    wl_data_source_destroy(source->proxy);
    sulfur_input_clipboard_selection_release(source->selection);
    free(source);
}

static void end_transfer(clipboard_transfer *transfer)
{
    sulfur_wayland_clipboard *clipboard = transfer->clipboard;
    clipboard_transfer **link = &clipboard->transfers;
    while (*link != transfer) {
        link = &(*link)->next;
    }
    *link = transfer->next;
    if (transfer->source != 0U) {
        (void)sulfur_event_loop_remove_source(clipboard->loop, transfer->source);
    }
    if (transfer->timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(clipboard->loop, transfer->timer);
    }
    (void)close(transfer->fd);
    sulfur_input_clipboard_selection_release(transfer->selection);
    free(transfer);
}

/* Takes ownership of the descriptor, and closes it on failure. */
static clipboard_transfer *begin_transfer(sulfur_wayland_clipboard *clipboard, int fd)
{
    const int flags = fcntl(fd, F_GETFL);
    clipboard_transfer *transfer = flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0
        ? NULL : calloc(1U, sizeof(*transfer));
    if (transfer == NULL) {
        (void)close(fd);
        return NULL;
    }
    *transfer = (clipboard_transfer){.next = clipboard->transfers, .clipboard = clipboard, .fd = fd};
    clipboard->transfers = transfer;
    return transfer;
}

/* Writes without letting a reader that closed its pipe end the process. */
static ssize_t write_quietly(int fd, const void *data, size_t size)
{
    sigset_t pipe_signal, pending, previous;
    (void)sigemptyset(&pipe_signal);
    (void)sigaddset(&pipe_signal, SIGPIPE);
    (void)sigemptyset(&pending);
    (void)sigpending(&pending);
    if (pthread_sigmask(SIG_BLOCK, &pipe_signal, &previous) != 0) {
        errno = EINVAL;
        return -1;
    }
    const ssize_t written = write(fd, data, size);
    const int error = errno;
    if (written < 0 && error == EPIPE && sigismember(&pending, SIGPIPE) == 0) {
        const struct timespec immediately = {0};
        while (sigtimedwait(&pipe_signal, NULL, &immediately) < 0 && errno == EINTR) {
        }
    }
    (void)pthread_sigmask(SIG_SETMASK, &previous, NULL);
    errno = error;
    return written;
}

/* Returns false when the transfer waits for the reader, and otherwise ends it. */
static bool write_transfer(clipboard_transfer *transfer)
{
    while (transfer->size != 0U) {
        const ssize_t written = write_quietly(transfer->fd, transfer->data, transfer->size);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return false;
        }
        if (written <= 0) {
            break;
        }
        transfer->data += written;
        transfer->size -= (size_t)written;
    }
    end_transfer(transfer);
    return true;
}

static sulfur_status write_ready(void *user, uint32_t readiness)
{
    (void)readiness;
    (void)write_transfer(user);
    return SULFUR_STATUS_SUCCESS;
}

static void write_expired(void *user)
{
    clipboard_transfer *transfer = user;
    transfer->timer = 0U;
    end_transfer(transfer);
}

static void finish_read(clipboard_transfer *transfer, sulfur_status status)
{
    sulfur_input_context *input = transfer->clipboard->input;
    const sulfur_input_clipboard_request_id request = transfer->request;
    end_transfer(transfer);
    sulfur_input_clipboard_finish(input, request, status);
}

static sulfur_status read_ready(void *user, uint32_t readiness)
{
    (void)readiness;
    clipboard_transfer *transfer = user;
    unsigned char bytes[READ_BYTES];
    for (;;) {
        const ssize_t count = read(transfer->fd, bytes, sizeof(bytes));
        if (count > 0) {
            const sulfur_status status = sulfur_input_clipboard_receive(transfer->clipboard->input,
                transfer->request, bytes, (size_t)count);
            if (status != SULFUR_STATUS_SUCCESS) {
                finish_read(transfer, status);
                return SULFUR_STATUS_SUCCESS;
            }
        } else if (count == 0) {
            finish_read(transfer, SULFUR_STATUS_SUCCESS);
            return SULFUR_STATUS_SUCCESS;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return SULFUR_STATUS_SUCCESS;
        } else if (errno != EINTR) {
            finish_read(transfer, SULFUR_STATUS_TRANSFER_FAILED);
            return SULFUR_STATUS_SUCCESS;
        }
    }
}

static void source_target(void *data, struct wl_data_source *proxy, const char *mime)
{
    (void)data;
    (void)proxy;
    (void)mime;
}

static const sulfur_input_clipboard_data *find_format(const sulfur_input_clipboard_selection *selection,
    const char *mime)
{
    for (size_t i = 0U; i < selection->count; ++i) {
        if (strcmp(selection->formats[i].mime_type, mime) == 0) {
            return &selection->formats[i];
        }
    }
    return NULL;
}

/* Text is also advertised under the names that applications without the charset type look for. */
static const char *const text_aliases[] = {SULFUR_CLIPBOARD_PLAIN_TEXT, "UTF8_STRING"};

static void source_send(void *data, struct wl_data_source *proxy, const char *mime, int32_t fd)
{
    sulfur_wayland_clipboard *clipboard = data;
    const clipboard_source *source = clipboard->source;
    const sulfur_input_clipboard_data *format = NULL;
    if (source != NULL && source->proxy == proxy) {
        format = find_format(source->selection, mime);
        for (size_t i = 0U; format == NULL && i < sizeof(text_aliases) / sizeof(*text_aliases); ++i) {
            if (strcmp(mime, text_aliases[i]) == 0) {
                format = find_format(source->selection, SULFUR_CLIPBOARD_TEXT);
            }
        }
    }
    if (format == NULL) {
        (void)close(fd);
        return;
    }
    clipboard_transfer *transfer = begin_transfer(clipboard, fd);
    if (transfer == NULL) {
        return;
    }
    transfer->selection = sulfur_input_clipboard_selection_retain(source->selection);
    transfer->data = format->data;
    transfer->size = format->size;
    if (write_transfer(transfer)) {
        return;
    }
    size_t limit;
    uint64_t timeout;
    sulfur_input_clipboard_get_limits(clipboard->input, &limit, &timeout);
    if (sulfur_event_loop_after(clipboard->loop, timeout, write_expired, transfer,
            &transfer->timer) != SULFUR_STATUS_SUCCESS ||
        sulfur_event_loop_add_source(clipboard->loop, fd, SULFUR_EVENT_WRITABLE, NULL, write_ready,
            NULL, transfer, &transfer->source) != SULFUR_STATUS_SUCCESS) {
        end_transfer(transfer);
    }
}

static void source_cancelled(void *data, struct wl_data_source *proxy)
{
    sulfur_wayland_clipboard *clipboard = data;
    if (clipboard->source == NULL || clipboard->source->proxy != proxy) {
        return;
    }
    const bool lost = clipboard->owned;
    destroy_source(clipboard);
    if (lost) {
        sulfur_input_clipboard_select(clipboard->input, NULL, false);
    }
}

static void source_drop_performed(void *data, struct wl_data_source *proxy)
{
    (void)data;
    (void)proxy;
}

static void source_drop_finished(void *data, struct wl_data_source *proxy)
{
    (void)data;
    (void)proxy;
}

static void source_action(void *data, struct wl_data_source *proxy, uint32_t action)
{
    (void)data;
    (void)proxy;
    (void)action;
}

static const struct wl_data_source_listener source_listener = {
    .target = source_target,
    .send = source_send,
    .cancelled = source_cancelled,
    .dnd_drop_performed = source_drop_performed,
    .dnd_finished = source_drop_finished,
    .action = source_action,
};

static void offer_mime(void *data, struct wl_data_offer *proxy, const char *mime)
{
    (void)proxy;
    clipboard_offer *offer = data;
    if (offer->count == MIME_LIMIT) {
        return;
    }
    char **mimes = realloc(offer->mimes, (offer->count + 1U) * sizeof(*mimes));
    if (mimes == NULL) {
        return;
    }
    offer->mimes = mimes;
    mimes[offer->count] = strdup(mime);
    if (mimes[offer->count] != NULL) {
        ++offer->count;
    }
}

static void offer_source_actions(void *data, struct wl_data_offer *proxy, uint32_t actions)
{
    (void)data;
    (void)proxy;
    (void)actions;
}

static void offer_action(void *data, struct wl_data_offer *proxy, uint32_t action)
{
    (void)data;
    (void)proxy;
    (void)action;
}

static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_mime,
    .source_actions = offer_source_actions,
    .action = offer_action,
};

static void device_data_offer(void *data, struct wl_data_device *device, struct wl_data_offer *proxy)
{
    (void)device;
    sulfur_wayland_clipboard *clipboard = data;
    destroy_offer(clipboard->incoming);
    clipboard->incoming = calloc(1U, sizeof(*clipboard->incoming));
    if (clipboard->incoming == NULL) {
        wl_data_offer_destroy(proxy);
        return;
    }
    clipboard->incoming->proxy = proxy;
    (void)wl_data_offer_add_listener(proxy, &offer_listener, clipboard->incoming);
}

/* Sulfur does not accept drops, so an offer that starts a drag is discarded. */
static void device_enter(void *data, struct wl_data_device *device, uint32_t serial,
    struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *proxy)
{
    (void)device;
    (void)serial;
    (void)surface;
    (void)x;
    (void)y;
    (void)proxy;
    sulfur_wayland_clipboard *clipboard = data;
    destroy_offer(clipboard->incoming);
    clipboard->incoming = NULL;
}

static void device_leave(void *data, struct wl_data_device *device)
{
    (void)data;
    (void)device;
}

static void device_motion(void *data, struct wl_data_device *device, uint32_t time,
    wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)device;
    (void)time;
    (void)x;
    (void)y;
}

static void device_drop(void *data, struct wl_data_device *device)
{
    (void)data;
    (void)device;
}

static void publish_offer(sulfur_wayland_clipboard *clipboard)
{
    const clipboard_offer *offer = clipboard->offer;
    sulfur_input_clipboard_selection *selection = NULL;
    if (offer != NULL && offer->count != 0U) {
        sulfur_input_clipboard_data formats[MIME_LIMIT + 1U];
        size_t count = 0U;
        const char *text = offered_mime(offer, SULFUR_CLIPBOARD_TEXT);
        if (text != NULL && strcmp(text, SULFUR_CLIPBOARD_TEXT) != 0) {
            formats[count++] = (sulfur_input_clipboard_data){.mime_type = SULFUR_CLIPBOARD_TEXT};
        }
        for (size_t i = 0U; i < offer->count; ++i) {
            if (strncmp(offer->mimes[i], marker_prefix, sizeof(marker_prefix) - 1U) != 0) {
                formats[count++] = (sulfur_input_clipboard_data){.mime_type = offer->mimes[i]};
            }
        }
        if (count != 0U) {
            selection = sulfur_input_clipboard_selection_create(formats, count);
        }
    }
    sulfur_input_clipboard_select(clipboard->input, selection, false);
    sulfur_input_clipboard_selection_release(selection);
}

static void device_selection(void *data, struct wl_data_device *device, struct wl_data_offer *proxy)
{
    (void)device;
    sulfur_wayland_clipboard *clipboard = data;
    destroy_offer(clipboard->offer);
    clipboard->offer = NULL;
    if (proxy != NULL && clipboard->incoming != NULL && clipboard->incoming->proxy == proxy) {
        clipboard->offer = clipboard->incoming;
        clipboard->incoming = NULL;
    }
    if (clipboard->input == NULL) {
        return;
    }
    const clipboard_source *source = clipboard->source;
    if (source != NULL && clipboard->offer != NULL &&
        offered_mime(clipboard->offer, source->marker) != NULL) {
        if (!clipboard->owned) {
            clipboard->owned = true;
            sulfur_input_clipboard_select(clipboard->input, source->selection, true);
        }
        return;
    }
    clipboard->owned = false;
    publish_offer(clipboard);
}

static const struct wl_data_device_listener device_listener = {
    .data_offer = device_data_offer,
    .enter = device_enter,
    .leave = device_leave,
    .motion = device_motion,
    .drop = device_drop,
    .selection = device_selection,
};

static sulfur_status backend_offer(void *user, sulfur_input_clipboard_selection *selection)
{
    sulfur_wayland_clipboard *clipboard = user;
    if (!clipboard->has_serial) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    uint64_t token[2];
    if (getrandom(token, sizeof(token), 0U) != (ssize_t)sizeof(token)) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    clipboard_source *source = calloc(1U, sizeof(*source));
    if (source == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    source->proxy = wl_data_device_manager_create_data_source(clipboard->manager);
    if (source->proxy == NULL) {
        free(source);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (void)wl_data_source_add_listener(source->proxy, &source_listener, clipboard);
    source->selection = sulfur_input_clipboard_selection_retain(selection);
    (void)snprintf(source->marker, sizeof(source->marker), "%s%016" PRIx64 "%016" PRIx64,
        marker_prefix, token[0], token[1]);
    for (size_t i = 0U; i < selection->count; ++i) {
        wl_data_source_offer(source->proxy, selection->formats[i].mime_type);
    }
    if (find_format(selection, SULFUR_CLIPBOARD_TEXT) != NULL) {
        for (size_t i = 0U; i < sizeof(text_aliases) / sizeof(*text_aliases); ++i) {
            if (find_format(selection, text_aliases[i]) == NULL) {
                wl_data_source_offer(source->proxy, text_aliases[i]);
            }
        }
    }
    wl_data_source_offer(source->proxy, source->marker);
    wl_data_device_set_selection(clipboard->device, source->proxy, clipboard->serial);
    destroy_source(clipboard);
    clipboard->source = source;
    clipboard->owned = true;
    return SULFUR_STATUS_SUCCESS;
}

static void backend_clear(void *user)
{
    destroy_source(user);
}

static sulfur_status backend_request(void *user, sulfur_input_clipboard_request_id id, const char *mime)
{
    sulfur_wayland_clipboard *clipboard = user;
    /* The compositor keeps the offer valid only while the application has keyboard focus. */
    if (clipboard->offer == NULL || !clipboard->focused) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const char *offered = offered_mime(clipboard->offer, mime);
    if (offered == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int descriptors[2];
    if (pipe2(descriptors, O_CLOEXEC) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    wl_data_offer_receive(clipboard->offer->proxy, offered, descriptors[1]);
    (void)close(descriptors[1]);
    clipboard_transfer *transfer = begin_transfer(clipboard, descriptors[0]);
    if (transfer == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    transfer->request = id;
    const sulfur_status status = sulfur_event_loop_add_source(clipboard->loop, transfer->fd,
        SULFUR_EVENT_READABLE, NULL, read_ready, NULL, transfer, &transfer->source);
    if (status != SULFUR_STATUS_SUCCESS) {
        end_transfer(transfer);
    }
    return status;
}

static void backend_cancel(void *user, sulfur_input_clipboard_request_id id)
{
    const sulfur_wayland_clipboard *clipboard = user;
    for (clipboard_transfer *transfer = clipboard->transfers; transfer != NULL; transfer = transfer->next) {
        if (transfer->request == id) {
            end_transfer(transfer);
            return;
        }
    }
}

static const sulfur_input_clipboard_backend clipboard_backend = {
    .offer = backend_offer,
    .clear = backend_clear,
    .request = backend_request,
    .cancel = backend_cancel,
};

sulfur_status sulfur_wayland_clipboard_create(struct wl_data_device_manager *manager,
    struct wl_seat *seat, sulfur_wayland_clipboard **clipboard)
{
    *clipboard = NULL;
    sulfur_wayland_clipboard *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->device = wl_data_device_manager_get_data_device(manager, seat);
    if (created->device == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (void)wl_data_device_add_listener(created->device, &device_listener, created);
    created->manager = manager;
    *clipboard = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_wayland_clipboard_destroy(sulfur_wayland_clipboard *clipboard)
{
    if (clipboard == NULL) {
        return;
    }
    sulfur_wayland_clipboard_detach(clipboard);
    destroy_offer(clipboard->incoming);
    destroy_offer(clipboard->offer);
    if (wl_data_device_get_version(clipboard->device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION) {
        wl_data_device_release(clipboard->device);
    } else {
        wl_data_device_destroy(clipboard->device);
    }
    wl_data_device_manager_destroy(clipboard->manager);
    free(clipboard);
}

sulfur_status sulfur_wayland_clipboard_attach(sulfur_wayland_clipboard *clipboard,
    sulfur_input_context *input, sulfur_event_loop *loop)
{
    const sulfur_status status = sulfur_input_clipboard_attach(input, &clipboard_backend, clipboard);
    if (status == SULFUR_STATUS_SUCCESS) {
        clipboard->input = input;
        clipboard->loop = loop;
        if (clipboard->offer != NULL) {
            publish_offer(clipboard);
        }
    }
    return status;
}

void sulfur_wayland_clipboard_detach(sulfur_wayland_clipboard *clipboard)
{
    if (clipboard->input == NULL) {
        return;
    }
    sulfur_input_clipboard_detach(clipboard->input);
    while (clipboard->transfers != NULL) {
        end_transfer(clipboard->transfers);
    }
    destroy_source(clipboard);
    clipboard->input = NULL;
    clipboard->loop = NULL;
}

void sulfur_wayland_clipboard_note_serial(sulfur_wayland_clipboard *clipboard, uint32_t serial)
{
    if (clipboard != NULL) {
        clipboard->serial = serial;
        clipboard->has_serial = true;
    }
}

void sulfur_wayland_clipboard_set_focus(sulfur_wayland_clipboard *clipboard, bool focused)
{
    if (clipboard != NULL) {
        clipboard->focused = focused;
    }
}
