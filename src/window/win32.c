#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellscalingapi.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>

#include "event/event_internal.h"
#include "graphics/graphics_internal.h"
#include "window/win32_clipboard.h"
#include "window/window_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t window_class[] = L"SulfurVulkanWindow";

typedef struct win32_context {
    HINSTANCE instance;
    DWORD thread;
    sulfur_graphics_context *graphics;
    sulfur_input_device_id pointer, keyboard;
    sulfur_win32_clipboard *clipboard;
} win32_context;

typedef struct win32_window {
    HWND hwnd;
    uint64_t selected_display;
    VkInstance instance;
    VkSurfaceKHR surface;
    sulfur_graphics_target *target;
    WINDOWPLACEMENT placement;
    HICON title_icon, application_icon;
    HCURSOR cursor;
    WCHAR high_surrogate;
    POINT pointer;
    unsigned buttons;
    bool tracking, fullscreen, minimized, configured;
    bool placing; /* Sulfur is setting an exact size, so WM_DPICHANGED must not rescale it. */
} win32_window;

static HMONITOR selected_monitor(const win32_window *native);

const sulfur_input_backend sulfur_window_input_backend = SULFUR_INPUT_BACKEND_WIN32;

/* Sulfur windows are per-monitor aware whatever the host process declares. Windows converts sizes
 * to the calling thread's awareness, so every call that reads or sets a window or monitor size,
 * including the ones a Vulkan driver makes, must run under the awareness of the window. */
static void restore_dpi_awareness(const DPI_AWARENESS_CONTEXT *previous)
{
    if (*previous != NULL) {
        SetThreadDpiAwarenessContext(*previous);
    }
}

#define SULFUR_DPI_AWARE_SCOPE \
    __attribute__((cleanup(restore_dpi_awareness), unused)) const DPI_AWARENESS_CONTEXT dpi_scope = \
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)

static void report_status(sulfur_window_context *context, sulfur_status status)
{
    if (context->event_loop != NULL) {
        sulfur_event_loop_report_status(context->event_loop, status);
        context->event_status = SULFUR_STATUS_SUCCESS;
    } else if (context->event_status == SULFUR_STATUS_SUCCESS) {
        context->event_status = status;
    }
}

static bool key_down(int key)
{
    return (GetKeyState(key) & 0x8000) != 0;
}

static uint32_t input_modifiers(void)
{
    return (key_down(VK_SHIFT) ? SULFUR_INPUT_MOD_SHIFT : 0U) |
           (key_down(VK_CONTROL) ? SULFUR_INPUT_MOD_CONTROL : 0U) |
           (key_down(VK_MENU) ? SULFUR_INPUT_MOD_ALT : 0U) |
           ((key_down(VK_LWIN) || key_down(VK_RWIN)) ? SULFUR_INPUT_MOD_SUPER : 0U) |
           ((GetKeyState(VK_CAPITAL) & 1) ? SULFUR_INPUT_MOD_CAPS_LOCK : 0U) |
           ((GetKeyState(VK_NUMLOCK) & 1) ? SULFUR_INPUT_MOD_NUM_LOCK : 0U);
}

static void publish_input(sulfur_window *window, bool keyboard, sulfur_input_event event)
{
    sulfur_window_context *context = window->context;
    win32_context *native = context->native;
    event.device_id = keyboard ? native->keyboard : native->pointer;
    if (context->input == NULL || event.device_id == 0U) {
        return;
    }
    event.window_id = window->confirmed.id;
    event.modifiers = input_modifiers();
    event.native_timestamp = (DWORD)GetMessageTime();
    report_status(context, sulfur_input_publish(context->input, &event));
}

/* Set 1 scan codes share the common Linux input codes used by pane controls.
 * Extended keys use a separate range and are translated individually. */
static unsigned key_code(WPARAM key, LPARAM flags)
{
    unsigned scan = ((unsigned long)flags >> 16U) & 0xffU;
    switch (key) {
    case VK_PAUSE: return 119U;
    case VK_SNAPSHOT: return 99U;
    case VK_F11: return 87U;
    case VK_F12: return 88U;
    case VK_NUMLOCK: return 69U;
    default: break;
    }
    if ((flags & (1L << 24U)) == 0) {
        return scan < 84U ? scan : 0U;
    }
    switch (key) {
    case VK_RETURN: return 96U;
    case VK_CONTROL: return 97U;
    case VK_DIVIDE: return 98U;
    case VK_MENU: return 100U;
    case VK_HOME: return 102U;
    case VK_UP: return 103U;
    case VK_PRIOR: return 104U;
    case VK_LEFT: return 105U;
    case VK_RIGHT: return 106U;
    case VK_END: return 107U;
    case VK_DOWN: return 108U;
    case VK_NEXT: return 109U;
    case VK_INSERT: return 110U;
    case VK_DELETE: return 111U;
    case VK_LWIN: return 125U;
    case VK_RWIN: return 126U;
    case VK_APPS: return 127U;
    default: return 0U;
    }
}

