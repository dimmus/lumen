module;

// tablet-unstable-v2, version 1 (roadmap 2026-12-04 survey, owner approved tablet-v2
// first, 2026-12-09): drawing tablets, their tools and their pads, captured by lx.input's
// tablet sink, served to every client — sandboxed ones included, like the pointer
// protocols (a drawing app in a sandbox uses the tablet like any other client; nothing
// here is shared state another client could steer).
//
// Wiring: lx.input delivers `tablet_added` once per device (its descriptor), then
// `tablet_tool` / `tablet_pad` per event. Position events drive the pointer like an
// absolute device's motion first (compositor_impl::on_input_tablet_tool), so the cursor
// and the pointer focus follow the pen; proximity latches the surface and the client
// the pointer focus names (`pointer_focus` / `pointer_focus_client`), the way a gesture
// latches at begin (wire_gestures.cppm) — and the latch follows the pointer focus on every
// tool event (the pad's on every pad event), so a pen that crosses onto another surface
// mid-stroke re-latches there without waiting for a new hardware proximity: the old
// client is closed out (releases, proximity_out, frame) and the new one gets the XML's
// re-entry burst (proximity_in, the still-down tip and buttons, motion, frame).
// Surface-local coordinates are the pointer's own on the latched surface (the router's —
// the position wl_pointer.motion carried for the same hardware report). A client muted
// for not answering pings gets nothing, like its wl_pointer.motion
// (wire_relative_pointer.cppm).
//
// Device and tool objects are per seat: each zwp_tablet_seat_v2 carries its own tablet,
// pad and tool objects (wlroots' per-seat-client lists), announced through that seat
// alone — a client's second get_tablet_seat binds fresh objects on the new seat and
// never hears its first seat's ids again (they are server-allocated; libwayland-client
// reserves each id exactly once). Destroying a tablet seat destroys the objects it
// announced, like wlroots' seat-client teardown.
//
// Event order follows wlroots' tabletv2: descriptors terminate in `done` before anything
// else goes out on the object; every tool event batch ends in exactly one `frame`; on
// proximity out — or a pointer-focus switch while in proximity, which re-latches — tip-up
// and button releases are sent for everything logically down, then `proximity_out`, all
// inside one frame, per the XML's "button release events are sent before the proximity_out
// event but within the same frame"; the re-latch entry then re-announces the still-down
// tip and buttons (the XML's re-entry rules). Serials of proximity_in, down, button and
// the pad's enter/leave/mode_switch come from the seat's counter; set_cursor quotes a
// proximity_in serial of its client's tool, per the spec. Device removal sends `removed`
// on the device's objects, which then go inert (wlroots does the same: a server-side
// destroy would turn the client's own `destroy` requests — the XML's next step — into
// invalid objects); their device back-pointers and the device record go. A client that
// disconnects mid-flight loses its objects with libwayland's client cleanup (each
// destructor unlinks itself), and the latches keyed by its wl_client* are cleared from
// the server's client-destroyed hook — no wl_resource* dangles.
//
// Deliberate limits, all inherited from what lx.input's event structs carry (that
// module's contract is settled): tool and pad events name no source device, so with more
// than one tablet (or pad) on the seat events attribute to the first matching device —
// not the one-tablet shape every real seat has, and the memory record says so. Pad `key`
// and dial events have no tablet-v2 representation (the protocol knows buttons, rings and
// strips only) and are dropped. A unique tool (a hardware serial) is one object across
// tablets; a non-unique tool is one per type, keyed by the type alone. Device removal
// reaches the wire through the test entry point — lx.input has no removal sink yet (its
// DEVICE_REMOVED clears only its own state), so a real unplug tears objects down only
// when the device's own device_removed release events arrive; `tablet_removed` below is
// where a sink would call in. `set_cursor` maps to the cursor manager like
// wl_pointer.set_cursor: the surface takes the cursor role (a second role is the spec's
// role error) and the request only counts from the client the tool is latched to,
// quoting that latching's serial. A surface shared between the pointer cursor and a tool
// cursor is accepted (the spec allows the same surface for both); two tools sharing one
// is not detected — the role and the manager hold one client surface.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>

#include <wayland-server.h>
#ifdef LUMEN_PROTOCOL_TABLET_UNSTABLE_V2
#include "tablet-unstable-v2-server-protocol.h"
#define LUMEN_HAS_TABLET 1
#endif

module lx.compositor:wire_tablet;

import std;

import lx.foundation;
import lx.wayland.server;
import lx.trace;
import lx.input;
import :input_router;
import :wire;
import lx.compositor;

namespace lx::compositor::wire {

#ifdef LUMEN_HAS_TABLET

namespace {

using tool_kind = lx::input::tablet_tool_event::kind;
using pad_kind = lx::input::tablet_pad_event::kind;

/// One physical tablet device (a tablet, its pad, or both in one). Created by the
/// `tablet_added` bridge, keyed by the syspath (else devnode, else name) the descriptor
/// carried. Bounded by the seat's real devices.
struct tablet_dev {
    std::string key;
    std::string name;
    std::string path; // the evdev node ("" when the device has none: no path event)
    unsigned vid = 0;
    unsigned pid = 0;
    bool tablet_cap = false; ///< CAP_TABLET_TOOL: tools are discovered in use
    bool pad_cap = false;    ///< CAP_TABLET_PAD
    unsigned buttons = 0;
    unsigned rings = 0;
    unsigned strips = 0;
    /// The mode groups, as `tablet_device_info::groups` delivered them.
    struct group {
        unsigned mode_count = 1;
        unsigned mode = 0;
        std::inplace_vector<unsigned, 32> buttons{};
        std::inplace_vector<unsigned, 4> rings{};
        std::inplace_vector<unsigned, 4> strips{};
    };
    std::inplace_vector<group, 4> groups{};
    /// The physical pad's focus, following the pointer focus per pad event like a tool's
    /// latch per tool event: leave to the old client, enter (+ mode_switches) to the new.
    /// Cleared at device removal, surface destruction and client death. Per device, not
    /// per wire object: the pad is one physical thing, however many clients watch it.
    wl_client* pad_client = nullptr;
    wl_resource* pad_surface = nullptr;
    tablet_dev* prev = nullptr;
    tablet_dev* next = nullptr;
};

tablet_dev* devices = nullptr;

/// One physical tool's state, created at its first event in proximity (wlroots: tools are
/// discovered in use). A unique tool keys on its hardware serial, an anonymous one on the
/// high-level type (lx.input keeps one per type, and its events name no tablet device).
struct tool_state {
    unsigned long long serial = 0; ///< 0: an anonymous tool, keyed by `type`
    unsigned tool_id = 0;          ///< the Wacom-style hardware id, 0 when none
    unsigned char type = 0;        ///< lx::input::tablet_tool_type
    bool has_pressure = false;
    bool has_distance = false;
    bool has_tilt = false;
    bool has_rotation = false;
    bool has_slider = false;
    bool has_wheel = false;
    /// Proximity: the client and surface the pointer focus named at proximity_in, the
    /// serial that event carried (set_cursor quotes it), and everything logically down —
    /// released, in the same frame, before proximity_out (the XML's rule).
    bool in_proximity = false;
    wl_client* client = nullptr;
    wl_resource* surface = nullptr;
    unsigned proximity_serial = 0;
    bool tip_down = false;
    /// Evdev codes of the buttons currently down, in press order (released LIFO): a
    /// synthesized release must name the code the press had.
    static constexpr unsigned k_max_down = 8;
    unsigned button_codes[k_max_down]{};
    unsigned buttons_down = 0;
    tool_state* prev = nullptr;
    tool_state* next = nullptr;
};

tool_state* tools = nullptr;

/// A zwp_tablet_seat_v2 (one per get_tablet_seat). The device and tool objects hang off
/// the tables below, one set per seat (wlroots' per-seat-client lists): each seat's
/// objects were announced through it alone, so a second seat of a client binds fresh
/// objects on itself and never re-announces an id another seat already carries — the ids
/// are server-allocated and libwayland-client reserves each exactly once.
struct seat_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    seat_obj* prev = nullptr;
    seat_obj* next = nullptr;
};

seat_obj* seats = nullptr;

struct tablet_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    tablet_dev* dev = nullptr;
    seat_obj* seat = nullptr; ///< the seat whose tablet_added announced this
    tablet_obj* prev = nullptr;
    tablet_obj* next = nullptr;
};

