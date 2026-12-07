// The strip's blur ([panel] blur, ext-background-effect-v1) on the standalone panel —
// the pin that died with the in-shell strip and its panel_globals.background_effect,
// back at the panel process's level. Two halves:
//
//   The decision (headless): `[panel] blur` and the manager's capabilities together
//   decide what create_strip passes — null (opaque) unless the config asks for the blur
//   AND the compositor offers it AND the manager bound.
//
//   The request (in-process compositor, one virtual output): a real panel_app binds
//   ext_background_effect_manager_v1 on ITS OWN connection (the strips' — get_background
//   _effect names a strip surface, an id resolves only on its owner connection; a
//   manager marshalled across connections killed the shell six times a session — the
//   recorded lumen-panel-blur-fix crash loop), the strips follow the decision live (a
//   flip is a destroy + create: the buffers are picked at create), and the produced
//   request is accepted on the wire — the roundtrips stay healthy and the re-created
//   strip commits its row translucent. The same rig pins the calendar's Settings
//   button wiring: open_calendar hands the popup the link-forwarding handler, not the
//   nullptr the button fired into (test_panel_bell.cpp's socketpair pin carries the
//   handler → LaunchSettings half).
//
// Harness notes: the pin_rig shape of test_panel_bell — the compositor pumped and
// ticked on a helper thread (a virtual output's wl_output global materializes at the
// first tick_ui, so the ticks run before the panel connects), the app started through
// tray_seam (run()'s start member by member), the app's connection dispatched between
// the flips (run()'s loop's work), every wait bounded.
#include "lumen_test.hpp"
#include "render_node.hpp"

#include <poll.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <thread>

#ifdef LUMEN_PROTOCOL_EXT_BACKGROUND_EFFECT_V1
#include "ext-background-effect-v1-client-protocol.h"
#define LUMEN_TEST_PANEL_BLUR 1
#endif

import std;
import lx.compositor;
import lx.config;
import lx.foundation;
import lx.runtime;
import lx.scheduler;
import lx.shell.panel;

namespace {

#ifdef LUMEN_TEST_PANEL_BLUR

LUMEN_TEST(strip_background_effect_decision_gates_on_config_and_offer) {
    // The decision matrix, headless (the manager stands in as a sentinel: the strip's
    // actual request is the wire pin's subject below). Only config=on + offered=on + a
    // bound manager hands the strip the blur; anything else is the opaque strip.
    lx::panel::panel_app app;
    int sentinel = 0;
    lx::config::config_snapshot c{};
    // Config off (the default): never, whatever the compositor offers.
    lx::panel::blur_seam::offered(app, true);
    lx::panel::blur_seam::manager(app, &sentinel);
    LUMEN_CHECK(lx::panel::blur_seam::for_strip(app) == nullptr);
    // Config on, nothing offered yet (the capabilities event has not run): opaque.
    lx::panel::blur_seam::offered(app, false);
    c.panel.blur = true;
    lx::panel::blur_seam::apply(app, c);
    LUMEN_CHECK(lx::panel::blur_seam::for_strip(app) == nullptr);
    // Config on + offered: the bound manager goes to the strip.
    lx::panel::blur_seam::offered(app, true);
    LUMEN_CHECK(lx::panel::blur_seam::for_strip(app) == &sentinel);
    // Offered, but the manager never bound (no global in the registry): opaque.
    lx::panel::blur_seam::manager(app, nullptr);
    LUMEN_CHECK(lx::panel::blur_seam::for_strip(app) == nullptr);
    // Config off again: the offer and the manager alone stay inert.
    lx::panel::blur_seam::manager(app, &sentinel);
    c.panel.blur = false;
    lx::panel::blur_seam::apply(app, c);
    LUMEN_CHECK(lx::panel::blur_seam::for_strip(app) == nullptr);
}

/// The world's side: the compositor pumped and ticked on a helper thread; the app's
/// start replicated member by member (tray_seam), its connection dispatched in the
/// test. The output global needs the ticks first (it materializes at the first
/// tick_ui — test_panel_bell's pin_rig shape).
struct blur_rig {
    static constexpr const char* k_socket = "lumen-test-panel-blur";

    static lx::compositor::config rig_config() {
        lx::compositor::config c{};
        c.socket_name = k_socket;
        c.target_fps = 30.0;
        c.virtual_outputs = "1280x720";
        return c;
    }

