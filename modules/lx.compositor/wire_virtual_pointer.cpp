module;

// zwlr_virtual_pointer_manager_v1 v2 (wlr-virtual-pointer-unstable-v1.xml, wlr-protocols): a
// pointer a client creates — the pointer sibling of zwp_virtual_keyboard_v1, and what wlrctl
// and wayvnc's input path speak (ADR-007 Part 6). Part of the protocol wire split; shared
// declarations live in the :wire partition (wire.cppm), the compositor's entries it calls in
// :protocols (protocol_context::virtual_pointer_*), the delivery in :input_router.
//
// Each request becomes the matching lx::input event and goes through the pointer path a
// device's takes — the seat position, pointer constraints, the cursor, the window manager's
// hit-test, focus and implicit grab, the router's serials and frames — but is never user
// activity (I2): it resumes no idle notification, wakes no dark display, and a press does
// not ping the client it reached (as a virtual keyboard's keys).
//
//   motion                      the seat moves by (dx, dy); the focus gets `wl_pointer.motion`
//                               and a frame — only when the 1/256-px position it last heard
//                               changed, else nothing
//   motion_absolute             (x / x_extent, y / y_extent) of the box the pointer maps
//                               onto: the output it was created for (create_virtual_pointer_
//                               with_output), else the layout's bounding box; an extent of 0
//                               drops the request; kept on the outputs like a device's
//   button                      as a device's; any non-zero state is a press
//   axis, axis_discrete,        pending until `frame`: per axis the latest request wins
//   axis_stop, axis_source      (a stop clears the value, a value clears the stop). A value
//                               of 0 with no steps is the axis's stop, as wlroots reads a
//                               zero-valued axis event
//   frame                       one `wl_pointer.frame`: one `axis_source` (the requested one,
//                               else `wheel`), then per axis `axis_value120` / `axis_discrete`
//                               and `axis`, or `axis_stop`; an empty frame is still a frame
//   destroy                     a button still held is released to the focus, with a serial
//
// Every error of the protocol:
//   zwlr_virtual_pointer_v1.invalid_axis          axis / axis_stop / axis_discrete above
//                                                 horizontal (1)
//   zwlr_virtual_pointer_v1.invalid_axis_source  axis_source above wheel_tilt (3)
// Both are fatal to the client. The seat argument is a suggestion: Lumen has one seat. A
// session pause releases what the pointer holds like any held button (the window manager's
// seat-wide release), with no event from here. No per-request allocation or log.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>

#include <wayland-server.h>
#ifdef LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1
#include "wlr-virtual-pointer-unstable-v1-server-protocol.h"
#define LUMEN_HAS_VIRTUAL_POINTER 1
#endif

module lx.compositor;

import std;

import lx.foundation;
import lx.wayland.server;
import lx.input;
import :output;
import :input_router;
import :wire;

