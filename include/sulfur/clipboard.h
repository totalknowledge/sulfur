#ifndef SULFUR_CLIPBOARD_H
#define SULFUR_CLIPBOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/event.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_input_context sulfur_input_context;
typedef uint64_t sulfur_input_clipboard_request_id;

typedef struct sulfur_input_clipboard_data {
    const char *mime_type;
    const void *data;
    size_t size;
} sulfur_input_clipboard_data;

typedef enum sulfur_input_clipboard_status {
    SULFUR_INPUT_CLIPBOARD_IDLE,
    SULFUR_INPUT_CLIPBOARD_PENDING,
    SULFUR_INPUT_CLIPBOARD_COMPLETE,
    SULFUR_INPUT_CLIPBOARD_FAILED,
    SULFUR_INPUT_CLIPBOARD_CANCELLED,
} sulfur_input_clipboard_status;

typedef enum sulfur_input_clipboard_event_kind {
    SULFUR_INPUT_CLIPBOARD_AVAILABILITY_CHANGED,
    SULFUR_INPUT_CLIPBOARD_SELECTION_CHANGED,
    SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST,
    SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE,
    SULFUR_INPUT_CLIPBOARD_TRANSFER_FAILED,
    SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED,
} sulfur_input_clipboard_event_kind;

typedef struct sulfur_input_clipboard_event {
    sulfur_input_clipboard_event_kind kind;
    sulfur_input_clipboard_request_id request_id;
    uint64_t window_id;
    const char *mime_type;
    const void *data;
    size_t size;
    sulfur_status status;
    uint64_t monotonic_ns;
} sulfur_input_clipboard_event;

extern const sulfur_event_type sulfur_input_clipboard_event_type;

sulfur_status sulfur_input_clipboard_set_limits(sulfur_input_context *context,
    size_t payload_limit, size_t simultaneous_limit,
    size_t retained_memory_limit, uint64_t timeout_nanoseconds);
/* With a window attached to Input, these functions use the system clipboard. An offer returns
 * SULFUR_STATUS_RESOURCE_BUSY, and changes nothing, before the first input event on Wayland or
 * while another application holds the Windows clipboard. Windows exchanges only text types. */
sulfur_status sulfur_input_clipboard_offer(sulfur_input_context *context,
    uint64_t window_id, const sulfur_input_clipboard_data *formats,
    size_t format_count, const char *mime_type,
    const void *data, size_t size);
/* Removes this application's offer. Another application's selection is left alone. */
sulfur_status sulfur_input_clipboard_clear(sulfur_input_context *context,
                                                 uint64_t window_id);
/* Does not wait for data from another application. A DATA_COMPLETE, TRANSFER_FAILED or
 * TRANSFER_CANCELLED event with the request ID reports the result. */
sulfur_status sulfur_input_clipboard_request(sulfur_input_context *context,
    uint64_t window_id, const char *mime_type,
    sulfur_input_clipboard_request_id *request_id);
sulfur_status sulfur_input_clipboard_cancel(sulfur_input_context *context,
    sulfur_input_clipboard_request_id request_id);
sulfur_status sulfur_input_clipboard_query(const sulfur_input_context *context,
    uint64_t window_id, bool *available,
    const char **mime_types, size_t mime_capacity, size_t *mime_count);
sulfur_status sulfur_input_clipboard_get_status(const sulfur_input_context *context,
    sulfur_input_clipboard_request_id request_id,
    sulfur_input_clipboard_status *status);

#ifdef __cplusplus
}
#endif

#endif
