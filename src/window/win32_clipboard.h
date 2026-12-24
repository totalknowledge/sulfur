#ifndef SULFUR_WIN32_CLIPBOARD_H
#define SULFUR_WIN32_CLIPBOARD_H

#include <sulfur/input.h>

typedef struct sulfur_win32_clipboard sulfur_win32_clipboard;

/* Connects Input to the Windows clipboard. Both calls run on the thread that pumps messages. */
sulfur_status sulfur_win32_clipboard_attach(sulfur_input_context *input, sulfur_win32_clipboard **clipboard);
void sulfur_win32_clipboard_detach(sulfur_win32_clipboard *clipboard);

#endif