tablet_obj* tablets = nullptr;

struct tool_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    seat_obj* seat = nullptr;      ///< the seat whose tool_added announced this
    unsigned long long serial = 0; ///< the physical tool this object serves (0: type key)
    unsigned char type = 0;
    tool_obj* prev = nullptr;
    tool_obj* next = nullptr;
};

tool_obj* tool_objects = nullptr;

struct pad_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    tablet_dev* dev = nullptr;
    seat_obj* seat = nullptr; ///< the seat whose pad_added announced this
    pad_obj* prev = nullptr;
    pad_obj* next = nullptr;
};

pad_obj* pads = nullptr;

struct pad_group_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    pad_obj* pad = nullptr; ///< the pad object of the device group this serves
    seat_obj* seat = nullptr;
    unsigned index = 0; ///< the device's group index
    unsigned mode_count = 1;
    /// The serial of the newest mode_switch this object was sent: a set_feedback quoting
    /// anything else is ignored (the XML's rule). The feedback string itself has no
    /// consumer — the compositor offers no button/ring OSD.
    unsigned last_mode_serial = 0;
    pad_group_obj* prev = nullptr;
    pad_group_obj* next = nullptr;
};

pad_group_obj* pad_groups = nullptr;

struct pad_axis_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    pad_obj* pad = nullptr; ///< the pad object this ring/strip was announced on
    seat_obj* seat = nullptr;
    pad_group_obj* group = nullptr;
    bool is_ring = false; ///< else a strip
    unsigned index = 0;   ///< the ring/strip index on the device
    pad_axis_obj* prev = nullptr;
    pad_axis_obj* next = nullptr;
};

pad_axis_obj* pad_axes = nullptr;

// ── request implementations (declared first: every object is created with its own) ──

void tablet_tool_set_cursor(struct wl_client* client, struct wl_resource* resource, uint32_t serial,
                            struct wl_resource* surface_res, int32_t hot_x, int32_t hot_y) {
    surface_obj* surf = surface_res ? surface_from(surface_res) : nullptr;
    if (surface_res && !surf)
        return;
    if (surf) {
        // The surface becomes a cursor for life — and only a role-less one can (the
        // spec's role error; the pointer path takes the same role).
        if (surf->role != surface_role::none && surf->role != surface_role::cursor) {
            wl_resource_post_error(resource, ZWP_TABLET_TOOL_V2_ERROR_ROLE,
                                   "wl_surface already has another role");
            return;
        }
        surf->role = surface_role::cursor;
    }
    // The request only takes effect for the client the tool is latched to, quoting the
    // proximity_in serial that latching carried; without proximity (or from anyone else)
    // it is ignored, not an error. The "current pointer surface" case of the spec needs
    // no separate path: the pointer focus's client is exactly who the tool is latched to.
    if (!g_ctx || !g_ctx->cursor)
        return;
    for (tool_state* t = tools; t; t = t->next) {
        if (!t->in_proximity || t->client != client || t->proximity_serial != serial)
            continue;
        g_ctx->cursor->set_client_surface(surf ? surf->id : lx::surface_id{}, hot_x, hot_y);
        return;
    }
}