static void publish_text(sulfur_window *window, WCHAR character, LPARAM flags)
{
    win32_window *native = window->native;
    if (character >= 0xd800 && character <= 0xdbff) {
        native->high_surrogate = character;
        return;
    }
    WCHAR characters[2] = {character, 0};
    int count = 1;
    if (native->high_surrogate != 0 && character >= 0xdc00 && character <= 0xdfff) {
        characters[0] = native->high_surrogate;
        characters[1] = character;
        count = 2;
    }
    native->high_surrogate = 0;
    if (character < 0x20 || character == 0x7f) {
        return;
    }
    char text[5] = {0};
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, characters, count,
                           text, sizeof(text) - 1, NULL, NULL) > 0) {
        publish_input(window, true, (sulfur_input_event){
            .kind = SULFUR_INPUT_TEXT_COMMITTED, .control_index = key_code(0, flags),
            .text = text, .text_transaction = true,
        });
    }
}

static void publish_pointer(sulfur_window *window, sulfur_input_event_kind kind,
                            size_t control, double value)
{
    win32_window *native = window->native;
    publish_input(window, false, (sulfur_input_event){
        .kind = kind, .control_index = control, .value = value,
        .x = native->pointer.x, .y = native->pointer.y,
    });
}

static void release_buttons(sulfur_window *window)
{
    win32_window *native = window->native;
    for (unsigned i = 0U; i < 5U; ++i) {
        if ((native->buttons & (1U << i)) != 0U) {
            publish_pointer(window, SULFUR_INPUT_BUTTON_RELEASED, i + 2U, 0.0);
        }
    }
    native->buttons = 0U;
}

