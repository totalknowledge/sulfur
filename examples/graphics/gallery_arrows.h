#ifndef SULFUR_GALLERY_ARROWS_H
#define SULFUR_GALLERY_ARROWS_H

#include <string.h>
#include <sulfur/format.h>
#include <sulfur/ui/button.h>

static inline sulfur_status gallery_arrow_button(sulfur_ui_button *button, bool previous, sulfur_visual **artwork)
{
    static const char *const arrows[] = {
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M5 12h14m-6-6 6 6-6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M19 12H5m6-6-6 6 6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
    };
    const char *svg = arrows[previous];
    sulfur_status status = sulfur_visual_load_memory(svg, strlen(svg), NULL, artwork);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_icon(sulfur_ui_button_control(button), *artwork, 22, 22);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_content_layout(button, SULFUR_UI_CONTENT_IMAGE_ONLY);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_alignment(button, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER);
    }
    return status;
}

#endif