    lx::compositor::compositor comp_{rig_config()};
    std::atomic<bool> pump_{true};
    std::thread pump_thread_;
    lx::panel::panel_app app_;

    blur_rig() {
        LUMEN_CHECK(comp_.start().ok());
        pump_thread_ = std::thread([this] {
            lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
            const int loop_fd = comp_.wayland().event_fd();
            unsigned long long frame = 0;
            double last_tick = 0.0;
            const auto now_ms = [] {
                return std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            };
            while (pump_.load(std::memory_order_acquire)) {
                (void)comp_.wayland().dispatch(0);
                comp_.wayland().flush();
                pollfd pf{loop_fd, POLLIN, 0};
                (void)::poll(&pf, 1, 2);
                const double now = now_ms();
                if (now - last_tick < 16.6)
                    continue;
                last_tick = now;
                lx::scheduler::frame_tick t{};
                t.timestamp_ns =
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               std::chrono::steady_clock::now().time_since_epoch())
                                               .count());
                t.delta_seconds = 1.0 / 60.0;
                t.frame_index = static_cast<unsigned>(++frame);
                comp_.tick_ui(t);
                comp_.wayland().flush();
                (void)comp_.render_and_wait();
                comp_.run_posted_ui_tasks();
                comp_.wayland().flush();
            }
        });
        // A failed CHECK below unwinds past the app (its teardown runs on the
        // still-pumped connection) and must still stop the joinable thread — the
        // startup pin's pump_stop shape.
        struct pump_stop {
            std::atomic<bool>& pump;
            std::thread& t;
            ~pump_stop() {
                pump.store(false, std::memory_order_release);
                if (t.joinable())
                    t.join();
            }
        } stop{pump_, pump_thread_};
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        // The virtual output's global lands shortly after start; a client that connects
        // earlier never sees it (the compositor advertises globals per client at
        // registry bind).
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        // The render node pins the client tier (the in-process compositor names no main
        // device); 0 leaves the automatic choice.
        std::uint64_t device = 0;
        if (const int node = lumen_test::open_render_node(); node >= 0) {
            struct stat st{};
            if (::fstat(node, &st) == 0)
                device = static_cast<std::uint64_t>(st.st_rdev);
            ::close(node);
        }
        LUMEN_CHECK(lx::panel::tray_seam::start(app_, k_socket, device));
        lx::panel::tray_seam::strips(app_);
        // The registry announcement rides the connect's roundtrips: the manager bound
        // on the app's own (the strips') connection, whatever the backend offers.
        for (int i = 0; i < 200 && !lx::panel::blur_seam::bound(app_); ++i) {
            pump_app();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        LUMEN_CHECK(lx::panel::blur_seam::bound(app_) != nullptr);
    }

    ~blur_rig() {
        pump_.store(false, std::memory_order_release);
        if (pump_thread_.joinable())
            pump_thread_.join();
    }

    blur_rig(const blur_rig&) = delete;
    blur_rig& operator=(const blur_rig&) = delete;

    /// run()'s loop's work: one display dispatch per call (the strips' after_dispatch
    /// rides the tick source at the next round of them).
    void pump_app() { lx::panel::globals::pump(app_); }

    /// The app's connection dispatches cleanly (a dead one fails the pin on the spot).
    [[nodiscard]] bool connected() const { return lx::panel::blur_seam::connected(app_); }

    /// The first output's strip record (the tray_seam's accessor; null before outputs).
    auto output(unsigned slot) { return lx::panel::tray_seam::output(app_, slot); }
};

/// ONE rig per process: the wire layer's output globals are process statics, so a
/// second in-process compositor never advertises its output — the rig-using pins share
/// this one (the tray test's note).
blur_rig& shared_rig() {
    static blur_rig rig;
    return rig;
}

