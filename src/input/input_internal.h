#ifndef SULFUR_INPUT_INTERNAL_H
#define SULFUR_INPUT_INTERNAL_H

#include <sulfur/input.h>

#define SULFUR_CLIPBOARD_TEXT "text/plain;charset=utf-8"
#define SULFUR_CLIPBOARD_PLAIN_TEXT "text/plain"

/* An immutable set of clipboard formats, shared by reference on the owner thread.
 * Formats of another application's selection carry only a MIME type. */
typedef struct sulfur_input_clipboard_selection {
    size_t references;
    size_t count;
    sulfur_input_clipboard_data *formats;
} sulfur_input_clipboard_selection;

/* Connects Input to a system clipboard. All calls run on the owner thread. */
typedef struct sulfur_input_clipboard_backend {
    /* Publishes a selection. On failure the previous selection stays current. */
    sulfur_status (*offer)(void *user, sulfur_input_clipboard_selection *selection);
    void (*clear)(void *user);
    /* Starts a transfer that ends in sulfur_input_clipboard_finish. It must not block. */
    sulfur_status (*request)(void *user, sulfur_input_clipboard_request_id id, const char *mime_type);
    void (*cancel)(void *user, sulfur_input_clipboard_request_id id);
} sulfur_input_clipboard_backend;

sulfur_input_clipboard_selection *sulfur_input_clipboard_selection_create(
    const sulfur_input_clipboard_data *formats, size_t count);
sulfur_input_clipboard_selection *sulfur_input_clipboard_selection_retain(
    sulfur_input_clipboard_selection *selection);
void sulfur_input_clipboard_selection_release(sulfur_input_clipboard_selection *selection);

sulfur_status sulfur_input_clipboard_attach(sulfur_input_context *context,
    const sulfur_input_clipboard_backend *backend, void *user);
void sulfur_input_clipboard_detach(sulfur_input_context *context);

/* Reports the current system selection, or NULL when the clipboard is empty. */
void sulfur_input_clipboard_select(sulfur_input_context *context,
    sulfur_input_clipboard_selection *selection, bool owned);

/* Appends transferred bytes within the payload and retained-memory limits. */
sulfur_status sulfur_input_clipboard_receive(sulfur_input_context *context,
    sulfur_input_clipboard_request_id id, const void *data, size_t size);
void sulfur_input_clipboard_finish(sulfur_input_context *context,
    sulfur_input_clipboard_request_id id, sulfur_status status);
void sulfur_input_clipboard_get_limits(const sulfur_input_context *context,
    size_t *payload_limit, uint64_t *timeout_nanoseconds);

#endif
