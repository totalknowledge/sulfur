#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "input/input_internal.h"
#include "window/win32_clipboard.h"

#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

typedef struct observed {
    unsigned counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED + 1];
    char *data;
    size_t size;
} observed;

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    sulfur_win32_clipboard *clipboard;
    observed seen;
} fixture;

static sulfur_event_flow observe(const void *payload, void *user)
{
    observed *seen = user;
    const sulfur_input_clipboard_event *event = payload;
    ++seen->counts[event->kind];
    if (event->kind == SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE) {
        free(seen->data);
        seen->data = calloc(event->size + 1U, 1U);
        if (seen->data != NULL && event->size != 0U) {
            memcpy(seen->data, event->data, event->size);
        }
        seen->size = event->size;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void pump(fixture *test, unsigned milliseconds)
{
    const ULONGLONG end = GetTickCount64() + milliseconds;
    do {
        CHECK(sulfur_event_loop_wait_timeout(test->loop, 5000000U) == SULFUR_STATUS_SUCCESS);
        CHECK(sulfur_event_loop_dispatch(test->loop, 0U, NULL) == SULFUR_STATUS_SUCCESS);
    } while (GetTickCount64() < end);
}

/* Stands in for another application: a window on its own thread that can render slowly. */
typedef struct other_application {
    HANDLE ready;
    HWND window;
    const WCHAR *text;
    DWORD delay;
} other_application;

static bool open_clipboard(HWND window)
{
    for (int i = 0; i < 100; ++i) {
        if (OpenClipboard(window)) {
            return true;
        }
        Sleep(5);
    }
    return false;
}

static HGLOBAL global_text(const WCHAR *text)
{
    const size_t size = (wcslen(text) + 1U) * sizeof(*text);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    memcpy(GlobalLock(memory), text, size);
    GlobalUnlock(memory);
    return memory;
}

static LRESULT CALLBACK other_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    other_application *other = (other_application *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_APP) {
        if (!open_clipboard(window)) {
            return 0;
        }
        EmptyClipboard();
        SetClipboardData(CF_UNICODETEXT, other->delay == 0U ? global_text(other->text) : NULL);
        CloseClipboard();
        return 1;
    }
    if (message == WM_RENDERFORMAT) {
        Sleep(other->delay);
        SetClipboardData(CF_UNICODETEXT, global_text(other->text));
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static unsigned __stdcall other_thread(void *user)
{
    other_application *other = user;
    const WNDCLASSW type = {
        .lpfnWndProc = other_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"OtherApplication",
    };
    RegisterClassW(&type);
    other->window = CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, type.hInstance, NULL);
    SetWindowLongPtrW(other->window, GWLP_USERDATA, (LONG_PTR)other);
    SetEvent(other->ready);
    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        DispatchMessageW(&message);
    }
    return 0U;
}

static void copy_elsewhere(fixture *test, other_application *other, const WCHAR *text, DWORD delay)
{
    other->text = text;
    other->delay = delay;
    CHECK(SendMessageW(other->window, WM_APP, 0, 0) == 1);
    pump(test, 50U);
}

static sulfur_input_clipboard_status request_status(fixture *test, sulfur_input_clipboard_request_id request)
{
    sulfur_input_clipboard_status status = SULFUR_INPUT_CLIPBOARD_IDLE;
    CHECK(sulfur_input_clipboard_get_status(test->input, request, &status) == SULFUR_STATUS_SUCCESS);
    return status;
}

static sulfur_input_clipboard_status paste(fixture *test, unsigned milliseconds)
{
    sulfur_input_clipboard_request_id request = 0U;
    CHECK(sulfur_input_clipboard_request(test->input, 1U, SULFUR_CLIPBOARD_TEXT, &request) == SULFUR_STATUS_SUCCESS);
    const ULONGLONG end = GetTickCount64() + milliseconds;
    while (request_status(test, request) == SULFUR_INPUT_CLIPBOARD_PENDING && GetTickCount64() < end) {
        pump(test, 1U);
    }
    pump(test, 1U);
    return request_status(test, request);
}

static void check_system_text(const WCHAR *expected)
{
    CHECK(open_clipboard(NULL));
    const HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *text = memory == NULL ? NULL : GlobalLock(memory);
    CHECK(text != NULL && wcscmp(text, expected) == 0);
    if (text != NULL) {
        GlobalUnlock(memory);
    }
    CloseClipboard();
}

int main(void)
{
    fixture test = {0};
    other_application other = {.ready = CreateEventW(NULL, FALSE, FALSE, NULL)};
    const HANDLE thread = (HANDLE)_beginthreadex(NULL, 0U, other_thread, &other, 0U, NULL);
    WaitForSingleObject(other.ready, INFINITE);
    CHECK(sulfur_event_context_create(NULL, &test.events) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_event_loop_create(test.events, NULL, &test.loop) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_input_context_create(&test.input) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_input_attach_event_loop(test.input, test.loop) == SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    CHECK(sulfur_event_on(test.events, &sulfur_input_clipboard_event_type, 0, observe, &test.seen,
        &subscription) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_win32_clipboard_attach(test.input, &test.clipboard) == SULFUR_STATUS_SUCCESS);
    if (failures != 0) {
        return EXIT_FAILURE;
    }

    /* Sulfur to another application. */
    const char mixed[] = "h\xC3\xA9llo\n\xF0\x9F\x8E\x84\r\nend\n";
    CHECK(sulfur_input_clipboard_offer(test.input, 1U, NULL, 0U, SULFUR_CLIPBOARD_TEXT, mixed,
        sizeof(mixed) - 1U) == SULFUR_STATUS_SUCCESS);
    check_system_text(L"h\u00E9llo\r\n\xD83C\xDF84\r\nend\r\n");
    pump(&test, 50U);
    CHECK(test.seen.counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST] == 0U);
    CHECK(paste(&test, 1000U) == SULFUR_INPUT_CLIPBOARD_COMPLETE);
    CHECK(test.seen.size == sizeof(mixed) - 1U && memcmp(test.seen.data, mixed, sizeof(mixed) - 1U) == 0);

    /* Another application to Sulfur. */
    copy_elsewhere(&test, &other, L"\u6771\u4EAC\r\n\xD83C\xDF84\nlast", 0U);
    CHECK(test.seen.counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST] == 1U);
    CHECK(paste(&test, 2000U) == SULFUR_INPUT_CLIPBOARD_COMPLETE);
    CHECK(strcmp(test.seen.data, "\xE6\x9D\xB1\xE4\xBA\xAC\n\xF0\x9F\x8E\x84\nlast") == 0);
    copy_elsewhere(&test, &other, L"", 0U);
    CHECK(paste(&test, 2000U) == SULFUR_INPUT_CLIPBOARD_COMPLETE);
    CHECK(test.seen.size == 0U);

    /* An application that renders slowly does not block the request. */
    copy_elsewhere(&test, &other, L"slow", 300U);
    sulfur_input_clipboard_request_id request = 0U;
    const ULONGLONG start = GetTickCount64();
    CHECK(sulfur_input_clipboard_request(test.input, 1U, SULFUR_CLIPBOARD_TEXT, &request) == SULFUR_STATUS_SUCCESS);
    CHECK(GetTickCount64() - start < 150U);
    pump(&test, 50U);
    CHECK(request_status(&test, request) == SULFUR_INPUT_CLIPBOARD_PENDING);
    pump(&test, 600U);
    CHECK(request_status(&test, request) == SULFUR_INPUT_CLIPBOARD_COMPLETE);
    CHECK(strcmp(test.seen.data, "slow") == 0);

    /* Limits and timeout. */
    CHECK(sulfur_input_clipboard_set_limits(test.input, 4U, 4U, 64U, 100000000U) == SULFUR_STATUS_SUCCESS);
    copy_elsewhere(&test, &other, L"large", 0U);
    CHECK(paste(&test, 2000U) == SULFUR_INPUT_CLIPBOARD_FAILED);
    copy_elsewhere(&test, &other, L"late", 400U);
    CHECK(paste(&test, 300U) == SULFUR_INPUT_CLIPBOARD_FAILED);
    pump(&test, 500U);
    CHECK(test.seen.counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_FAILED] == 2U);

    /* Clearing leaves another application's copy, and removes Sulfur's own. */
    copy_elsewhere(&test, &other, L"keep", 0U);
    CHECK(sulfur_input_clipboard_clear(test.input, 1U) == SULFUR_STATUS_SUCCESS);
    check_system_text(L"keep");
    CHECK(sulfur_input_clipboard_offer(test.input, 1U, NULL, 0U, SULFUR_CLIPBOARD_TEXT, "gone", 4U) ==
        SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_input_clipboard_clear(test.input, 1U) == SULFUR_STATUS_SUCCESS);
    CHECK(!IsClipboardFormatAvailable(CF_UNICODETEXT));
    pump(&test, 50U);
    bool available = true;
    size_t count = 0U;
    CHECK(sulfur_input_clipboard_query(test.input, 1U, &available, NULL, 0U, &count) == SULFUR_STATUS_SUCCESS);
    CHECK(!available);

    /* Detaching with a read in flight cancels it, and copied text outlives the application. */
    CHECK(sulfur_input_clipboard_set_limits(test.input, 64U, 4U, 256U, 2000000000U) == SULFUR_STATUS_SUCCESS);
    copy_elsewhere(&test, &other, L"slow", 200U);
    CHECK(sulfur_input_clipboard_request(test.input, 1U, SULFUR_CLIPBOARD_TEXT, &request) == SULFUR_STATUS_SUCCESS);
    sulfur_win32_clipboard_detach(test.clipboard);
    CHECK(request_status(&test, request) == SULFUR_INPUT_CLIPBOARD_CANCELLED);
    pump(&test, 400U);
    CHECK(sulfur_win32_clipboard_attach(test.input, &test.clipboard) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_input_clipboard_offer(test.input, 1U, NULL, 0U, SULFUR_CLIPBOARD_PLAIN_TEXT, "stays", 5U) ==
        SULFUR_STATUS_SUCCESS);
    sulfur_win32_clipboard_detach(test.clipboard);
    check_system_text(L"stays");

    PostMessageW(other.window, WM_QUIT, 0, 0);
    PostThreadMessageW(GetWindowThreadProcessId(other.window, NULL), WM_QUIT, 0, 0);
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    CloseHandle(other.ready);
    free(test.seen.data);
    sulfur_input_context_destroy(test.input);
    sulfur_event_loop_destroy(test.loop);
    sulfur_event_context_destroy(test.events);
    if (failures == 0) {
        puts("Windows clipboard exchange passed");
    }
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