static void pointer_button(sulfur_window *window, unsigned button, bool pressed, LPARAM position)
{
    win32_window *native = window->native;
    native->pointer = (POINT){GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (pressed) {
        native->buttons |= 1U << button;
        SetCapture(native->hwnd);
    } else {
        native->buttons &= ~(1U << button);
    }
    publish_pointer(window, pressed ? SULFUR_INPUT_BUTTON_PRESSED : SULFUR_INPUT_BUTTON_RELEASED,
                    button + 2U, pressed ? 1.0 : 0.0);
    if (native->buttons == 0U && GetCapture() == native->hwnd) {
        ReleaseCapture();
    }
}

static DWORD windowed_style(const sulfur_window *window)
{
    if (!window->requested.decorated) {
        return WS_POPUP | (window->requested.resizable ? WS_THICKFRAME : 0U);
    }
    return WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
        (window->requested.resizable ? WS_THICKFRAME | WS_MAXIMIZEBOX : 0U);
}

static DWORD window_style(const sulfur_window *window)
{
    const win32_window *native = window->native;
    return native->fullscreen ? WS_POPUP : windowed_style(window);
}

static UINT window_dpi(HWND hwnd)
{
    const UINT dpi = hwnd == NULL ? GetDpiForSystem() : GetDpiForWindow(hwnd);
    return dpi != 0U ? dpi : USER_DEFAULT_SCREEN_DPI;
}

static bool frame_rect(DWORD style, UINT dpi, uint32_t width, uint32_t height, RECT *rect)
{
    RECT border = {0};
    if (!AdjustWindowRectExForDpi(&border, style, FALSE, 0, dpi)) {
        return false;
    }
    int64_t outer_width = (int64_t)width + border.right - border.left;
    int64_t outer_height = (int64_t)height + border.bottom - border.top;
    if (outer_width > INT_MAX || outer_height > INT_MAX) {
        return false;
    }
    *rect = (RECT){0, 0, (LONG)outer_width, (LONG)outer_height};
    return true;
}

/* Gives a normal (not maximized, minimized or fullscreen) window an exact client size. */
static bool resize_client(sulfur_window *window, uint32_t width, uint32_t height)
{
    win32_window *native = window->native;
    const bool placing = native->placing;
    bool resized = true;
    native->placing = true;
    /* The new size can move the window to a monitor whose DPI gives it a different frame. */
    for (unsigned attempt = 0U; attempt < 2U && resized; ++attempt) {
        const UINT dpi = window_dpi(native->hwnd);
        RECT size;
        resized = frame_rect(windowed_style(window), dpi, width, height, &size) &&
            SetWindowPos(native->hwnd, NULL, 0, 0, size.right, size.bottom,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER);
        if (window_dpi(native->hwnd) == dpi) {
            break;
        }
    }
    native->placing = placing;
    return resized;
}

/* Changes the client size that a maximized, minimized or fullscreen window returns to. */
static bool resize_placement(const sulfur_window *window, WINDOWPLACEMENT *placement,
                             uint32_t width, uint32_t height)
{
    RECT *normal = &placement->rcNormalPosition;
    UINT dpi_x = 0U, dpi_y = 0U;
    if (FAILED(GetDpiForMonitor(MonitorFromRect(normal, MONITOR_DEFAULTTONEAREST),
                                MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) || dpi_x == 0U) {
        dpi_x = USER_DEFAULT_SCREEN_DPI;
    }
    RECT size;
    if (!frame_rect(windowed_style(window), dpi_x, width, height, &size) ||
        (int64_t)normal->left + size.right > INT_MAX || (int64_t)normal->top + size.bottom > INT_MAX) {
        return false;
    }
    normal->right = normal->left + size.right;
    normal->bottom = normal->top + size.bottom;
    return true;
}

static uint32_t limit_size(uint32_t size, uint32_t minimum, uint32_t maximum)
{
    if (size < minimum) {
        return minimum;
    }
    return maximum != 0U && size > maximum ? maximum : size;
}

static void update_size(sulfur_window *window)
{
    win32_window *native = window->native;
    RECT client, outer;
    if (native->minimized || !GetClientRect(native->hwnd, &client) || !GetWindowRect(native->hwnd, &outer) ||
        client.right <= 0 || client.bottom <= 0) {
        return;
    }
    const sulfur_window_information *info = &window->confirmed;
    bool maximized = !native->fullscreen && IsZoomed(native->hwnd);
    bool fallback = native->fullscreen &&
        window->requested.fullscreen_mode == SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
    sulfur_window_fullscreen_mode mode = native->fullscreen
        ? SULFUR_WINDOW_FULLSCREEN_BORDERLESS
        : SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    bool changed = info->width != (uint32_t)client.right || info->height != (uint32_t)client.bottom ||
        info->fullscreen != native->fullscreen || info->maximized != maximized ||
        info->fullscreen_mode != mode || info->exclusive_fullscreen_fallback != fallback;
    window->confirmed.outer_width = (uint32_t)(outer.right - outer.left);
    window->confirmed.outer_height = (uint32_t)(outer.bottom - outer.top);
    sulfur_window_configure(window, (uint32_t)client.right, (uint32_t)client.bottom,
                            native->fullscreen, maximized);
    if (native->configured && changed) {
        report_status(window->context, sulfur_window_publish_event(window, SULFUR_WINDOW_CONFIGURED));
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        sulfur_window *window = create->lpCreateParams;
        win32_window *native = window->native;
        native->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)window);
    }
    sulfur_window *window = (sulfur_window *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (window == NULL) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    win32_window *native = window->native;
    switch (message) {
    case WM_CLOSE:
        report_status(window->context, sulfur_window_request_close(window));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SHOWWINDOW:
        window->confirmed.visible = wparam != 0;
        break;
    case WM_SIZE:
        native->minimized = wparam == SIZE_MINIMIZED;
        update_size(window);
        return 0;
    case WM_DPICHANGED: {
        const RECT *rect = (const RECT *)lparam;
        if (!native->fullscreen && !native->placing) {
            SetWindowPos(hwnd, NULL, rect->left, rect->top, rect->right - rect->left,
                         rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        if (native->fullscreen) {
            break;
        }
        MINMAXINFO *limits = (MINMAXINFO *)lparam;
        sulfur_window_information *info = &window->requested;
        DWORD style = window_style(window);
        UINT dpi = window_dpi(hwnd);
        RECT bounds;
        if (frame_rect(style, dpi, info->min_width, info->min_height, &bounds)) {
            if (info->min_width != 0U) limits->ptMinTrackSize.x = bounds.right;
            if (info->min_height != 0U) limits->ptMinTrackSize.y = bounds.bottom;
        }
        if (frame_rect(style, dpi, info->max_width, info->max_height, &bounds)) {
            if (info->max_width != 0U) limits->ptMaxTrackSize.x = bounds.right;
            if (info->max_height != 0U) limits->ptMaxTrackSize.y = bounds.bottom;
        }
        return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        native->high_surrogate = 0;
        publish_input(window, true, (sulfur_input_event){
            .kind = SULFUR_INPUT_FOCUS_CHANGED, .focused = message == WM_SETFOCUS,
        });
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        unsigned key = key_code(wparam, lparam);
        bool released = message == WM_KEYUP || message == WM_SYSKEYUP;
        if (key != 0U) {
            publish_input(window, true, (sulfur_input_event){
                .kind = released ? SULFUR_INPUT_KEY_RELEASED :
                    (lparam & (1L << 30U)) != 0 ? SULFUR_INPUT_KEY_REPEATED : SULFUR_INPUT_KEY_PRESSED,
                .control_index = key, .value = released ? 0.0 : 1.0,
            });
        }
        break;
    }
    case WM_CHAR:
        publish_text(window, (WCHAR)wparam, lparam);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && native->cursor != NULL) {
            SetCursor(native->cursor);
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        native->pointer = (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (!native->tracking) {
            TRACKMOUSEEVENT track = {.cbSize = sizeof(track), .dwFlags = TME_LEAVE, .hwndTrack = hwnd};
            native->tracking = TrackMouseEvent(&track);
            publish_pointer(window, SULFUR_INPUT_POINTER_ENTERED, 0U, 0.0);
        }
        publish_pointer(window, SULFUR_INPUT_POINTER_MOVED, 0U, 0.0);
        return 0;
    case WM_MOUSELEAVE:
        native->tracking = false;
        publish_pointer(window, SULFUR_INPUT_POINTER_LEFT, 0U, 0.0);
        return 0;
    case WM_CAPTURECHANGED:
        release_buttons(window);
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        pointer_button(window, 0U, message == WM_LBUTTONDOWN, lparam);
        return 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        pointer_button(window, 1U, message == WM_RBUTTONDOWN, lparam);
        return 0;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        pointer_button(window, 2U, message == WM_MBUTTONDOWN, lparam);
        return 0;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
        pointer_button(window, GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? 3U : 4U,
                       message == WM_XBUTTONDOWN, lparam);
        return TRUE;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (ScreenToClient(hwnd, &point)) {
            native->pointer = point;
            publish_pointer(window, SULFUR_INPUT_SCROLLED, message == WM_MOUSEWHEEL ? 0U : 1U,
                            (double)GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA *
                            (message == WM_MOUSEWHEEL ? 1.0 : -1.0));
        }
        return 0;
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        native->hwnd = NULL;
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

sulfur_status sulfur_window_backend_context_init(sulfur_window_context *context)
{
    win32_context *native = calloc(1U, sizeof(*native));
    if (native == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    native->instance = GetModuleHandleW(NULL);
    native->thread = GetCurrentThreadId();
    WNDCLASSW type = {
        .lpfnWndProc = window_proc, .hInstance = native->instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW),
        .lpszClassName = window_class,
    };
    if (RegisterClassW(&type) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        free(native);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status status = sulfur_graphics_context_create(&native->graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        context->native = native;
    } else {
        free(native);
    }
    return status;
}

sulfur_status sulfur_window_backend_context_destroy(sulfur_window_context *context)
{
    win32_context *native = context->native;
    if (native == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_graphics_context_destroy(native->graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        free(native);
        context->native = NULL;
    }
    return status;
}

static sulfur_graphics_target *pane_target(sulfur_pane *pane)
{
    win32_window *native = pane->window->native;
    return native->target;
}

static void pane_cursor(sulfur_pane *pane, bool horizontal, bool active)
{
    win32_window *native = pane->window->native;
    native->cursor = active ? LoadCursorW(NULL, horizontal ? IDC_SIZEWE : IDC_SIZENS) : NULL;
    SetCursor(native->cursor != NULL ? native->cursor : LoadCursorW(NULL, IDC_ARROW));
}

sulfur_status sulfur_window_backend_create(sulfur_window *window, const sulfur_window_configuration *config)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_context *context = window->context->native;
    if (context->thread != GetCurrentThreadId()) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config->decoration_mode == SULFUR_WINDOW_DECORATION_SULFUR ||
        config->decoration_mode == SULFUR_WINDOW_DECORATION_LIBDECOR) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    WCHAR title[sizeof(window->requested.title)];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, config->title, -1,
                            title, sizeof(title) / sizeof(*title)) == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    win32_window *native = calloc(1U, sizeof(*native));
    if (native == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    window->native = native;
    window->pane_target = pane_target;
    window->pane_cursor = pane_cursor;
    window->confirmed.decorated = config->decorated;
    window->confirmed.decoration_mode = config->decoration_mode;
    window->confirmed.decoration_provider = config->decorated
        ? SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR : SULFUR_WINDOW_DECORATION_PROVIDER_NONE;
    DWORD style = window_style(window);
    RECT dimensions;
    bool valid = frame_rect(style, window_dpi(NULL), config->width, config->height, &dimensions);
    HWND hwnd = valid ? CreateWindowExW(0, window_class, title, style,
        CW_USEDEFAULT, CW_USEDEFAULT, dimensions.right, dimensions.bottom, NULL, NULL,
        context->instance, window) : NULL;
    if (hwnd == NULL) {
        return valid ? SULFUR_STATUS_INITIALIZATION_FAILED : SULFUR_STATUS_INVALID_RANGE;
    }
    /* Windows picks the monitor, whose DPI can differ from the system DPI used above. */
    if (window_dpi(hwnd) != window_dpi(NULL) && !resize_client(window, config->width, config->height)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }

    sulfur_graphics_native graphics;
    sulfur_status status = sulfur_graphics_get_native(context->graphics, &graphics);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    native->instance = graphics.instance;
    const VkWin32SurfaceCreateInfoKHR surface = {
        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = context->instance, .hwnd = hwnd,
    };
    if (vkCreateWin32SurfaceKHR(graphics.instance, &surface, NULL, &native->surface) != VK_SUCCESS) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    status = sulfur_graphics_target_create(context->graphics, native->surface, &native->target);
    if (status == SULFUR_STATUS_SUCCESS && config->fullscreen) {
        status = sulfur_window_backend_set_fullscreen(window);
    }
    if (status == SULFUR_STATUS_SUCCESS && config->visible) {
        status = sulfur_window_backend_set_visible(window, true);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    update_size(window);
    native->configured = true;
    return sulfur_window_publish_event(window, SULFUR_WINDOW_CONFIGURED);
}

static void stop_target(sulfur_graphics_target *target)
{
    if (target != NULL) {
        target->closing = true;
        sulfur_graphics_target_cancel_frame(target);
    }
}

void sulfur_window_backend_stop(sulfur_window *window)
{
    win32_window *native = window->native;
    if (native == NULL) {
        return;
    }
    if (native->tracking) {
        publish_pointer(window, SULFUR_INPUT_POINTER_LEFT, 0U, 0.0);
        native->tracking = false;
    }
    release_buttons(window);
    if (native->hwnd != NULL && GetCapture() == native->hwnd) {
        ReleaseCapture();
    }
    if (native->hwnd != NULL && GetFocus() == native->hwnd) {
        publish_input(window, true, (sulfur_input_event){.kind = SULFUR_INPUT_FOCUS_CHANGED});
    }
    stop_target(native->target);
    for (size_t i = 0U; i < window->pane_count; ++i) {
        stop_target(window->panes[i]->buffer_target);
    }
}

sulfur_status sulfur_window_backend_destroy(sulfur_window *window)
{
    win32_window *native = window->native;
    if (native == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_graphics_target_destroy_checked(&native->target);
    if (native->target != NULL) {
        return status;
    }
    if (native->surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(native->instance, native->surface, NULL);
        native->surface = VK_NULL_HANDLE;
    }
    if (native->hwnd != NULL && !DestroyWindow(native->hwnd)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (native->title_icon != NULL) DestroyIcon(native->title_icon);
    if (native->application_icon != NULL) DestroyIcon(native->application_icon);
    free(native);
    window->native = NULL;
    return status;
}

static sulfur_status pump(sulfur_window_context *context, bool wait)
{
    win32_context *native = context->native;
    if (GetCurrentThreadId() != native->thread) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (wait && context->event_status == SULFUR_STATUS_SUCCESS &&
        MsgWaitForMultipleObjectsEx(0U, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            for (size_t i = 0U; i < context->window_count; ++i) {
                report_status(context, sulfur_window_request_close(context->windows[i]));
            }
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    sulfur_status status = context->event_status;
    context->event_status = SULFUR_STATUS_SUCCESS;
    return status;
}

sulfur_status sulfur_window_backend_poll(sulfur_window_context *context)
{
    return pump(context, false);
}

sulfur_status sulfur_window_backend_wait(sulfur_window_context *context)
{
    return pump(context, true);
}

sulfur_status sulfur_window_backend_attach_event_loop(sulfur_window_context *context,
    sulfur_event_loop *loop, sulfur_event_source *source)
{
    win32_context *native = context->native;
    if (GetCurrentThreadId() != native->thread || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *source = 0U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_backend_detach_event_loop(sulfur_window_context *context)
{
    win32_context *native = context->native;
    return GetCurrentThreadId() == native->thread ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_window_backend_attach_input(sulfur_window_context *context)
{
    win32_context *native = context->native;
    sulfur_input_control keys[128] = {0};
    for (size_t i = 0U; i < sizeof(keys) / sizeof(*keys); ++i) {
        keys[i] = (sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = (uint32_t)i, .maximum = 1.0};
    }
    sulfur_input_device_information info = {
        .backend = SULFUR_INPUT_BACKEND_WIN32, .classification = SULFUR_INPUT_CLASS_KEYBOARD,
        .name = "Windows keyboard", .seat_id = 1U, .logical_source = true,
    };
    sulfur_status status = sulfur_input_device_register(context->input, &info, keys,
        sizeof(keys) / sizeof(*keys), &native->keyboard);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_input_control pointer[] = {
        {.kind = SULFUR_INPUT_CONTROL_RELATIVE_AXIS, .native_code = 8},
        {.kind = SULFUR_INPUT_CONTROL_RELATIVE_AXIS, .native_code = 6},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 272, .maximum = 1.0},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 273, .maximum = 1.0},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 274, .maximum = 1.0},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 275, .maximum = 1.0},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 276, .maximum = 1.0},
    };
    info.classification = SULFUR_INPUT_CLASS_POINTER;
    info.name = "Windows pointer";
    status = sulfur_input_device_register(context->input, &info, pointer,
        sizeof(pointer) / sizeof(*pointer), &native->pointer);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_win32_clipboard_attach(context->input, &native->clipboard) : status;
}

void sulfur_window_backend_detach_input(sulfur_window_context *context)
{
    win32_context *native = context->native;
    sulfur_win32_clipboard_detach(native->clipboard);
    native->clipboard = NULL;
    if (native->pointer != 0U) {
        report_status(context, sulfur_input_device_remove(context->input, native->pointer));
        native->pointer = 0U;
    }
    if (native->keyboard != 0U) {
        report_status(context, sulfur_input_device_remove(context->input, native->keyboard));
        native->keyboard = 0U;
    }
}

sulfur_status sulfur_window_backend_set_title(sulfur_window *window)
{
    win32_window *native = window->native;
    WCHAR title[sizeof(window->requested.title)];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, window->requested.title, -1,
                            title, sizeof(title) / sizeof(*title)) == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SetWindowTextW(native->hwnd, title) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

static bool apply_style(sulfur_window *window)
{
    win32_window *native = window->native;
    DWORD style = window_style(window);
    DWORD state = WS_VISIBLE | WS_MINIMIZE;
    if (!native->fullscreen) state |= WS_MAXIMIZE;
    style |= (DWORD)GetWindowLongW(native->hwnd, GWL_STYLE) & state;
    SetLastError(ERROR_SUCCESS);
    return SetWindowLongW(native->hwnd, GWL_STYLE, (LONG)style) != 0 ||
           GetLastError() == ERROR_SUCCESS;
}

sulfur_status sulfur_window_backend_set_resizable(sulfur_window *window)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    return apply_style(window) &&
        SetWindowPos(native->hwnd, NULL, 0, 0, 0, 0,
            SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE)
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

sulfur_status sulfur_window_backend_set_visible(sulfur_window *window, bool visible)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    const bool maximize = visible && window->requested.maximized && !native->fullscreen;
    const int command = visible ? (maximize ? SW_SHOWMAXIMIZED : SW_SHOW) : SW_HIDE;
    ShowWindow(native->hwnd, command);
    /* The launcher can override the first ShowWindow call with its startup state. */
    if ((IsWindowVisible(native->hwnd) != 0) != visible || (maximize && !IsZoomed(native->hwnd))) {
        ShowWindow(native->hwnd, command);
    }
    window->confirmed.visible = IsWindowVisible(native->hwnd) != 0;
    return window->confirmed.visible == visible ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

sulfur_status sulfur_window_get_fullscreen_capabilities(
    const sulfur_window_context *context,
    sulfur_window_fullscreen_capabilities *capabilities)
{
    if (context == NULL || context->native == NULL || capabilities == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *capabilities = (sulfur_window_fullscreen_capabilities){
        .borderless_supported = true,
        .exclusive_supported = false,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_backend_set_fullscreen(sulfur_window *window)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    bool fullscreen = window->requested.fullscreen;
    if (native->fullscreen == fullscreen) {
        if (fullscreen) {
            update_size(window);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (fullscreen) {
        MONITORINFO monitor = {.cbSize = sizeof(monitor)};
        native->placement.length = sizeof(native->placement);
        HMONITOR monitor_handle = selected_monitor(native);
        if (!GetWindowPlacement(native->hwnd, &native->placement) ||
            !GetMonitorInfoW(monitor_handle, &monitor)) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        if (!window->confirmed.visible && window->requested.maximized) {
            native->placement.showCmd = SW_SHOWMAXIMIZED;
        }
        native->fullscreen = true;
        RECT rect = monitor.rcMonitor;
        if (!apply_style(window) || !SetWindowPos(native->hwnd, HWND_TOP,
            rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
            SWP_FRAMECHANGED | SWP_NOACTIVATE)) {
            native->fullscreen = false;
            (void)apply_style(window);
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
    } else {
        native->fullscreen = false;
        WINDOWPLACEMENT placement = native->placement;
        if (!window->confirmed.visible) {
            placement.showCmd = SW_HIDE;
        } else if (placement.showCmd != SW_SHOWMAXIMIZED) {
            placement.showCmd = SW_SHOWNORMAL;
        }
        native->placing = true;
        const bool restored = apply_style(window) && SetWindowPlacement(native->hwnd, &placement);
        native->placing = false;
        if (!restored) {
            native->fullscreen = true;
            (void)apply_style(window);
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        /* The size limits can have changed while the window was fullscreen. */
        const sulfur_window_information *info = &window->requested;
        RECT client;
        if (!IsZoomed(native->hwnd) && GetClientRect(native->hwnd, &client) &&
            client.right > 0 && client.bottom > 0) {
            const uint32_t width = limit_size((uint32_t)client.right, info->min_width, info->max_width);
            const uint32_t height = limit_size((uint32_t)client.bottom, info->min_height, info->max_height);
            if (width != (uint32_t)client.right || height != (uint32_t)client.bottom) {
                (void)resize_client(window, width, height);
            }
        }
    }
    update_size(window);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_backend_set_maximized(sulfur_window *window)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    if (native->fullscreen) {
        native->placement.showCmd = window->requested.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    } else if (window->confirmed.visible) {
        ShowWindow(native->hwnd, window->requested.maximized ? SW_MAXIMIZE : SW_RESTORE);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_backend_minimize(sulfur_window *window)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    if (window->confirmed.visible) {
        ShowWindow(native->hwnd, SW_MINIMIZE);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_backend_restore(sulfur_window *window)
{
    SULFUR_DPI_AWARE_SCOPE;
    win32_window *native = window->native;
    if (window->confirmed.visible) {
        ShowWindow(native->hwnd, SW_RESTORE);
        update_size(window);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_icon(sulfur_window *window, const sulfur_image *image, bool title)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    HICON icon = NULL;
    if (image != NULL) {
        sulfur_image_information info;
        const uint8_t *rgba;
        sulfur_status status = sulfur_image_get_information(image, &info);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_image_get_pixels(image, &rgba);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (info.color_encoding != SULFUR_IMAGE_COLOR_SRGB) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if ((uint64_t)info.width * info.height > INT_MAX / 4U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        BITMAPINFO bitmap = {.bmiHeader = {
            .biSize = sizeof(BITMAPINFOHEADER), .biWidth = (LONG)info.width,
            .biHeight = -(LONG)info.height, .biPlanes = 1, .biBitCount = 32,
        }};
        void *bits = NULL;
        HBITMAP color = CreateDIBSection(NULL, &bitmap, DIB_RGB_COLORS, &bits, NULL, 0);
        HBITMAP mask = CreateBitmap((int)info.width, (int)info.height, 1, 1, NULL);
        if (color != NULL && mask != NULL) {
            for (uint32_t y = 0U; y < info.height; ++y) {
                const uint8_t *src = rgba + y * info.stride;
                uint8_t *dst = (uint8_t *)bits + (size_t)y * info.width * 4U;
                for (uint32_t x = 0U; x < info.width; ++x, src += 4, dst += 4) {
                    dst[0] = (uint8_t)((src[2] * src[3] + 127U) / 255U);
                    dst[1] = (uint8_t)((src[1] * src[3] + 127U) / 255U);
                    dst[2] = (uint8_t)((src[0] * src[3] + 127U) / 255U);
                    dst[3] = src[3];
                }
            }
            ICONINFO icon_info = {.fIcon = TRUE, .hbmMask = mask, .hbmColor = color};
            icon = CreateIconIndirect(&icon_info);
        }
        if (color != NULL) DeleteObject(color);
        if (mask != NULL) DeleteObject(mask);
        if (icon == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    win32_window *native = window->native;
    HICON *slot = title ? &native->title_icon : &native->application_icon;
    SendMessageW(native->hwnd, WM_SETICON, title ? ICON_SMALL : ICON_BIG, (LPARAM)icon);
    if (*slot != NULL) DestroyIcon(*slot);
    *slot = icon;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_set_title_icon(sulfur_window *window, const sulfur_image *image)
{
    return set_icon(window, image, true);
}

sulfur_status sulfur_window_set_application_icon(sulfur_window *window, const sulfur_image *image)
{
    return set_icon(window, image, false);
}

sulfur_status sulfur_window_context_get_graphics(sulfur_window_context *context,
                                                 sulfur_graphics_context **graphics)
{
    if (context == NULL || context->native == NULL || graphics == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    win32_context *native = context->native;
    *graphics = native->graphics;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_frame_begin(sulfur_window *window, sulfur_graphics_target **target)
{
    SULFUR_DPI_AWARE_SCOPE;
    if (window == NULL || window->native == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = NULL;
    win32_window *native = window->native;
    if (window->confirmed.close_requested || native->minimized) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_window_begin_content(window, native->target);
    if (status == SULFUR_STATUS_SUCCESS) {
        *target = native->target;
    }
    return status;
}

sulfur_status sulfur_window_frame_present(sulfur_window *window, bool *presented)
{
    SULFUR_DPI_AWARE_SCOPE;
    if (presented == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *presented = false;
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    win32_window *native = window->native;
    if (native->minimized) {
        sulfur_graphics_target_cancel_frame(native->target);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_window_record_empty_frame(native->target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_present_result(native->target, presented);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_reap_panes(window);
    }
    return status;
}

enum { WIN32_MAX_MONITORS = 64 };

typedef struct monitor_list {
    HMONITOR handles[WIN32_MAX_MONITORS];
    size_t count;
} monitor_list;

static uint64_t monitor_id(HMONITOR handle)
{
    MONITORINFOEXW info = {.cbSize = sizeof(info)};
    if (handle == NULL || !GetMonitorInfoW(handle, (MONITORINFO *)&info)) {
        return 0U;
    }
    uint64_t hash = 14695981039346656037ULL;
    for (const WCHAR *cursor = info.szDevice; *cursor != 0; ++cursor) {
        hash ^= (uint64_t)*cursor;
        hash *= 1099511628211ULL;
    }
    return hash == 0U ? 1U : hash;
}

static BOOL CALLBACK collect_monitor(HMONITOR handle, HDC dc, LPRECT rect, LPARAM data)
{
    (void)dc;
    (void)rect;
    monitor_list *list = (monitor_list *)data;
    if (list->count < WIN32_MAX_MONITORS) {
        list->handles[list->count++] = handle;
    }
    return TRUE;
}

static bool list_monitors(monitor_list *list)
{
    list->count = 0U;
    return EnumDisplayMonitors(NULL, NULL, collect_monitor, (LPARAM)list) != 0;
}

static HMONITOR find_monitor(uint64_t id)
{
    monitor_list list = {0};
    if (id == 0U || !list_monitors(&list)) {
        return NULL;
    }
    for (size_t index = 0U; index < list.count; ++index) {
        if (monitor_id(list.handles[index]) == id) {
            return list.handles[index];
        }
    }
    return NULL;
}

static HMONITOR selected_monitor(const win32_window *native)
{
    HMONITOR selected = find_monitor(native->selected_display);
    if (selected != NULL) {
        return selected;
    }
    return MonitorFromWindow(native->hwnd, MONITOR_DEFAULTTONEAREST);
}

static uint32_t monitor_scale(HMONITOR handle)
{
    UINT dpi_x = 0U;
    UINT dpi_y = 0U;
    if (SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) && dpi_x != 0U) {
        uint32_t scale = (dpi_x + 48U) / 96U;
        return scale == 0U ? 1U : scale;
    }
    return 1U;
}

size_t sulfur_window_display_count(const sulfur_window_context *context)
{
    monitor_list list = {0};
    if (context == NULL || context->native == NULL || !list_monitors(&list)) {
        return 0U;
    }
    return list.count;
}

sulfur_status sulfur_window_get_display(const sulfur_window_context *context, size_t index,
                                        sulfur_window_display_information *info)
{
    SULFUR_DPI_AWARE_SCOPE;
    if (context == NULL || context->native == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    monitor_list list = {0};
    if (!list_monitors(&list)) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (index >= list.count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    MONITORINFOEXW monitor = {.cbSize = sizeof(monitor)};
    if (!GetMonitorInfoW(list.handles[index], (MONITORINFO *)&monitor)) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    *info = (sulfur_window_display_information){
        .id = monitor_id(list.handles[index]),
        .mode_width = (uint32_t)(monitor.rcMonitor.right - monitor.rcMonitor.left),
        .mode_height = (uint32_t)(monitor.rcMonitor.bottom - monitor.rcMonitor.top),
        .scale = monitor_scale(list.handles[index]),
    };
    WideCharToMultiByte(CP_UTF8, 0, monitor.szDevice, -1, info->name, (int)sizeof(info->name), NULL, NULL);
    DISPLAY_DEVICEW device = {.cb = sizeof(device)};
    if (EnumDisplayDevicesW(monitor.szDevice, 0, &device, 0)) {
        WideCharToMultiByte(CP_UTF8, 0, device.DeviceString, -1, info->description,
                            (int)sizeof(info->description), NULL, NULL);
    }
    if (info->description[0] == '\0') {
        memcpy(info->description, info->name, sizeof(info->name));
    }
    DEVMODEW mode = {.dmSize = sizeof(mode)};
    if (EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1U) {
        info->refresh_millihz = mode.dmDisplayFrequency * 1000U;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_set_fullscreen_display(sulfur_window *window, uint64_t display_id)
{
    SULFUR_DPI_AWARE_SCOPE;
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (display_id != 0U && find_monitor(display_id) == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    win32_window *native = window->native;
    native->selected_display = display_id;
    if (!native->fullscreen) {
        return SULFUR_STATUS_SUCCESS;
    }
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    HMONITOR target = selected_monitor(native);
    if (!GetMonitorInfoW(target, &monitor)) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    RECT rect = monitor.rcMonitor;
    return SetWindowPos(native->hwnd, HWND_TOP, rect.left, rect.top, rect.right - rect.left,
                        rect.bottom - rect.top, SWP_NOACTIVATE)
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

sulfur_status sulfur_window_request_size(sulfur_window *window, uint32_t width, uint32_t height)
{
    SULFUR_DPI_AWARE_SCOPE;
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    win32_window *native = window->native;
    const sulfur_window_information *info = &window->requested;
    if (width == 0U || height == 0U || width < info->min_width || height < info->min_height ||
        (info->max_width != 0U && width > info->max_width) ||
        (info->max_height != 0U && height > info->max_height)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_graphics_target_has_active_frame(native->target)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    RECT size;
    if (!frame_rect(windowed_style(window), window_dpi(native->hwnd), width, height, &size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (native->fullscreen) {
        if (!resize_placement(window, &native->placement, width, height)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } else if (IsZoomed(native->hwnd) || IsIconic(native->hwnd)) {
        WINDOWPLACEMENT placement = {.length = sizeof(placement)};
        if (!GetWindowPlacement(native->hwnd, &placement)) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        if (!resize_placement(window, &placement, width, height)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        placement.showCmd = !IsWindowVisible(native->hwnd) ? SW_HIDE :
            IsIconic(native->hwnd) ? SW_SHOWMINNOACTIVE : SW_SHOWMAXIMIZED;
        if (!SetWindowPlacement(native->hwnd, &placement)) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
    } else if (!resize_client(window, width, height)) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    window->requested.width = window->requested.logical_width = width;
    window->requested.height = window->requested.logical_height = height;
    window->requested.framebuffer_width = width;
    window->requested.framebuffer_height = height;
    update_size(window);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_set_presentation_preference(sulfur_window *window,
    sulfur_graphics_presentation_preference preference)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    win32_window *native = window->native;
    sulfur_status status = sulfur_graphics_target_set_presentation_preference(native->target, preference);
    if (status == SULFUR_STATUS_SUCCESS) {
        report_status(window->context, sulfur_window_publish_event(window, SULFUR_WINDOW_CONFIGURED));
    }
    return status;
}

sulfur_status sulfur_window_get_presentation_information(const sulfur_window *window,
    sulfur_graphics_presentation_information *info)
{
    if (window == NULL || window->native == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const win32_window *native = window->native;
    return sulfur_graphics_target_get_presentation_information(native->target, info);
}