namespace lx::compositor::wire {

#ifdef LUMEN_HAS_VIRTUAL_POINTER

namespace {

/// One zwlr_virtual_pointer_v1. Allocated per request, freed with the object.
struct vp_obj {
    wl_resource* resource = nullptr;
    /// The output it maps onto: by slot and id (a slot is reused by a later output; the id
    /// never is). No slot, or an output since gone: the layout's box.
    int output_slot = -1;
    lx::output_id output_id{};
    /// Buttons it holds (evdev codes): released to the focus when it goes.
    forwarded_keys held{};
    /// The axis requests waiting for `frame`.
    pointer_axis_batch pending{};
};

[[nodiscard]] vp_obj* vp_from(wl_resource* r) {
    return r ? static_cast<vp_obj*>(wl_resource_get_user_data(r)) : nullptr;
}

/// The compositor's entries are installed: it has a router and a seat — only then is the
/// global advertised.
[[nodiscard]] bool hooked() {
    return g_ctx && g_ctx->virtual_pointer_motion && g_ctx->virtual_pointer_button &&
           g_ctx->virtual_pointer_axis;
}

/// The layout box `motion_absolute` maps onto.
[[nodiscard]] lx::rect2i vp_box(const vp_obj* vp) {
    auto* om = g_ctx ? g_ctx->outputs : nullptr;
    if (!om)
        return {};
    if (vp->output_slot >= 0 && om->slot_live(static_cast<unsigned>(vp->output_slot)) &&
        om->slot_state(static_cast<unsigned>(vp->output_slot)).id == vp->output_id)
        return om->slot_state(static_cast<unsigned>(vp->output_slot)).logical_rect();
    // No output asked for, or an output that is gone (its slot empty or reused).
    return layout_bounds(*om);
}

/// The scroll source for a wire value at most wheel_tilt.
[[nodiscard]] lx::input::axis_source axis_source_of(uint32_t source) {
    switch (source) {
    case WL_POINTER_AXIS_SOURCE_FINGER:
        return lx::input::axis_source::finger;
    case WL_POINTER_AXIS_SOURCE_CONTINUOUS:
        return lx::input::axis_source::continuous;
    case WL_POINTER_AXIS_SOURCE_WHEEL_TILT:
        return lx::input::axis_source::wheel_tilt;
    default:
        return lx::input::axis_source::wheel;
    }
}

void vp_motion(struct wl_client*, struct wl_resource* r, uint32_t time, wl_fixed_t dx,
               wl_fixed_t dy) {
    if (!vp_from(r) || !hooked())
        return;
    lx::input::pointer_motion_event e{};
    e.dx = wl_fixed_to_double(dx);
    e.dy = wl_fixed_to_double(dy);
    e.time_ms = time;
    g_ctx->virtual_pointer_motion(g_ctx->virtual_pointer_user, e, {});
}

void vp_motion_absolute(struct wl_client*, struct wl_resource* r, uint32_t time, uint32_t x,
                        uint32_t y, uint32_t x_extent, uint32_t y_extent) {
    // Nothing to map onto.
    if (x_extent == 0 || y_extent == 0)
        return;
    vp_obj* vp = vp_from(r);
    if (!vp || !hooked())
        return;
    lx::input::pointer_motion_event e{};
    e.absolute = true;
    // Normalised to the box, in doubles: wayvnc's x * INT32_MAX over INT32_MAX is exact, and
    // no product is taken in 32 bits.
    e.x = static_cast<double>(x) / static_cast<double>(x_extent);
    e.y = static_cast<double>(y) / static_cast<double>(y_extent);
    e.time_ms = time;
    g_ctx->virtual_pointer_motion(g_ctx->virtual_pointer_user, e, vp_box(vp));
}

void vp_button(struct wl_client*, struct wl_resource* r, uint32_t time, uint32_t button,
               uint32_t state) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    // Any non-zero state is a press (wlroots).
    const bool pressed = state != 0;
    if (pressed)
        vp->held.set(button);
    else
        vp->held.clear(button);
    if (!hooked())
        return;
    lx::input::pointer_button_event e{};
    e.evdev_code = button;
    e.pressed = pressed;
    e.time_ms = time;
    g_ctx->virtual_pointer_button(g_ctx->virtual_pointer_user, e);
}

/// The pending record of axis `axis` (validated), reset for the request about to fill it.
pointer_axis_batch::axis& vp_axis_slot(vp_obj* vp, uint32_t axis) {
    // wl_pointer.axis numbers vertical 0 and horizontal 1: the array's own indices.
    pointer_axis_batch::axis& a = vp->pending.axes[axis];
    a = {};
    return a;
}

void vp_axis(struct wl_client*, struct wl_resource* r, uint32_t time, uint32_t axis,
             wl_fixed_t value) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    if (axis > WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
        wl_resource_post_error(r, ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS,
                               "axis %u is not a wl_pointer.axis", axis);
        return;
    }
    // A later request on an axis replaces the earlier.
    pointer_axis_batch::axis& a = vp_axis_slot(vp, axis);
    a.value = wl_fixed_to_double(value);
    // A zero value is that axis's stop: wlroots reads a zero-valued axis event as one.
    a.stop = a.value == 0.0;
    a.value_valid = !a.stop;
    a.time_ms = time;
}

void vp_frame(struct wl_client*, struct wl_resource* r) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    // Whatever it holds goes out now, as one frame; the next request starts a new one.
    const pointer_axis_batch batch = vp->pending;
    vp->pending = {};
    if (hooked())
        g_ctx->virtual_pointer_axis(g_ctx->virtual_pointer_user, batch);
}

void vp_axis_source(struct wl_client*, struct wl_resource* r, uint32_t source) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    if (source > WL_POINTER_AXIS_SOURCE_WHEEL_TILT) {
        wl_resource_post_error(r, ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS_SOURCE,
                               "axis source %u is not a wl_pointer.axis_source", source);
        return;
    }
    vp->pending.has_source = true;
    vp->pending.source = axis_source_of(source);
}

