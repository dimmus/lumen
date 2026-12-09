// Tablet capture's libinput-free contracts. The event parsing itself cannot be unit
// tested — libinput_event objects are opaque and only produced from a real libinput
// context (the compositor's seat is that context; input-smoke and the uinput probe are
// its evidence) — but the shapes the compositor builds tablet serving on are: tool type
// naming, the descriptors' and events' default states, and that the sink's new
// callbacks stay unset unless the consumer routes them.
#include "lumen_test.hpp"

import std;
import lx.input;

LUMEN_TEST(tablet_tool_type_names_cover_all_tools) {
    // libinput's vocabulary, in its enum order (pen..totem are values 1..8, and the
    // module maps them minus one). A name change here is a log-facing interface.
    constexpr lx::input::tablet_tool_type k_all[] = {
        lx::input::tablet_tool_type::pen,      lx::input::tablet_tool_type::eraser,
        lx::input::tablet_tool_type::brush,    lx::input::tablet_tool_type::pencil,
        lx::input::tablet_tool_type::airbrush, lx::input::tablet_tool_type::mouse,
        lx::input::tablet_tool_type::lens,     lx::input::tablet_tool_type::totem,
        lx::input::tablet_tool_type::unknown,
    };
    for (const auto t : k_all) {
        LUMEN_CHECK(lx::input::tablet_tool_type_name(t) != nullptr);
        LUMEN_CHECK(*lx::input::tablet_tool_type_name(t) != '\0');
    }
    LUMEN_CHECK(std::string_view(
                    lx::input::tablet_tool_type_name(lx::input::tablet_tool_type::pen)) == "pen");
    LUMEN_CHECK(std::string_view(
                    lx::input::tablet_tool_type_name(lx::input::tablet_tool_type::lens)) == "lens");
    // Anything libinput adds beyond the mapped range reads as unknown.
    LUMEN_CHECK(std::string_view(lx::input::tablet_tool_type_name(
                    lx::input::tablet_tool_type::unknown)) == "unknown");
}

LUMEN_TEST(tablet_tool_identity_defaults_to_an_anonymous_tool) {
    // A tool the hardware cannot identify: no serial, nothing it can report. The
    // compositor keys per-tool client state by serial — a defaulted identity must
    // never claim uniqueness it does not have.
    const lx::input::tablet_tool_identity t{};
    LUMEN_CHECK(t.serial == 0);
    LUMEN_CHECK(t.tool_id == 0);
    LUMEN_CHECK(!t.is_unique);
    LUMEN_CHECK(t.type == lx::input::tablet_tool_type::unknown);
    LUMEN_CHECK(!t.has_pressure && !t.has_distance && !t.has_tilt && !t.has_rotation);
    LUMEN_CHECK(!t.has_slider && !t.has_wheel && !t.has_size);
}

LUMEN_TEST(tablet_tool_event_defaults_to_a_quiet_axis_event) {
    // Every field a consumer compares against ("did this event move anything?") must
    // start in its neutral state: an all-default event reports nothing changed, tool
    // out of proximity, tip up, no button.
    const lx::input::tablet_tool_event e{};
    LUMEN_CHECK(e.type == lx::input::tablet_tool_event::kind::axis);
    LUMEN_CHECK(e.proximity == lx::input::tablet_tool_event::proximity_state::out);
    LUMEN_CHECK(e.tip == lx::input::tablet_tool_event::tip_state::up);
    LUMEN_CHECK(e.x == 0.0 && e.y == 0.0 && e.dx == 0.0 && e.dy == 0.0);
    LUMEN_CHECK(!e.x_changed && !e.y_changed && !e.pressure_changed && !e.distance_changed);
    LUMEN_CHECK(!e.tilt_x_changed && !e.tilt_y_changed && !e.rotation_changed);
    LUMEN_CHECK(!e.slider_changed && !e.wheel_changed && !e.size_changed);
    LUMEN_CHECK(e.evdev_code == 0 && !e.pressed && !e.device_removed);
    LUMEN_CHECK(e.time_ms == 0 && e.time_us == 0);
}

LUMEN_TEST(tablet_pad_event_defaults_to_an_unpressed_button) {
    const lx::input::tablet_pad_event e{};
    LUMEN_CHECK(e.type == lx::input::tablet_pad_event::kind::button);
    LUMEN_CHECK(e.number == 0 && !e.pressed);
    LUMEN_CHECK(e.position == 0.0 && e.dial_delta == 0.0);
    LUMEN_CHECK(e.source == lx::input::pad_axis_source::unknown);
    LUMEN_CHECK(e.group == 0 && e.mode == 0); // no group for keys and dials
    LUMEN_CHECK(!e.device_removed);
    LUMEN_CHECK(e.time_ms == 0 && e.time_us == 0);
}

LUMEN_TEST(tablet_pad_group_defaults_to_one_mode_all_controls_unassigned) {
    // A pad without mode switching: libinput reports one group with one mode, and
    // "without mode switching capabilities return true for every button" — the
    // membership lists are filled at DEVICE_ADDED from the device; empty here.
    const lx::input::tablet_pad_group g{};
    LUMEN_CHECK(g.mode_count == 1);
    LUMEN_CHECK(g.mode == 0);
    LUMEN_CHECK(g.buttons.empty() && g.rings.empty() && g.strips.empty() && g.toggles.empty());
}

LUMEN_TEST(tablet_device_info_defaults_to_no_caps_and_no_paths) {
    const lx::input::tablet_device_info d{};
    LUMEN_CHECK(d.name == nullptr && d.devnode == nullptr && d.syspath == nullptr);
    LUMEN_CHECK(d.vid == 0 && d.pid == 0);
    LUMEN_CHECK(!d.tool && !d.pad);
    LUMEN_CHECK(d.buttons == 0 && d.rings == 0 && d.strips == 0 && d.dials == 0);
    LUMEN_CHECK(d.groups.empty());
}

// The sink contract (lx.input.cppm): plain function pointers fired synchronously inside
// dispatch(), the seat must not allocate on the input path, and a callback the consumer
// did not set must never fire. The compositor sets only the routes it serves; a
// half-initialised sink is normal, so every new pointer starts null.
LUMEN_TEST(event_sink_tablet_callbacks_default_to_null) {
    const lx::input::event_sink s{};
    LUMEN_CHECK(s.tablet_tool == nullptr);
    LUMEN_CHECK(s.tablet_pad == nullptr);
    LUMEN_CHECK(s.tablet_added == nullptr);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