LUMEN_TEST(strip_follows_the_blur_decision_live_and_the_wire_accepts_it) {
    // One in-process compositor per process (the wire layer's output globals are
    // process statics) — the rig-using pins share it.
    blur_rig& rig = shared_rig();
    // The strips' first frames (run()'s loop's work: the display source and the tick
    // source on the app's loop — tray_seam::settle's shape, the tray test's 8 s bound).
    LUMEN_CHECK(lx::panel::tray_seam::settle(
        rig.app_, [&] { return lx::panel::tray_seam::strip_drawn(rig.app_, 0); }, 8000));
    auto* o = rig.output(0);
    LUMEN_CHECK(o);
    // The full decision, all three terms. The config term is the live one: the rig's
    // app receives the owner's real config.toml over the zlm_panel_v1 wire (its
    // [panel] blur is whatever the machine is configured for), the offer term this
    // backend's capabilities — the strip followed that decision at its create, and the
    // capabilities listener re-created it when the offer landed after the strips.
    const bool decision = lx::panel::blur_seam::config_blur(rig.app_) &&
                          lx::panel::blur_seam::blur_offered(rig.app_) &&
                          lx::panel::blur_seam::bound(rig.app_) != nullptr;
    LUMEN_CHECK(o->strip.blurred() == decision);

    // The positive case, deterministically: the decision says blur (the capabilities
    // flag of a blur-capable compositor, replayed through the seam where this backend
    // cannot offer one) — the live flip re-creates the strip translucent and the
    // request is accepted on the wire (the roundtrips stay healthy: a bad marshal —
    // the manager on another connection — would kill it, the recorded crash loop).
    lx::config::config_snapshot c{};
    c.panel.blur = true;
    lx::panel::blur_seam::apply(rig.app_, c);
    lx::panel::blur_seam::offered(rig.app_, true);
    lx::panel::blur_seam::rebuild(rig.app_);
    LUMEN_CHECK(lx::panel::tray_seam::settle(
        rig.app_, [&] { return lx::panel::tray_seam::strip_drawn(rig.app_, 0); }, 8000));
    o = rig.output(0);
    LUMEN_CHECK(o && o->strip.blurred() && rig.connected());
    LUMEN_CHECK(o->strip.committed().width > 0);

    // The other way (the toggle's off leg): the strip re-creates opaque, the wire still
    // healthy — the buffers are picked at create, so the flip is a create again.
    lx::panel::blur_seam::offered(rig.app_, false);
    lx::panel::blur_seam::rebuild(rig.app_);
    LUMEN_CHECK(lx::panel::tray_seam::settle(
        rig.app_, [&] { return lx::panel::tray_seam::strip_drawn(rig.app_, 0); }, 8000));
    o = rig.output(0);
    LUMEN_CHECK(o && !o->strip.blurred() && rig.connected());

    // Config off (the default path's shape): inert whatever the offer, opaque again.
    c.panel.blur = false;
    lx::panel::blur_seam::apply(rig.app_, c);
    lx::panel::blur_seam::offered(rig.app_, true);
    lx::panel::blur_seam::rebuild(rig.app_);
    o = rig.output(0);
    LUMEN_CHECK(o && !o->strip.blurred() && rig.connected());
}

LUMEN_TEST(open_calendar_wires_the_settings_button_to_the_link) {
    // The calendar's Settings button (ADR-013): the defect was open_calendar passing
    // nullptr for the popup's on_settings — the button drew, clicked, and fired into
    // the void. The pin drives the production open_calendar on a real strip (the rig's
    // app) and reads back what the popup holds: the link-forwarding handler, not null —
    // and null before any open (the popup stores nothing it was not given).
    blur_rig& rig = shared_rig();
    auto* o = rig.output(0);
    LUMEN_CHECK(o != nullptr);
    LUMEN_CHECK(lx::panel::settings_seam::calendar_handler(rig.app_) == nullptr);
    // The click's serial: the popup requires a non-zero one. The rig's press is the
    // calendar popup test's subject — the compositor's serial validation denies an
    // unmatched grab and leaves the wiring untouched (denied is not an error).
    lx::panel::settings_seam::open_calendar(rig.app_, *o, {600, 0, 40, 32}, 0x1000u);
    LUMEN_CHECK(lx::panel::settings_seam::calendar_handler(rig.app_) ==
                lx::panel::settings_seam::wired_handler());
    // Gone with the popup: close unwires (the next open re-wires, the toggle's shape).
    lx::panel::settings_seam::close_calendar(rig.app_);
    LUMEN_CHECK(lx::panel::settings_seam::calendar_handler(rig.app_) == nullptr);
}

#endif // LUMEN_TEST_PANEL_BLUR

} // namespace

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