void vp_axis_stop(struct wl_client*, struct wl_resource* r, uint32_t time, uint32_t axis) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    if (axis > WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
        wl_resource_post_error(r, ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS,
                               "axis %u is not a wl_pointer.axis", axis);
        return;
    }
    // A stop replaces a value waiting on the axis.
    pointer_axis_batch::axis& a = vp_axis_slot(vp, axis);
    a.stop = true;
    a.time_ms = time;
}

void vp_axis_discrete(struct wl_client*, struct wl_resource* r, uint32_t time, uint32_t axis,
                      wl_fixed_t value, int32_t discrete) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    if (axis > WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
        wl_resource_post_error(r, ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS,
                               "axis %u is not a wl_pointer.axis", axis);
        return;
    }
    pointer_axis_batch::axis& a = vp_axis_slot(vp, axis);
    a.value = wl_fixed_to_double(value);
    a.discrete = static_cast<double>(discrete);
    // A value of 0 with no steps is a stop; with steps it is a notch of no length.
    a.stop = a.value == 0.0 && discrete == 0;
    a.value_valid = !a.stop;
    a.time_ms = time;
}

void vp_destroy_resource(wl_resource* r) {
    vp_obj* vp = vp_from(r);
    if (!vp)
        return;
    // A button it still holds is released to the focus, as an unplugged mouse's is — by the
    // virtual pointer's own hand, so with no activity. Stamped now: nothing in the request
    // that ends it carries a time. (The axes still pending go with it: a frame that never
    // came delivers nothing.)
    if (vp->held.any() && hooked()) {
        const auto now_ms =
            static_cast<unsigned>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count());
        // Every held code, not a capped snapshot: a client may hold arbitrary codes
        // (held.set accepts any evdev code), and only codes 0x110..0x14f drive the window
        // manager's button_mask_ — a BTN_LEFT missed here wedges the implicit grab. The
        // hook does not re-enter this object (no dispatch mid-destroy), so releasing
        // inside the walk is safe, as the keyboard's to_im_ release does.
        vp->held.for_each([&](unsigned code) {
            lx::input::pointer_button_event e{};
            e.evdev_code = code;
            e.pressed = false;
            e.time_ms = now_ms;
            g_ctx->virtual_pointer_button(g_ctx->virtual_pointer_user, e);
        });
    }
    delete vp;
}

const struct zwlr_virtual_pointer_v1_interface vp_impl = {
    .motion = &vp_motion,
    .motion_absolute = &vp_motion_absolute,
    .button = &vp_button,
    .axis = &vp_axis,
    .frame = &vp_frame,
    .axis_source = &vp_axis_source,
    .axis_stop = &vp_axis_stop,
    .axis_discrete = &vp_axis_discrete,
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

void vpm_create(struct wl_client* client, struct wl_resource* manager, struct wl_resource*,
                struct wl_resource* output, uint32_t id) {
    wl_resource* res = wl_resource_create(client, &zwlr_virtual_pointer_v1_interface,
                                          wl_resource_get_version(manager), id);
    auto* vp = res ? new (std::nothrow) vp_obj{} : nullptr;
    if (!vp) {
        if (res)
            wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    vp->resource = res;
    // No output asked for: the layout. One that is not live any more (an inert object, its
    // global since removed) has no slot, so it is the layout for that pointer too.
    if (output)
        vp->output_slot = output_resource_slot(output);
    if (vp->output_slot >= 0)
        vp->output_id = g_ctx->outputs->slot_state(static_cast<unsigned>(vp->output_slot)).id;
    wl_resource_set_implementation(res, &vp_impl, vp, &vp_destroy_resource);
}

void vpm_create_plain(struct wl_client* client, struct wl_resource* manager,
                      struct wl_resource* seat, uint32_t id) {
    vpm_create(client, manager, seat, nullptr, id);
}

const struct zwlr_virtual_pointer_manager_v1_interface vpm_impl = {
    .create_virtual_pointer = &vpm_create_plain,
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
    .create_virtual_pointer_with_output = &vpm_create,
};

} // namespace

void bind_virtual_pointer_manager(wayland::client_connection& client, unsigned id, int version) {
    if (!g_ctx)
        return;
    auto res =
        wayland::resource::create(client, &zwlr_virtual_pointer_manager_v1_interface, version, id);
    if (res)
        res.set_implementation(&vpm_impl, g_ctx, nullptr);
}

#else

// Without the protocol's glue nothing here is linked from another unit: no global is
// advertised, so no pointer is ever created, and the compositor's hooks are
// `protocol_context`'s own, called by nobody. (wire_relative_pointer.cpp keeps a stub for
// the one function of it the compositor calls; this unit has none such.)

#endif

} // namespace lx::compositor::wire
