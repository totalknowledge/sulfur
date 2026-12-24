#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "input/input_internal.h"
#include "window/win32_clipboard.h"

#include <limits.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    TRANSFER_FINISHED = WM_APP,
    OPEN_ATTEMPTS = 5,
    OPEN_DELAY_MS = 5,
};

static const wchar_t clipboard_class[] = L"SulfurClipboard";

/* Another application can take arbitrarily long to render its data, so each read runs on its own
 * thread. The clipboard and the thread each hold a reference, and either can finish first. */
typedef struct clipboard_read {
    struct clipboard_read *next;
    sulfur_input_clipboard_request_id request;
    size_t limit;
    SRWLOCK lock;
    LONG references;
    /* The lock guards the remaining fields. The window is NULL once the read is abandoned. */
    HWND window;
    char *data;
    size_t size;
    sulfur_status status;
    bool finished;
} clipboard_read;

struct sulfur_win32_clipboard {
    HWND window;
    sulfur_input_context *input;
    clipboard_read *reads;
};

static void release_read(clipboard_read *read)
{
    if (InterlockedDecrement(&read->references) == 0) {
        free(read->data);
        free(read);
    }
}

static bool read_abandoned(clipboard_read *read)
{
    AcquireSRWLockShared(&read->lock);
    const bool abandoned = read->window == NULL;
    ReleaseSRWLockShared(&read->lock);
    return abandoned;
}

/* Converts clipboard text to UTF-8 with LF line breaks. */
static sulfur_status decode_text(const WCHAR *text, size_t length, size_t limit, char **data, size_t *size)
{
    length = wcsnlen(text, length);
    /* Each line break shrinks to at least half its units, and each unit needs at least one byte. */
    if (length / 2U > limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    WCHAR *lines = malloc((length + 1U) * sizeof(*lines));
    if (lines == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t count = 0U;
    for (size_t i = 0U; i < length; ++i) {
        if (text[i] != L'\r' || i + 1U == length || text[i + 1U] != L'\n') {
            lines[count++] = text[i];
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (count > limit || count > INT_MAX) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else if (count != 0U) {
        /* An unpaired surrogate becomes U+FFFD, so the result is always valid UTF-8. */
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, lines, (int)count, NULL, 0, NULL, NULL);
        if (bytes <= 0) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
        } else if ((size_t)bytes > limit) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else if ((*data = malloc((size_t)bytes)) == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            *size = (size_t)WideCharToMultiByte(CP_UTF8, 0, lines, (int)count, *data, bytes, NULL, NULL);
        }
    }
    free(lines);
    return status;
}

static sulfur_status read_text(clipboard_read *read, char **data, size_t *size)
{
    while (!OpenClipboard(NULL)) {
        if (read_abandoned(read)) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        Sleep(OPEN_DELAY_MS);
    }
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    const HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *text = memory == NULL ? NULL : GlobalLock(memory);
    if (text != NULL) {
        status = decode_text(text, GlobalSize(memory) / sizeof(*text), read->limit, data, size);
        GlobalUnlock(memory);
    }
    CloseClipboard();
    return status;
}

static unsigned __stdcall read_thread(void *user)
{
    clipboard_read *read = user;
    char *data = NULL;
    size_t size = 0U;
    const sulfur_status status = read_text(read, &data, &size);
    AcquireSRWLockExclusive(&read->lock);
    read->data = data;
    read->size = size;
    read->status = status;
    read->finished = true;
    if (read->window != NULL) {
        (void)PostMessageW(read->window, TRANSFER_FINISHED, 0, 0);
    }
    ReleaseSRWLockExclusive(&read->lock);
    release_read(read);
    return 0U;
}

static void abandon_read(clipboard_read **link)
{
    clipboard_read *read = *link;
    *link = read->next;
    AcquireSRWLockExclusive(&read->lock);
    read->window = NULL;
    ReleaseSRWLockExclusive(&read->lock);
    release_read(read);
}

static void finish_reads(sulfur_win32_clipboard *clipboard)
{
    for (clipboard_read **link = &clipboard->reads; *link != NULL;) {
        clipboard_read *read = *link;
        AcquireSRWLockShared(&read->lock);
        const bool finished = read->finished;
        ReleaseSRWLockShared(&read->lock);
        if (!finished) {
            link = &read->next;
            continue;
        }
        sulfur_status status = read->status;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_input_clipboard_receive(clipboard->input, read->request, read->data, read->size);
        }
        const sulfur_input_clipboard_request_id request = read->request;
        abandon_read(link);
        sulfur_input_clipboard_finish(clipboard->input, request, status);
    }
}

static void update_selection(sulfur_win32_clipboard *clipboard)
{
    if (GetClipboardOwner() == clipboard->window) {
        return;
    }
    sulfur_input_clipboard_selection *selection = NULL;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        const sulfur_input_clipboard_data formats[] = {
            {.mime_type = SULFUR_CLIPBOARD_TEXT}, {.mime_type = SULFUR_CLIPBOARD_PLAIN_TEXT},
        };
        selection = sulfur_input_clipboard_selection_create(formats, sizeof(formats) / sizeof(*formats));
    }
    sulfur_input_clipboard_select(clipboard->input, selection, false);
    sulfur_input_clipboard_selection_release(selection);
}