const struct zwp_tablet_tool_v2_interface tool_impl = {
    .set_cursor = &tablet_tool_set_cursor,
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

const struct zwp_tablet_v2_interface tablet_impl = {
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

const struct zwp_tablet_pad_v2_interface pad_impl = {
    .set_feedback =
        [](struct wl_client*, struct wl_resource* resource, uint32_t button,
           const char* /*description*/, uint32_t serial) {
            // The compositor keeps no per-button feedback (no OSD); the serial rule still
            // applies: a stale serial is ignored, per the XML.
            auto* p = static_cast<pad_obj*>(wl_resource_get_user_data(resource));
            if (!p || !p->dev)
                return;
            for (pad_group_obj* g = pad_groups; g; g = g->next) {
                if (g->client != p->client || g->pad != p || g->index >= p->dev->groups.size())
                    continue;
                bool mine = false;
                for (unsigned b : p->dev->groups[g->index].buttons)
                    mine = mine || b == button;
                if (mine && g->last_mode_serial == serial)
                    return; // accepted (nothing to record)
            }
        },
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

const struct zwp_tablet_pad_group_v2_interface pad_group_impl = {
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

const struct zwp_tablet_pad_ring_v2_interface pad_ring_impl = {
    // The compositor records no ring feedback (no OSD), so the request has nothing to
    // change: stale serials are "ignored" by having no state to consult, per the XML.
    .set_feedback = [](struct wl_client*, struct wl_resource*, const char*, uint32_t) {},
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

const struct zwp_tablet_pad_strip_v2_interface pad_strip_impl = {
    .set_feedback = [](struct wl_client*, struct wl_resource*, const char*, uint32_t) {},
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

// ── state helpers ──────────────────────────────────────────────────────────

/// The wire values of zwp_tablet_tool_v2.type from lx.input's tool type (libinput's
/// 1-based pen..totem minus one): pen..airbrush follow the XML enum, mouse and lens sit
/// past its finger entry, and totem (newer than the protocol) and unknown take the lens —
/// not representable, and the lens is the closest shape.
[[nodiscard]] unsigned wire_tool_type(unsigned char t) {
    switch (static_cast<lx::input::tablet_tool_type>(t)) {
    case lx::input::tablet_tool_type::pen:
    case lx::input::tablet_tool_type::eraser:
    case lx::input::tablet_tool_type::brush:
    case lx::input::tablet_tool_type::pencil:
    case lx::input::tablet_tool_type::airbrush:
        return 0x140u + t;
    case lx::input::tablet_tool_type::mouse:
        return ZWP_TABLET_TOOL_V2_TYPE_MOUSE;
    case lx::input::tablet_tool_type::lens:
        return ZWP_TABLET_TOOL_V2_TYPE_LENS;
    case lx::input::tablet_tool_type::totem:
    case lx::input::tablet_tool_type::unknown:
        return ZWP_TABLET_TOOL_V2_TYPE_LENS;
    }
    return ZWP_TABLET_TOOL_V2_TYPE_LENS;
}

/// True when the wire object serves the physical tool state (a unique tool by serial, an
/// anonymous one by type).
[[nodiscard]] bool tool_matches(const tool_obj& o, const tool_state& t) {
    return o.serial ? o.serial == t.serial : o.type == t.type;
}

[[nodiscard]] bool client_receives(wl_client* client) {
    return client && g_ctx && g_ctx->input && !g_ctx->input->motion_muted(client);
}

/// A serial from the seat's counter (0 without a seat — nothing then quotes it).
[[nodiscard]] unsigned next_serial() {
    return g_ctx && g_ctx->seat ? g_ctx->seat->next_serial() : 0;
}

/// The physical tool an event's identity names, created on first use.
[[nodiscard]] tool_state* tool_state_of(const lx::input::tablet_tool_identity& id) {
    const auto type = static_cast<unsigned char>(id.type);
    for (tool_state* t = tools; t; t = t->next)
        if (id.is_unique ? (t->serial != 0 && t->serial == id.serial)
                         : (t->serial == 0 && t->type == type))
            return t;
    auto* t = new (std::nothrow) tool_state{};
    if (!t)
        return nullptr;
    t->serial = id.is_unique ? id.serial : 0;
    t->tool_id = id.tool_id;
    t->type = type;
    t->has_pressure = id.has_pressure;
    t->has_distance = id.has_distance;
    t->has_tilt = id.has_tilt;
    t->has_rotation = id.has_rotation;
    t->has_slider = id.has_slider;
    t->has_wheel = id.has_wheel;
    t->next = tools;
    if (tools)
        tools->prev = t;
    tools = t;
    return t;
}

[[nodiscard]] tablet_dev* first_device(bool pad) {
    for (tablet_dev* d = devices; d; d = d->next)
        if (pad ? d->pad_cap : d->tablet_cap)
            return d;
    return nullptr;
}

/// The device an event attributes to: tool and pad events name no device, so the first
/// matching one takes them (the header documents the limit).
[[nodiscard]] tablet_dev* event_device(bool pad) {
    return first_device(pad);
}

/// The tablet object of `client` for `dev`, on any of its seats (null when it has none —
/// proximity and pad enter name a tablet, and go nowhere without one).
[[nodiscard]] wl_resource* tablet_object_of(wl_client* client, tablet_dev* dev) {
    if (!dev)
        return nullptr;
    for (tablet_obj* o = tablets; o; o = o->next)
        if (o->client == client && o->dev == dev)
            return o->resource;
    return nullptr;
}

/// The tablet object announced on seat `s` for `dev` — what that seat's own tool and pad
/// objects name (each seat's object set is its own, so an event sent on seat `s`'s tool
/// names seat `s`'s tablet).
[[nodiscard]] wl_resource* tablet_object_on(seat_obj* s, tablet_dev* dev) {
    if (!s || !dev)
        return nullptr;
    for (tablet_obj* o = tablets; o; o = o->next)
        if (o->seat == s && o->dev == dev)
            return o->resource;
    return nullptr;
}

// ── descriptors ────────────────────────────────────────────────────────────

/// Creates the tool object seat `s` sees for `t`, descriptors and all (wlroots' order:
/// seat tool_added first, then the object's static description, `done` last). One object
/// per seat, announced through that seat alone — another seat of the client keeps the
/// object it already has. Nothing on the event path: a bind or a first use.
void introduce_tool(seat_obj* s, tool_state* t) {
    wl_client* client = s->client;
    const int version = wl_resource_get_version(s->resource);
    auto* o = new (std::nothrow) tool_obj{};
    wl_resource* res =
        o ? wl_resource_create(client, &zwp_tablet_tool_v2_interface, version, 0) : nullptr;
    if (!res) {
        delete o;
        wl_client_post_no_memory(client);
        return;
    }
    o->resource = res;
    o->client = client;
    o->seat = s;
    o->serial = t->serial;
    o->type = t->type;
    o->next = tool_objects;
    if (tool_objects)
        tool_objects->prev = o;
    tool_objects = o;
    wl_resource_set_implementation(res, &tool_impl, o, [](wl_resource* r) {
        auto* p = static_cast<tool_obj*>(wl_resource_get_user_data(r));
        if (!p)
            return;
        wl_resource_set_user_data(r, nullptr);
        if (p->prev)
            p->prev->next = p->next;
        else
            tool_objects = p->next;
        if (p->next)
            p->next->prev = p->prev;
        delete p;
    });
    zwp_tablet_seat_v2_send_tool_added(s->resource, res);
    zwp_tablet_tool_v2_send_type(res, wire_tool_type(t->type));
    if (t->serial != 0)
        zwp_tablet_tool_v2_send_hardware_serial(res, static_cast<uint32_t>(t->serial >> 32),
                                                static_cast<uint32_t>(t->serial));
    if (t->tool_id != 0)
        zwp_tablet_tool_v2_send_hardware_id_wacom(res, 0, t->tool_id);
    if (t->has_tilt)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_TILT);
    if (t->has_pressure)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_PRESSURE);
    if (t->has_distance)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_DISTANCE);
    if (t->has_rotation)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_ROTATION);
    if (t->has_slider)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_SLIDER);
    if (t->has_wheel)
        zwp_tablet_tool_v2_send_capability(res, ZWP_TABLET_TOOL_V2_CAPABILITY_WHEEL);
    zwp_tablet_tool_v2_send_done(res);
}

/// True when seat `s` already holds a tool object for `t`.
[[nodiscard]] bool tool_known_on(seat_obj* s, const tool_state* t) {
    for (tool_obj* o = tool_objects; o; o = o->next)
        if (o->seat == s && tool_matches(*o, *t))
            return true;
    return false;
}

/// Creates the tablet and pad objects seat `s` sees for `dev`, descriptors and all (at
/// the seat's version). Announced through `s` alone: a second seat of the client binds
/// its own objects and the ids never repeat across seats. Called on bind and on plug.
void introduce_device(seat_obj* s, tablet_dev* dev) {
    wl_client* client = s->client;
    const int version = wl_resource_get_version(s->resource);
    if (dev->tablet_cap) {
        auto* o = new (std::nothrow) tablet_obj{};
        wl_resource* res =
            o ? wl_resource_create(client, &zwp_tablet_v2_interface, version, 0) : nullptr;
        if (!res) {
            delete o;
            wl_client_post_no_memory(client);
            return;
        }
        o->resource = res;
        o->client = client;
        o->dev = dev;
        o->seat = s;
        o->next = tablets;
        if (tablets)
            tablets->prev = o;
        tablets = o;
        wl_resource_set_implementation(res, &tablet_impl, o, [](wl_resource* r) {
            auto* p = static_cast<tablet_obj*>(wl_resource_get_user_data(r));
            if (!p)
                return;
            wl_resource_set_user_data(r, nullptr);
            if (p->prev)
                p->prev->next = p->next;
            else
                tablets = p->next;
            if (p->next)
                p->next->prev = p->prev;
            delete p;
        });
        zwp_tablet_seat_v2_send_tablet_added(s->resource, res);
        if (!dev->name.empty())
            zwp_tablet_v2_send_name(res, dev->name.c_str());
        if (dev->vid || dev->pid)
            zwp_tablet_v2_send_id(res, dev->vid, dev->pid);
        if (!dev->path.empty())
            zwp_tablet_v2_send_path(res, dev->path.c_str());
        zwp_tablet_v2_send_done(res);
    }
    if (!dev->pad_cap)
        return;
    auto* o = new (std::nothrow) pad_obj{};
    wl_resource* res =
        o ? wl_resource_create(client, &zwp_tablet_pad_v2_interface, version, 0) : nullptr;
    if (!res) {
        delete o;
        wl_client_post_no_memory(client);
        return;
    }
    o->resource = res;
    o->client = client;
    o->dev = dev;
    o->seat = s;
    o->next = pads;
    if (pads)
        pads->prev = o;
    pads = o;
    wl_resource_set_implementation(res, &pad_impl, o, [](wl_resource* r) {
        auto* p = static_cast<pad_obj*>(wl_resource_get_user_data(r));
        if (!p)
            return;
        wl_resource_set_user_data(r, nullptr);
        if (p->prev)
            p->prev->next = p->next;
        else
            pads = p->next;
        if (p->next)
            p->next->prev = p->prev;
        delete p;
    });
    zwp_tablet_seat_v2_send_pad_added(s->resource, res);
    for (unsigned gi = 0; gi < dev->groups.size(); ++gi) {
        const auto& g = dev->groups[gi];
        auto* go = new (std::nothrow) pad_group_obj{};
        wl_resource* gres =
            go ? wl_resource_create(client, &zwp_tablet_pad_group_v2_interface, version, 0)
               : nullptr;
        if (!gres) {
            delete go;
            wl_client_post_no_memory(client);
            return;
        }
        go->resource = gres;
        go->client = client;
        go->pad = o;
        go->seat = s;
        go->index = gi;
        go->mode_count = g.mode_count;
        go->next = pad_groups;
        if (pad_groups)
            pad_groups->prev = go;
        pad_groups = go;
        wl_resource_set_implementation(gres, &pad_group_impl, go, [](wl_resource* r) {
            auto* p = static_cast<pad_group_obj*>(wl_resource_get_user_data(r));
            if (!p)
                return;
            wl_resource_set_user_data(r, nullptr);
            if (p->prev)
                p->prev->next = p->next;
            else
                pad_groups = p->next;
            if (p->next)
                p->next->prev = p->prev;
            delete p;
        });
        zwp_tablet_pad_v2_send_group(res, gres);
        wl_array buttons{};
        buttons.data = const_cast<unsigned*>(g.buttons.data());
        buttons.size = g.buttons.size() * sizeof(unsigned);
        buttons.alloc = sizeof(unsigned);
        zwp_tablet_pad_group_v2_send_buttons(gres, &buttons);
        const auto make_axis = [&](unsigned index, bool ring) -> pad_axis_obj* {
            auto* ao = new (std::nothrow) pad_axis_obj{};
            wl_resource* ares = ao ? wl_resource_create(client,
                                                        ring ? &zwp_tablet_pad_ring_v2_interface
                                                             : &zwp_tablet_pad_strip_v2_interface,
                                                        version, 0)
                                   : nullptr;
            if (!ares) {
                delete ao;
                wl_client_post_no_memory(client);
                return nullptr;
            }
            ao->resource = ares;
            ao->client = client;
            ao->pad = o;
            ao->seat = s;
            ao->group = go;
            ao->is_ring = ring;
            ao->index = index;
            ao->next = pad_axes;
            if (pad_axes)
                pad_axes->prev = ao;
            pad_axes = ao;
            wl_resource_set_implementation(ares,
                                           ring ? static_cast<const void*>(&pad_ring_impl)
                                                : static_cast<const void*>(&pad_strip_impl),
                                           ao, [](wl_resource* r) {
                                               auto* p = static_cast<pad_axis_obj*>(
                                                   wl_resource_get_user_data(r));
                                               if (!p)
                                                   return;
                                               wl_resource_set_user_data(r, nullptr);
                                               if (p->prev)
                                                   p->prev->next = p->next;
                                               else
                                                   pad_axes = p->next;
                                               if (p->next)
                                                   p->next->prev = p->prev;
                                               delete p;
                                           });
            return ao;
        };
        for (unsigned r : g.rings) {
            pad_axis_obj* a = make_axis(r, true);
            if (!a)
                return;
            zwp_tablet_pad_group_v2_send_ring(gres, a->resource);
        }
        for (unsigned s : g.strips) {
            pad_axis_obj* a = make_axis(s, false);
            if (!a)
                return;
            zwp_tablet_pad_group_v2_send_strip(gres, a->resource);
        }
        if (g.mode_count > 1)
            zwp_tablet_pad_group_v2_send_modes(gres, g.mode_count);
        zwp_tablet_pad_group_v2_send_done(gres);
    }
    if (!dev->path.empty())
        zwp_tablet_pad_v2_send_path(res, dev->path.c_str());
    if (dev->buttons > 0)
        zwp_tablet_pad_v2_send_buttons(res, dev->buttons);
    zwp_tablet_pad_v2_send_done(res);
}

// ── tool events ────────────────────────────────────────────────────────────

/// Ends a tool's presence on its client: everything logically down released (the XML:
/// before the proximity_out, same frame), then proximity_out, one `frame`, the latch
/// cleared. `keep_down` (a pointer-focus switch, or the surface going: the tool stays in
/// the tablet's physical proximity) keeps `tip_down` / `buttons_down` — the next latch's
/// entry re-announces them per the XML's re-entry rules; a physical proximity out (or a
/// device going) clears them with the latch.
void proximity_end(tool_state* t, unsigned time_ms, bool keep_down) {
    if (!t->in_proximity)
        return;
    if (client_receives(t->client)) {
        for (tool_obj* o = tool_objects; o; o = o->next) {
            if (o->client != t->client || !tool_matches(*o, *t))
                continue;
            if (t->tip_down)
                zwp_tablet_tool_v2_send_up(o->resource);
            for (unsigned i = t->buttons_down; i > 0; --i)
                zwp_tablet_tool_v2_send_button(o->resource, next_serial(), t->button_codes[i - 1],
                                               ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
            zwp_tablet_tool_v2_send_proximity_out(o->resource);
            zwp_tablet_tool_v2_send_frame(o->resource, time_ms);
        }
    }
    t->client = nullptr;
    t->surface = nullptr;
    t->proximity_serial = 0;
    if (keep_down)
        return;
    t->in_proximity = false;
    t->tip_down = false;
    t->buttons_down = 0;
}

/// Latches the tool to `client`'s surface and sends the entry burst: the descriptor burst
/// on every seat of the client that lacks the object, then proximity_in (a fresh serial,
/// the tablet object of the event's own seat), the still-down tip and buttons — the XML's
/// re-entry rules ("If the tool is already in contact with the tablet when entering the
/// input region, the client ... will receive a wp_tablet.proximity_in event, followed by
/// a wp_tablet.down event", buttons "after the proximity_in event but within the same
/// frame") —, the current position, one frame. `with_motion` sends the motion (a
/// proximity-in event whose report carried no position does not).
void tool_enter(tool_state* t, wl_client* client, wl_resource* surface, unsigned time_ms,
                bool with_motion) {
    if (!g_ctx || !g_ctx->seat || !g_ctx->input)
        return;
    for (seat_obj* s = seats; s; s = s->next)
        if (s->client == client && !tool_known_on(s, t))
            introduce_tool(s, t);
    tablet_dev* dev = event_device(false);
    if (!tablet_object_of(client, dev))
        return; // the descriptor never reached this client: no tablet to name
    t->in_proximity = true;
    t->client = client;
    t->surface = surface;
    t->proximity_serial = g_ctx->seat->next_serial();
    for (tool_obj* o = tool_objects; o; o = o->next) {
        if (o->client != client || !tool_matches(*o, *t))
            continue;
        wl_resource* tablet_res = tablet_object_on(o->seat, dev);
        if (!tablet_res)
            continue;
        zwp_tablet_tool_v2_send_proximity_in(o->resource, t->proximity_serial, tablet_res, surface);
        if (t->tip_down)
            zwp_tablet_tool_v2_send_down(o->resource, g_ctx->seat->next_serial());
        for (unsigned i = 0; i < t->buttons_down; ++i)
            zwp_tablet_tool_v2_send_button(o->resource, g_ctx->seat->next_serial(),
                                           t->button_codes[i],
                                           ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED);
        if (with_motion)
            zwp_tablet_tool_v2_send_motion(o->resource,
                                           wl_fixed_from_double(g_ctx->input->pointer_sx()),
                                           wl_fixed_from_double(g_ctx->input->pointer_sy()));
        zwp_tablet_tool_v2_send_frame(o->resource, time_ms);
    }
}

/// The pointer focus right now, as the latch sees it (nulls when there is none).
void pointer_focus_now(wl_client*& client, wl_resource*& surface) {
    client = static_cast<wl_client*>(g_ctx->input->pointer_focus_client());
    surface = static_cast<wl_resource*>(g_ctx->input->pointer_focus());
}

void tablet_tool_bridge(const lx::input::tablet_tool_event& e) {
    if (!g_ctx || !g_ctx->input || !g_ctx->seat)
        return;
    tool_state* t = tool_state_of(e.tool);
    if (!t)
        return;
    const unsigned time_ms = e.time_ms;

    if (e.type == tool_kind::proximity) {
        const bool into = e.proximity == lx::input::tablet_tool_event::proximity_state::in;
        if (!into) {
            proximity_end(t, time_ms, false);
            return;
        }
        // Latch the pointer focus's surface and client, now (the caller moved the pointer
        // with this event first). A pointer-focus switch while already in proximity
        // closes the old surface's frame first — the XML's surface-change rule — keeping
        // the tip and buttons logically down for the entry burst.
        wl_client* new_client = nullptr;
        wl_resource* new_surface = nullptr;
        pointer_focus_now(new_client, new_surface);
        if (t->in_proximity && (t->surface != new_surface || t->client != new_client))
            proximity_end(t, time_ms, true);
        if (!new_client || !new_surface || !client_receives(new_client))
            return; // nowhere to serve it; the physical proximity stands, unsent
        tool_enter(t, new_client, new_surface, time_ms, e.x_changed || e.y_changed);
        return;
    }

    // Axis, tip and button: the latch follows the pointer focus on every event, not only
    // on hardware proximity — a pen crossing onto another surface mid-stroke shows up in
    // the event stream (the position is the pointer focus's), and this is where its
    // re-entry burst goes out. Without a tool event there is no batch to append to.
    if (t->in_proximity) {
        wl_client* new_client = nullptr;
        wl_resource* new_surface = nullptr;
        pointer_focus_now(new_client, new_surface);
        if (t->surface != new_surface || t->client != new_client) {
            proximity_end(t, time_ms, true);
            if (new_client && new_surface && client_receives(new_client))
                tool_enter(t, new_client, new_surface, time_ms, true);
        }
    }

    switch (e.type) {
    case tool_kind::axis: {
        if (!t->client || !client_receives(t->client))
            break; // axis events carry no state worth keeping: nowhere to go, nothing kept
        for (tool_obj* o = tool_objects; o; o = o->next) {
            if (o->client != t->client || !tool_matches(*o, *t))
                continue;
            if (e.x_changed || e.y_changed)
                zwp_tablet_tool_v2_send_motion(o->resource,
                                               wl_fixed_from_double(g_ctx->input->pointer_sx()),
                                               wl_fixed_from_double(g_ctx->input->pointer_sy()));
            if (e.pressure_changed && t->has_pressure)
                zwp_tablet_tool_v2_send_pressure(
                    o->resource, static_cast<uint32_t>(std::clamp(e.pressure, 0.0, 1.0) * 65535.0));
            if (e.distance_changed && t->has_distance)
                zwp_tablet_tool_v2_send_distance(
                    o->resource, static_cast<uint32_t>(std::clamp(e.distance, 0.0, 1.0) * 65535.0));
            if ((e.tilt_x_changed || e.tilt_y_changed) && t->has_tilt)
                zwp_tablet_tool_v2_send_tilt(o->resource, wl_fixed_from_double(e.tilt_x),
                                             wl_fixed_from_double(e.tilt_y));
            if (e.rotation_changed && t->has_rotation)
                zwp_tablet_tool_v2_send_rotation(o->resource, wl_fixed_from_double(e.rotation));
            if (e.slider_changed && t->has_slider)
                zwp_tablet_tool_v2_send_slider(
                    o->resource, static_cast<int32_t>(std::clamp(e.slider, -1.0, 1.0) * 65535.0));
            if (e.wheel_changed && t->has_wheel)
                zwp_tablet_tool_v2_send_wheel(o->resource, wl_fixed_from_double(e.wheel),
                                              static_cast<int32_t>(e.wheel_discrete));
            // One frame per event batch: the axes above are one hardware report.
            zwp_tablet_tool_v2_send_frame(o->resource, time_ms);
        }
        break;
    }
    case tool_kind::tip: {
        if (!t->in_proximity)
            break; // outside proximity the tool has no logical contact to track
        const bool down = e.tip == lx::input::tablet_tool_event::tip_state::down;
        // The logical contact stands even when no client is listening: the next latch's
        // entry burst announces it (the XML's re-entry rules).
        t->tip_down = down;
        if (!t->client || !client_receives(t->client))
            break;
        const unsigned serial = down ? g_ctx->seat->next_serial() : 0;
        for (tool_obj* o = tool_objects; o; o = o->next) {
            if (o->client != t->client || !tool_matches(*o, *t))
                continue;
            if (down)
                zwp_tablet_tool_v2_send_down(o->resource, serial);
            else
                zwp_tablet_tool_v2_send_up(o->resource);
            zwp_tablet_tool_v2_send_frame(o->resource, time_ms);
        }
        break;
    }
    case tool_kind::button: {
        if (!t->in_proximity)
            break;
        if (e.pressed) {
            if (t->buttons_down < tool_state::k_max_down)
                t->button_codes[t->buttons_down++] = e.evdev_code;
        } else {
            // Pop the matching code (a released button is the newest one still down).
            for (unsigned i = t->buttons_down; i > 0; --i)
                if (t->button_codes[i - 1] == e.evdev_code) {
                    t->button_codes[i - 1] = t->button_codes[--t->buttons_down];
                    break;
                }
        }
        if (!t->client || !client_receives(t->client))
            break; // the bookkeeping above stands; the next latch re-announces it
        const unsigned serial = g_ctx->seat->next_serial();
        for (tool_obj* o = tool_objects; o; o = o->next) {
            if (o->client != t->client || !tool_matches(*o, *t))
                continue;
            zwp_tablet_tool_v2_send_button(o->resource, serial, e.evdev_code,
                                           e.pressed ? ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED
                                                     : ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
            zwp_tablet_tool_v2_send_frame(o->resource, time_ms);
        }
        break;
    }
    case tool_kind::proximity:
        break; // handled above
    }
}

// ── pad events ─────────────────────────────────────────────────────────────

/// Ends the physical pad's focus: one `leave` per pad object of the latched client (the
/// XML's focus notification), the latch cleared.
void pad_leave(tablet_dev* dev) {
    if (!dev->pad_client)
        return;
    if (client_receives(dev->pad_client))
        for (pad_obj* p = pads; p; p = p->next)
            if (p->client == dev->pad_client && p->dev == dev && dev->pad_surface)
                zwp_tablet_pad_v2_send_leave(p->resource, next_serial(), dev->pad_surface);
    dev->pad_client = nullptr;
    dev->pad_surface = nullptr;
}

/// Latches the physical pad of `dev` to the pointer focus `client` (its first event on
/// that surface) and sends enter + one mode_switch per group to the client's pad objects.
void pad_enter(tablet_dev* dev, wl_client* client, unsigned time_ms) {
    if (!g_ctx || !g_ctx->input)
        return;
    wl_resource* surface = static_cast<wl_resource*>(g_ctx->input->pointer_focus());
    if (!surface)
        return;
    tablet_dev* named = dev->tablet_cap ? dev : first_device(false);
    if (!tablet_object_of(client, named))
        return; // enter names the tablet the pad is attached to; none is known to the client
    dev->pad_client = client;
    dev->pad_surface = surface;
    const unsigned enter_serial = g_ctx->seat->next_serial();
    for (pad_obj* p = pads; p; p = p->next) {
        if (p->client != client || p->dev != dev)
            continue;
        wl_resource* tablet_res = tablet_object_on(p->seat, named);
        if (!tablet_res)
            continue;
        zwp_tablet_pad_v2_send_enter(p->resource, enter_serial, tablet_res, surface);
        for (pad_group_obj* g = pad_groups; g; g = g->next) {
            if (g->client != client || g->pad != p || g->index >= dev->groups.size())
                continue;
            const unsigned mode = dev->groups[g->index].mode;
            const unsigned serial = g_ctx->seat->next_serial();
            g->last_mode_serial = serial;
            zwp_tablet_pad_group_v2_send_mode_switch(g->resource, time_ms, serial, mode);
        }
    }
}

void tablet_pad_bridge(const lx::input::tablet_pad_event& e) {
    if (!g_ctx || !g_ctx->input || !g_ctx->seat)
        return;
    // A pad `key` or `dial` event has no tablet-v2 representation; button, ring and strip
    // are the deliverable kinds.
    if (e.type == pad_kind::key || e.type == pad_kind::dial)
        return;
    tablet_dev* dev = event_device(true);
    if (!dev || dev->groups.empty())
        return;
    const unsigned time_ms = e.time_ms;

    // The pad's focus is the pointer focus, re-read on every event (the XML's enter and
    // leave are focus notifications, and a latch held from a surface the pointer has
    // since left attributes the pad to a client that no longer has it): a latch on
    // another surface ends with a leave to its client, then the current focus is entered.
    wl_client* new_client = static_cast<wl_client*>(g_ctx->input->pointer_focus_client());
    wl_resource* new_surface = static_cast<wl_resource*>(g_ctx->input->pointer_focus());
    if (dev->pad_client && (dev->pad_surface != new_surface || dev->pad_client != new_client))
        pad_leave(dev);
    if (!new_client || !new_surface || !client_receives(new_client))
        return; // no focus (or none that reads events): nothing to deliver to
    if (!dev->pad_client)
        pad_enter(dev, new_client, time_ms);
    if (!dev->pad_client)
        return; // enter found no tablet or no surface: the event goes nowhere
    wl_client* client = dev->pad_client;

    switch (e.type) {
    case pad_kind::button:
        for (pad_obj* p = pads; p; p = p->next) {
            if (p->client != client || p->dev != dev)
                continue;
            zwp_tablet_pad_v2_send_button(p->resource, time_ms, e.number,
                                          e.pressed ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED
                                                    : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED);
        }
        break;
    case pad_kind::ring:
    case pad_kind::strip: {
        const bool ring = e.type == pad_kind::ring;
        for (pad_axis_obj* a = pad_axes; a; a = a->next) {
            if (a->client != client || !a->pad || a->pad->dev != dev || a->is_ring != ring ||
                a->index != e.number)
                continue;
            if (e.source == lx::input::pad_axis_source::finger)
                ring ? zwp_tablet_pad_ring_v2_send_source(a->resource,
                                                          ZWP_TABLET_PAD_RING_V2_SOURCE_FINGER)
                     : zwp_tablet_pad_strip_v2_send_source(a->resource,
                                                           ZWP_TABLET_PAD_STRIP_V2_SOURCE_FINGER);
            if (e.position < 0.0)
                // The finger lifted: the interaction stops (kinetic scrolling ends here).
                ring ? zwp_tablet_pad_ring_v2_send_stop(a->resource)
                     : zwp_tablet_pad_strip_v2_send_stop(a->resource);
            else if (ring)
                zwp_tablet_pad_ring_v2_send_angle(a->resource, wl_fixed_from_double(e.position));
            else
                zwp_tablet_pad_strip_v2_send_position(
                    a->resource, static_cast<uint32_t>(std::clamp(e.position, 0.0, 1.0) * 65535.0));
            ring ? zwp_tablet_pad_ring_v2_send_frame(a->resource, time_ms)
                 : zwp_tablet_pad_strip_v2_send_frame(a->resource, time_ms);
        }
        break;
    }
    case pad_kind::key:
    case pad_kind::dial:
        break; // dropped before the switch (no tablet-v2 representation)
    }
}

// ── device add / remove ────────────────────────────────────────────────────

void tablet_added_bridge(const lx::input::tablet_device_info& info) {
    const char* key_src = info.syspath ? info.syspath : info.devnode ? info.devnode : info.name;
    if (!key_src)
        return;
    for (tablet_dev* d = devices; d; d = d->next)
        if (d->key == key_src)
            return; // already known (the descriptor is delivered once per device)
    auto* d = new (std::nothrow) tablet_dev{};
    if (!d)
        return;
    d->key = key_src;
    if (info.name)
        d->name = info.name;
    if (info.devnode)
        d->path = info.devnode;
    d->vid = info.vid;
    d->pid = info.pid;
    d->tablet_cap = info.tool;
    d->pad_cap = info.pad;
    d->buttons = info.buttons;
    d->rings = info.rings;
    d->strips = info.strips;
    for (const auto& g : info.groups) {
        if (d->groups.size() >= d->groups.capacity())
            break;
        tablet_dev::group out{};
        out.mode_count = g.mode_count;
        out.mode = g.mode;
        for (unsigned b : g.buttons)
            out.buttons.try_push_back(b);
        for (unsigned r : g.rings)
            out.rings.try_push_back(r);
        for (unsigned s : g.strips)
            out.strips.try_push_back(s);
        d->groups.try_push_back(out);
    }
    d->next = devices;
    if (devices)
        devices->prev = d;
    devices = d;

    // One object set per seat: each seat of a client is announced its own tablet and pad
    // (a two-seat client would otherwise carry one id twice across its seats).
    for (seat_obj* s = seats; s; s = s->next)
        introduce_device(s, d);
}

void tablet_removed_bridge(const lx::input::tablet_device_info& info) {
    const char* key_src = info.syspath ? info.syspath : info.devnode ? info.devnode : info.name;
    if (!key_src || !g_ctx)
        return;
    tablet_dev* dev = nullptr;
    for (tablet_dev* d = devices; d; d = d->next)
        if (d->key == key_src) {
            dev = d;
            break;
        }
    if (!dev)
        return;
    // `removed` on every object of the device first, teardown after (the ask's order);
    // the pads' rings, strips and groups go with their pad. Tools are kept (the XML lets
    // a compositor keep them until shutdown; the next tablet re-uses their objects), but
    // their proximity ends: whatever surface it held is on the device that is going away.
    const unsigned time_ms = static_cast<unsigned>(g_ctx->now_ns / 1'000'000ull);
    for (tool_state* t = tools; t; t = t->next)
        proximity_end(t, time_ms, false);
    pad_leave(dev);
    for (tablet_obj* o = tablets; o; o = o->next)
        if (o->dev == dev)
            zwp_tablet_v2_send_removed(o->resource);
    for (pad_obj* o = pads; o; o = o->next)
        if (o->dev == dev)
            zwp_tablet_pad_v2_send_removed(o->resource);
    dev->pad_client = nullptr;
    dev->pad_surface = nullptr;
    // The resources stay alive but inert (wlroots does the same): a server-side destroy
    // would tell the client the id is gone, and its own `destroy` requests — what the XML
    // asks of it after `removed` — would then hit dead ids. The records keep their lists
    // (the client's destroy unlinks them), the device back-pointers clear so matching
    // never lands on an inert object, and the device record itself is freed.
    for (tablet_obj* o = tablets; o; o = o->next)
        if (o->dev == dev)
            o->dev = nullptr;
    for (pad_obj* o = pads; o; o = o->next)
        if (o->dev == dev)
            o->dev = nullptr;
    for (pad_group_obj* g = pad_groups; g; g = g->next)
        if (g->pad && g->pad->dev == dev)
            g->pad = nullptr;
    for (pad_axis_obj* a = pad_axes; a; a = a->next)
        if (a->pad && a->pad->dev == dev) {
            a->pad = nullptr;
            a->group = nullptr;
        }
    if (dev->prev)
        dev->prev->next = dev->next;
    else
        devices = dev->next;
    if (dev->next)
        dev->next->prev = dev->prev;
    delete dev;
}

// ── wire ───────────────────────────────────────────────────────────────────

const struct zwp_tablet_seat_v2_interface seat_impl = {
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

void manager_get_tablet_seat(struct wl_client* client, struct wl_resource* resource, uint32_t id,
                             struct wl_resource* seat_res) {
    // The seat named must be the requesting client's own.
    if (wl_resource_get_client(seat_res) != client) {
        wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                               "wl_seat belongs to another client");
        return;
    }
    auto* s = new (std::nothrow) seat_obj{};
    wl_resource* res = s ? wl_resource_create(client, &zwp_tablet_seat_v2_interface,
                                              wl_resource_get_version(resource), id)
                         : nullptr;
    if (!res) {
        delete s;
        wl_client_post_no_memory(client);
        return;
    }
    s->resource = res;
    s->client = client;
    s->next = seats;
    if (seats)
        seats->prev = s;
    seats = s;
    wl_resource_set_implementation(res, &seat_impl, s, [](wl_resource* r) {
        auto* p = static_cast<seat_obj*>(wl_resource_get_user_data(r));
        if (!p)
            return;
        wl_resource_set_user_data(r, nullptr);
        // The device and tool objects announced through this seat were only reachable
        // through it (their ids are server-allocated): they go with it, like wlroots'
        // per-seat-client lists. Their destructors unlink them; a later re-bind makes
        // fresh objects, never a re-announcement of these ids.
        for (pad_axis_obj* a = pad_axes; a;) {
            pad_axis_obj* next = a->next;
            if (a->seat == p)
                wl_resource_destroy(a->resource);
            a = next;
        }
        for (pad_group_obj* g = pad_groups; g;) {
            pad_group_obj* next = g->next;
            if (g->seat == p)
                wl_resource_destroy(g->resource);
            g = next;
        }
        for (pad_obj* o = pads; o;) {
            pad_obj* next = o->next;
            if (o->seat == p)
                wl_resource_destroy(o->resource);
            o = next;
        }
        for (tablet_obj* o = tablets; o;) {
            tablet_obj* next = o->next;
            if (o->seat == p)
                wl_resource_destroy(o->resource);
            o = next;
        }
        for (tool_obj* o = tool_objects; o;) {
            tool_obj* next = o->next;
            if (o->seat == p)
                wl_resource_destroy(o->resource);
            o = next;
        }
        if (p->prev)
            p->prev->next = p->next;
        else
            seats = p->next;
        if (p->next)
            p->next->prev = p->prev;
        delete p;
    });
    // Everything already on the seat: tablets and pads now, tools in use with their burst
    // — announced on THIS seat only, as this seat's own objects (a second
    // get_tablet_seat of the client never re-announces what its first seat carries).
    for (tablet_dev* d = devices; d; d = d->next)
        introduce_device(s, d);
    for (tool_state* t = tools; t; t = t->next)
        introduce_tool(s, t);
}

const struct zwp_tablet_manager_v2_interface manager_impl = {
    .get_tablet_seat = &manager_get_tablet_seat,
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
};

} // namespace

void bind_tablet_manager(wayland::client_connection& client, unsigned id, int version) {
    if (!g_ctx)
        return;
    auto res = wayland::resource::create(client, &zwp_tablet_manager_v2_interface, version, id);
    if (res)
        res.set_implementation(&manager_impl, g_ctx, nullptr);
}

/// The server's client-destroyed hook: a tool or pad latched to the gone client clears
/// (its objects died with libwayland's client cleanup).
void tablet_client_destroyed(wl_client* client) {
    for (tool_state* t = tools; t; t = t->next)
        if (t->client == client) {
            t->in_proximity = false;
            t->tip_down = false;
            t->buttons_down = 0;
            t->client = nullptr;
            t->surface = nullptr;
            t->proximity_serial = 0;
        }
    for (tablet_dev* d = devices; d; d = d->next)
        if (d->pad_client == client) {
            d->pad_client = nullptr;
            d->pad_surface = nullptr;
        }
}

/// A wl_surface is going (wire_surface.cppm's destructor, before its resource is freed): a
/// tool latched to it ends its presence there — the tool stays in physical proximity, so
/// the still-down tip and buttons are kept for the next latch's re-entry burst — and a
/// pad latched to it leaves; the resource is still valid here, so the leave's surface
/// argument marshals.
void tablet_surface_destroyed(surface_obj* s) {
    if (!s || !s->resource || !g_ctx)
        return;
    const unsigned time_ms = static_cast<unsigned>(g_ctx->now_ns / 1'000'000ull);
    for (tool_state* t = tools; t; t = t->next)
        if (t->surface == s->resource)
            proximity_end(t, time_ms, true);
    for (tablet_dev* d = devices; d; d = d->next)
        if (d->pad_surface == s->resource && d->pad_client)
            pad_leave(d);
}

#else

namespace {

void tablet_added_bridge(const lx::input::tablet_device_info&) {}
void tablet_removed_bridge(const lx::input::tablet_device_info&) {}
void tablet_tool_bridge(const lx::input::tablet_tool_event&) {}
void tablet_pad_bridge(const lx::input::tablet_pad_event&) {}

} // namespace

void bind_tablet_manager(wayland::client_connection&, unsigned, int) {}
void tablet_client_destroyed(wl_client*) {}
void tablet_surface_destroyed(surface_obj*) {}

#endif

} // namespace lx::compositor::wire

namespace lx::compositor {

void tablet_added(protocol_context& ctx, const lx::input::tablet_device_info& info) {
    (void)ctx;
    wire::tablet_added_bridge(info);
}

void tablet_removed(protocol_context& ctx, const lx::input::tablet_device_info& info) {
    (void)ctx;
    wire::tablet_removed_bridge(info);
}

void tablet_tool(protocol_context& ctx, const lx::input::tablet_tool_event& event) {
    (void)ctx;
    wire::tablet_tool_bridge(event);
}

void tablet_pad(protocol_context& ctx, const lx::input::tablet_pad_event& event) {
    (void)ctx;
    wire::tablet_pad_bridge(event);
}

} // namespace lx::compositor
