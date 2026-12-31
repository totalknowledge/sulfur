#include "ui/ui_internal.h"

#include <stdatomic.h>
#include <stdlib.h>

static void link_changed(void *user, bool notify)
{
    sulfur_ui_pane_changed(((sulfur_ui_pane_link *)user)->context, notify);
}

/* The pane has already unlinked the watch. */
static void link_pane_destroyed(void *user)
{
    sulfur_ui_pane_link *link = user;
    sulfur_ui_pane_link **slot = &link->context->pane_links;
    while (*slot != link) {
        slot = &(*slot)->next;
    }
    *slot = link->next;
    free(link);
}

void sulfur_ui_pane_links_destroy(sulfur_ui_context *context)
{
    while (context->pane_links != NULL) {
        sulfur_ui_pane_link *link = context->pane_links;
        sulfur_pane_lifetime **slot = &link->pane->lifetime;
        while (*slot != &link->watch) {
            slot = &(*slot)->next;
        }
        *slot = link->watch.next;
        link_pane_destroyed(link);
    }
}

static sulfur_ui_pane_link *link_pane(sulfur_ui_context *context, sulfur_pane *pane)
{
    for (sulfur_ui_pane_link *link = context->pane_links; link != NULL; link = link->next) {
        if (link->pane == pane) {
            return link;
        }
    }
    sulfur_ui_pane_link *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return NULL;
    }
    *created = (sulfur_ui_pane_link){
        .watch = {.next = pane->lifetime, .destroyed = link_pane_destroyed, .user = created,
            .changed = link_changed},
        .next = context->pane_links, .context = context, .pane = pane,
    };
    pane->lifetime = &created->watch;
    context->pane_links = created;
    return created;
}

static sulfur_status draw_backgrounds(sulfur_pane *pane, sulfur_graphics_target *target);

/* Siblings go back to front: by stacking order, and by position where that is equal. */
static sulfur_status draw_child_backgrounds(const sulfur_pane *pane, sulfur_graphics_target *target)
{
    int64_t drawn = INT64_MIN;
    for (;;) {
        int64_t order = INT64_MAX;
        for (size_t i = 0U; i < pane->child_count; ++i) {
            const sulfur_pane *child = pane->children[i].child.pane;
            if (child != NULL && child->stacking_order > drawn && child->stacking_order < order) {
                order = child->stacking_order;
            }
        }
        if (order == INT64_MAX) {
            return SULFUR_STATUS_SUCCESS;
        }
        for (size_t i = 0U; i < pane->child_count; ++i) {
            sulfur_pane *child = pane->children[i].child.pane;
            if (child != NULL && child->stacking_order == order) {
                sulfur_status status = draw_backgrounds(child, target);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
        drawn = order;
    }
}

static sulfur_status draw_backgrounds(sulfur_pane *pane, sulfur_graphics_target *target)
{
    if (pane->frame_serial != 0U || !sulfur_pane_layout_visible(pane)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_pane_draw_background(pane, target);
    return status == SULFUR_STATUS_SUCCESS ? draw_child_backgrounds(pane, target) : status;
}

/* The detached pane tree a control was laid out in, if the interface has to draw it: modals and
   viewports draw theirs, and window and virtual panes have their own frames. */
static sulfur_pane *detached_root(const sulfur_ui_control *control)
{
    sulfur_pane *root = control->layout_parent != NULL ? control->layout_parent : control->decoration_host;
    if (root == NULL || control->viewport_owner != NULL || sulfur_ui_control_modal(control) != NULL) {
        return NULL;
    }
    while (root->parent != NULL) {
        root = root->parent;
    }
    return root->window == NULL && root->virtual_target == NULL ? root : NULL;
}

sulfur_status sulfur_ui_pane_link_draw(const sulfur_ui_pane_link *link, sulfur_graphics_target *target,
    float scale)
{
    static _Atomic uint64_t passes;
    const uint64_t pass = atomic_fetch_add_explicit(&passes, 1U, memory_order_relaxed) + 1U;
    sulfur_ui_context *context = link->context;
    sulfur_status status = draw_child_backgrounds(link->pane, target);
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < context->control_count; ++i) {
        sulfur_pane *root = detached_root(context->controls[i]);
        if (root != NULL && root->background_pass != pass) {
            root->background_pass = pass;
            status = draw_backgrounds(root, target);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || link->draw == NULL) {
        return status;
    }
    sulfur_mat4f mapping;
    float clip[4];
    status = sulfur_graphics_get_mapping(target, &mapping);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_clip(target, &clip[0], &clip[1], &clip[2], &clip[3]);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = link->draw(context, target, scale, link->user);
    sulfur_status restored = sulfur_graphics_set_mapping(target, mapping);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restored;
    }
    restored = sulfur_graphics_set_clip(target, clip[0], clip[1], clip[2], clip[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

sulfur_status sulfur_ui_render_pane(sulfur_ui_context *context, sulfur_pane *pane,
    sulfur_ui_draw_function draw, void *user, bool *redrawn)
{
    if (redrawn != NULL) {
        *redrawn = false;
    }
    if (context == NULL || pane == NULL || context->config.graphics == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!sulfur_pane_layout_visible(pane) || pane->bounds.width == 0U || pane->bounds.height == 0U) {
        /* The link stays behind the revision, so the pane is drawn again once it can be seen. */
        sulfur_ui_mark_clean(context);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_pane_link *link = link_pane(context, pane);
    if (link == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const bool window_pane = pane->window != NULL;
    const double offset_x = window_pane ? context->config.origin_x - pane->bounds.x : 0.0;
    const double offset_y = window_pane ? context->config.origin_y - pane->bounds.y : 0.0;
    if (link->revision == context->revision && link->frame_serial == pane->frame_serial &&
        link->offset_x == offset_x && link->offset_y == offset_y && link->draw == draw && link->user == user) {
        status = sulfur_pane_frame_reuse(pane);
        if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            return status;
        }
    }
    link->offset_x = offset_x;
    link->offset_y = offset_y;
    link->draw = draw;
    link->user = user;
    link->revision = 0U;

    sulfur_graphics_target *target = NULL;
    status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint64_t serial = pane->frame_serial;
    status = sulfur_ui_render_link(context, target,
        window_pane ? (float)pane->window->confirmed.display_scale : 1.0f, link);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_pane_frame_cancel(pane);
        return status;
    }
    const uint64_t revision = context->drawn_revision;
    status = sulfur_pane_frame_end(pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_mark_dirty(context);
        sulfur_ui_notify_dirty(context);
        return status;
    }
    link->revision = revision;
    link->frame_serial = serial;
    if (redrawn != NULL) {
        *redrawn = true;
    }
    return SULFUR_STATUS_SUCCESS;
}