static LRESULT CALLBACK clipboard_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
    }
    sulfur_win32_clipboard *clipboard = (sulfur_win32_clipboard *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (clipboard != NULL && message == WM_CLIPBOARDUPDATE) {
        update_selection(clipboard);
        return 0;
    }
    if (clipboard != NULL && message == TRANSFER_FINISHED) {
        finish_reads(clipboard);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/* Clipboard listeners briefly hold the clipboard after each change. */
static bool open_clipboard(HWND window)
{
    for (int attempt = 0; attempt < OPEN_ATTEMPTS; ++attempt) {
        if (attempt != 0) {
            Sleep(OPEN_DELAY_MS);
        }
        if (OpenClipboard(window)) {
            return true;
        }
    }
    return false;
}

/* Converts UTF-8 to clipboard text with CRLF line breaks. */
static sulfur_status encode_text(const char *data, size_t size, HGLOBAL *memory)
{
    if (size > INT_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const int length = size == 0U ? 0
        : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, (int)size, NULL, 0);
    if (size != 0U && length <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t breaks = 0U;
    for (size_t i = 0U; i < size; ++i) {
        breaks += data[i] == '\n' && (i == 0U || data[i - 1U] != '\r');
    }
    const size_t total = (size_t)length + breaks;
    *memory = GlobalAlloc(GMEM_MOVEABLE, (total + 1U) * sizeof(WCHAR));
    WCHAR *text = *memory == NULL ? NULL : GlobalLock(*memory);
    if (text == NULL) {
        if (*memory != NULL) {
            GlobalFree(*memory);
        }
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    /* Convert into the end of the buffer, then expand line breaks toward the front. */
    WCHAR *source = text + breaks;
    if (length != 0) {
        (void)MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, (int)size, source, length);
    }
    WCHAR previous = 0;
    size_t written = 0U;
    for (int i = 0; i < length; ++i) {
        const WCHAR unit = source[i];
        if (unit == L'\n' && previous != L'\r') {
            text[written++] = L'\r';
        }
        text[written++] = unit;
        previous = unit;
    }
    text[written] = 0;
    GlobalUnlock(*memory);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status backend_offer(void *user, sulfur_input_clipboard_selection *selection)
{
    const sulfur_win32_clipboard *clipboard = user;
    const sulfur_input_clipboard_data *text = NULL;
    for (size_t i = 0U; i < selection->count; ++i) {
        const sulfur_input_clipboard_data *format = &selection->formats[i];
        if (strcmp(format->mime_type, SULFUR_CLIPBOARD_TEXT) == 0) {
            text = format;
            break;
        }
        if (strcmp(format->mime_type, SULFUR_CLIPBOARD_PLAIN_TEXT) == 0) {
            text = format;
        }
    }
    HGLOBAL memory = NULL;
    if (text != NULL) {
        const sulfur_status status = encode_text(text->data, text->size, &memory);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = SULFUR_STATUS_RESOURCE_BUSY;
    if (open_clipboard(clipboard->window)) {
        /* Windows owns the memory once SetClipboardData accepts it. */
        const bool emptied = EmptyClipboard();
        status = emptied && (memory == NULL || SetClipboardData(CF_UNICODETEXT, memory) != NULL)
            ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
        CloseClipboard();
        if (emptied && status != SULFUR_STATUS_SUCCESS) {
            sulfur_input_clipboard_select(clipboard->input, NULL, false);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && memory != NULL) {
        GlobalFree(memory);
    }
    return status;
}

static void backend_clear(void *user)
{
    const sulfur_win32_clipboard *clipboard = user;
    if (GetClipboardOwner() == clipboard->window && open_clipboard(clipboard->window)) {
        if (GetClipboardOwner() == clipboard->window) {
            EmptyClipboard();
        }
        CloseClipboard();
    }
}

static sulfur_status backend_request(void *user, sulfur_input_clipboard_request_id id, const char *mime)
{
    (void)mime;
    sulfur_win32_clipboard *clipboard = user;
    clipboard_read *read = calloc(1U, sizeof(*read));
    if (read == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint64_t timeout;
    sulfur_input_clipboard_get_limits(clipboard->input, &read->limit, &timeout);
    InitializeSRWLock(&read->lock);
    read->request = id;
    read->window = clipboard->window;
    read->references = 2;
    const uintptr_t thread = _beginthreadex(NULL, 0U, read_thread, read, 0U, NULL);
    if (thread == 0U) {
        free(read);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    CloseHandle((HANDLE)thread);
    read->next = clipboard->reads;
    clipboard->reads = read;
    return SULFUR_STATUS_SUCCESS;
}

static void backend_cancel(void *user, sulfur_input_clipboard_request_id id)
{
    sulfur_win32_clipboard *clipboard = user;
    for (clipboard_read **link = &clipboard->reads; *link != NULL; link = &(*link)->next) {
        if ((*link)->request == id) {
            abandon_read(link);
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

sulfur_status sulfur_win32_clipboard_attach(sulfur_input_context *input, sulfur_win32_clipboard **clipboard)
{
    *clipboard = NULL;
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const WNDCLASSW type = {
        .lpfnWndProc = clipboard_proc, .hInstance = instance, .lpszClassName = clipboard_class,
    };
    if (RegisterClassW(&type) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_win32_clipboard *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->input = input;
    created->window = CreateWindowExW(0, clipboard_class, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                      instance, created);
    if (created->window == NULL) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status status = AddClipboardFormatListener(created->window)
        ? sulfur_input_clipboard_attach(input, &clipboard_backend, created)
        : SULFUR_STATUS_INITIALIZATION_FAILED;
    if (status != SULFUR_STATUS_SUCCESS) {
        DestroyWindow(created->window);
        free(created);
        return status;
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        update_selection(created);
    }
    *clipboard = created;
    return SULFUR_STATUS_SUCCESS;
}

/* Copied text stays on the clipboard, as Windows users expect after an application exits. */
void sulfur_win32_clipboard_detach(sulfur_win32_clipboard *clipboard)
{
    if (clipboard == NULL) {
        return;
    }
    sulfur_input_clipboard_detach(clipboard->input);
    RemoveClipboardFormatListener(clipboard->window);
    DestroyWindow(clipboard->window);
    free(clipboard);
}
