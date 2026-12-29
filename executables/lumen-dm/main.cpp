#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon-keysyms.h>

// The form tests measure loop activity (CPU time, fd readiness).
#ifdef LUMEN_DM_TEST_FORM
#include <poll.h>
#include <time.h>
#endif

import std;
import lx.foundation;
import lx.gfx;
import lx.input;
import lx.layout;
import lx.runtime;
import lx.scene;
import lx.session;
import lx.text;
import lx.trace;
import lx.ui;

#include "field.hpp"
#include "greetd.hpp"
#include "kms_host.hpp"

#ifdef LUMEN_DM_TEST_FORM
namespace lumen::dm {
struct conversation_test {
    static void set_phase(conversation& value, phase state) { value.phase_ = state; }
};
} // namespace lumen::dm
#endif

namespace {

namespace dm = lumen::dm;
constexpr lx::trace::category log_dm{"lumen.dm"};
constexpr lx::runtime::clock_time k_repeat_delay_ns = 400'000'000;
constexpr lx::runtime::clock_time k_repeat_step_ns = 25'000'000;
constexpr lx::runtime::clock_time k_handoff_wait_ns = 50'000'000;
// A prompt phase chain (username → authenticating → secret) settles within this
// window; the form repaints once, at the end of it, instead of flashing through
// every intermediate prompt.
constexpr lx::runtime::clock_time k_phase_settle_ns = 50'000'000;

[[nodiscard]] constexpr bool can_retain_frame(dm::phase phase, std::uint64_t requested,
                                              std::uint64_t presented, bool visible) {
    return phase == dm::phase::started && requested != 0 && presented == requested && visible;
}

static_assert(can_retain_frame(dm::phase::started, 2, 2, true));
static_assert(!can_retain_frame(dm::phase::fatal, 2, 2, true));
static_assert(!can_retain_frame(dm::phase::starting, 2, 2, true));
static_assert(!can_retain_frame(dm::phase::started, 2, 1, true));
static_assert(!can_retain_frame(dm::phase::started, 2, 2, false));

[[nodiscard]] lx::color background() {
    return lx::ui::active_theme().color(lx::ui::tok::surface_background);
}

[[nodiscard]] std::uint32_t background_xrgb() {
    const auto color = background();
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.f, 1.f) * 255.f + 0.5f);
    };
    return (channel(color.r) << 16) | (channel(color.g) << 8) | channel(color.b);
}

[[nodiscard]] bool trusted_session(const char* path) {
    struct stat st{};
    return ::stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 &&
           !(st.st_mode & (S_IWGRP | S_IWOTH)) && (st.st_mode & S_IXOTH);
}

[[nodiscard]] const char* notice_label(dm::notice value) {
    switch (value) {
    case dm::notice::none:
        return nullptr;
    case dm::notice::denied:
        return "Sign-in failed. Check your credentials and try again.";
    case dm::notice::service_error:
        return "Sign-in could not be completed. Try again.";
    case dm::notice::disconnected:
        return "The sign-in service is unavailable.";
    case dm::notice::bad_peer:
    case dm::notice::protocol:
    case dm::notice::uncertain_start:
        return nullptr; // Terminal states are logged and exit for supervision.
    }
    return nullptr;
}

[[nodiscard]] const char* phase_label(dm::phase value) {
    switch (value) {
    case dm::phase::username:
        return "Username";
    case dm::phase::offline:
    case dm::phase::fatal:
        return nullptr;
    case dm::phase::connecting:
    case dm::phase::reporting:
        return "Connecting to the sign-in service…";
    case dm::phase::authenticating:
        return "Checking credentials…";
    case dm::phase::cancelling:
        return "Cancelling sign-in…";
    case dm::phase::starting:
    case dm::phase::started:
        return "Starting your session…";
    case dm::phase::visible:
    case dm::phase::secret:
        return "Enter your response";
    case dm::phase::info:
    case dm::phase::error:
        return nullptr;
    }
    return nullptr;
}

class greeter;
// The root's describe_fn is a plain function pointer: one binding on this UI thread.
thread_local greeter* active = nullptr;

class greeter final : public lx::runtime::event_source {
public:
    greeter(lx::runtime::event_loop& loop, lx::session::logind_session& session, std::string socket,
            std::string command, bool split_vt = false)
        : loop_(loop),
          session_(session),
          kms_(loop, session,
               {.configure =
                    [](void* user, lx::rect2i rect) {
                        return static_cast<greeter*>(user)->configure(rect);
                    },
                .paint =
                    [](void* user, const lx::gfx::pixel_surface& target) {
                        return static_cast<greeter*>(user)->paint(target);
                    },
                .user = this,
                .background_xrgb = background_xrgb(),
                .presented =
                    [](void* user, std::uint64_t revision, bool kernel_event) {
                        auto& self = *static_cast<greeter*>(user);
                        self.presented_revision_ = revision;
                        self.kernel_presented_ = kernel_event;
                        if (self.painted_revision_ == revision)
                            self.presented_field_ = self.painted_field_;
                    }}),
          conversation_(
              loop, std::move(socket), std::move(command), [this] { changed(); }, split_vt),
          split_vt_(split_vt) {
        repeat_.set_enabled(false);
        handoff_timeout_.set_enabled(false);
        settle_.set_enabled(false);
        form_fade_.set(1.f);
    }

    ~greeter() override {
        stopping_ = true;
        loop_.set_after_dispatch({});
        loop_.remove_source(&repeat_);
        loop_.remove_source(&handoff_timeout_);
        loop_.remove_source(&settle_);
        loop_.remove_source(this);
        if (input_source_) {
            loop_.remove_source(&*input_source_);
            input_.set_sink({});
            input_.suspend();
        }
        reset_compose();
        conversation_.clear_input();
        kms_.close(retain_revision_);
        lx::ui::set_ui_resources({});
        active = nullptr;
    }

    [[nodiscard]] lx::result<void> open() {
        if (!arena_.valid())
            return lx::make_error(lx::error_domain::io, 0, "cannot allocate greeter form arena");
        lx::ui::ui_resources resources{};
        resources.text = {{}, &glyphs_, nullptr};
        lx::ui::set_ui_resources(resources);
        active = this;
        root_.set_describer(&describe);
        make_compose();

        if (auto result = session_.set_listener({
                .device_paused =
                    [](unsigned maj, unsigned min, lx::session::device_pause kind, void* user) {
                        static_cast<greeter*>(user)->record_pause(maj, min, kind);
                    },
                .device_resumed =
                    [](unsigned maj, unsigned min, int, void* user) {
                        auto& self = *static_cast<greeter*>(user);
                        self.resume_owed_ |= self.kms_.owns_device(maj, min);
                    },
                .active_changed =
                    [](bool foreground, void* user) {
                        auto& self = *static_cast<greeter*>(user);
                        self.pause_owed_ |= !foreground;
                        self.resume_owed_ |= foreground;
                    },
                .vt_switch_failed =
                    [](const char*, void* user) {
                        static_cast<greeter*>(user)->switch_failed_ = true;
                    },
                .user = this,
            });
            !result)
            return result;
        if (session_.bus_fd() < 0)
            return lx::make_error(lx::io_err::broken_pipe, "logind bus is not available");
        // At simultaneous readiness, handle a pending session loss before input or KMS.
        loop_.add_source(this);
        loop_.add_source(&repeat_);
        loop_.add_source(&handoff_timeout_);
        loop_.add_source(&settle_);
        kms_.request_frame(frame_revision_);
        if (auto result = kms_.open(); !result)
            return result;
        if (session_.is_active()) {
            if (auto result = resume_input(); !result)
                return result;
            engaged_ = true;
        } else {
            kms_.suspend();
        }
        loop_.set_after_dispatch([this] { update_form(); });
        if (engaged_)
            start_conversation();
        update_form();
        return {};
    }

    void stop() {
        retain_revision_ = 0;
        stopping_ = true;
        loop_.quit(conversation_.view().exit_code().value_or(1));
    }

private:
#ifdef LUMEN_DM_TEST_FORM
    friend bool test_form_pixels();
    friend bool test_pause_idles();
    friend bool test_pause_idles_libinput();
#endif

    [[nodiscard]] lx::result<void> configure(lx::rect2i rect) {
        const int scale = kms_.scale();
        if (scale <= 0 || rect.width < scale || rect.height < scale)
            return lx::invalid_argument("invalid greeter form extent");
        // A release following an output change must not click at the old target.
        presented_revision_ = 0;
        painted_revision_ = 0;
        presented_field_.bounds = {};
        cancel_pointer();
        form_ = rect;
        root_.set_scale(static_cast<float>(scale));
        root_.set_bounds({0, 0, rect.width / scale, rect.height / scale});
        return {};
    }

    [[nodiscard]] lx::result<void> paint(const lx::gfx::pixel_surface& target) {
        if (root_.tick(draws_)) {
            draws_.batch_for_render();
            if (painted_revision_ != frame_revision_) {
                painted_field_ = dm::snapshot_field(root_.tree());
                painted_revision_ = frame_revision_;
            }
        }
        const lx::gfx::ui_stream stream{
            .refs = draws_.refs(),
            .batches = draws_.batches(),
            .quads = draws_.quad_instances(),
            .shadows = draws_.shadow_instances(),
            .sprites = draws_.sprite_instances(),
            .underlines = draws_.underline_instances(),
        };
        lx::gfx::damage_region full{};
        full.set_full();
        const auto result = renderer_.draw(target, stream, &atlas_, full, background());
        if (!result)
            return result.get_error();
        return {};
    }

    [[nodiscard]] bool seat_active() const {
        return engaged_ && !stopping_ && !vt_switch_pending_ && handoff_revision_ == 0;
    }

    [[nodiscard]] bool form_presented() const {
        return seat_active() && !cancel_pointer_owed_ && kms_.content_visible() &&
               presented_revision_ >= form_revision_;
    }

    [[nodiscard]] bool accepts_input() const {
        return form_presented() && (!split_vt_ || presentation_reported_) &&
               conversation_.view().state != dm::phase::reporting;
    }

    void update_form() {
        if (stopping_ || !engaged_)
            return;
        if (can_retain_frame(conversation_.view().state, handoff_revision_, presented_revision_,
                             kms_.content_visible())) {
            retain_revision_ = handoff_revision_;
            stopping_ = true;
            loop_.quit(0);
            return;
        }
        if (std::exchange(cancel_pointer_owed_, false))
            cancel_pointer();
        const auto display = kms_.display_rect();
        if (display.width <= 0 || display.height <= 0) {
            if (display_present_) {
                display_present_ = false;
                clear_focus();
            }
            return;
        }
        display_present_ = true;
        // Readiness waits for the settled, fully faded prompt: the broker must not
        // take the VT (and interactive logging must not fire) while only the form
        // headings are on screen. fade_pending_ covers the settle window before the
        // tween starts; running() covers the fade itself.
        if (keyboard_ready_ && form_presented() && !fade_pending_ && !form_fade_.running() &&
            conversation_.view().state == dm::phase::username) {
            if (split_vt_ && !presentation_reported_) {
                if (!kernel_presented_) {
                    // A blocking modeset can be the only initial frame. Request a
                    // kernel flip before reporting the greeter ready to the broker.
                    kms_.request_frame(frame_revision_);
                    return;
                }
                presentation_reported_ = true;
                conversation_.report_presented();
                return;
            }
            if (!interactive_logged_) {
                interactive_logged_ = true;
                log_dm.info("greeter_interactive timestamp_ns={}", loop_.now());
            }
        }
        if (form_fade_.running()) {
            // The tween is re-sampled by the describer each frame until it settles.
            root_.set_describer(&describe);
            kms_.request_frame(frame_revision_);
        } else if (root_.wants_frame()) {
            kms_.request_frame(frame_revision_);
        }
    }

    [[nodiscard]] static int open_input(const char* path, int flags, void* user) {
        auto& session = *static_cast<lx::session::logind_session*>(user);
        bool inactive = false;
        auto device = session.take_device_path(path, &inactive);
        if (!device)
            return -EACCES;
        const int fd = device->get();
        if (inactive) {
            session.release_device_fd(fd);
            return -EACCES;
        }
        const int current = ::fcntl(fd, F_GETFL);
        if (current < 0 ||
            ::fcntl(fd, F_SETFL, (current & ~O_NONBLOCK) | (flags & O_NONBLOCK)) < 0) {
            const int error = errno;
            session.release_device_fd(fd);
            return -error;
        }
        return device->release();
    }

    [[nodiscard]] lx::result<void> resume_input() {
        if (!input_source_) {
            auto opened = lx::input::input_manager::open(
                {
                    .open_device = open_input,
                    .close_device =
                        [](int fd, void* user) {
                            static_cast<lx::session::logind_session*>(user)->release_device_fd(fd);
                            ::close(fd);
                        },
                    .user = &session_,
                },
                "seat0");
            if (!opened)
                return opened.get_error();
            input_ = std::move(*opened);
            if (input_.fd() < 0)
                return lx::make_error(lx::io_err::broken_pipe, "input event fd is not available");
            input_.set_sink({
                .pointer_motion =
                    [](const lx::input::pointer_motion_event& event, void* user) {
                        static_cast<greeter*>(user)->pointer_motion(event);
                    },
                .pointer_button =
                    [](const lx::input::pointer_button_event& event, void* user) {
                        static_cast<greeter*>(user)->pointer_button(event);
                    },
                .key = [](const lx::input::key_event& event,
                          void* user) { static_cast<greeter*>(user)->key(event); },
                .touch = [](const lx::input::touch_event& event,
                            void* user) { static_cast<greeter*>(user)->touch(event); },
                .device_added =
                    [](const char*, bool keyboard, bool, bool, bool, void* user) {
                        static_cast<greeter*>(user)->keyboard_ready_ |= keyboard;
                    },
                .user = this,
            });
            input_source_.emplace(input_.fd(), [this] { input_ready(); });
        } else if (auto result = input_.resume(); !result) {
            return result;
        }
        // Paused input is out of the loop (pause_session); it is back before anything is read.
        watch_input();
        // Initial hotplug events and LED initialization need not wait for another wake.
        (void)input_.dispatch();
        input_.update_leds();
        return {};
    }

    // A paused or stopping greeter must not read libinput's queue: while it is paused the
    // source is not in the loop at all (see watch_input).
    void input_ready() {
        if (engaged_ && !stopping_)
            (void)input_.dispatch();
    }

    // The input fd is in the loop only while the greeter is engaged. Suspending libinput
    // queues its neutral-state events outside dispatch() and latches a wake byte on its own
    // tickle pipe to announce them; only dispatch() drains that byte. Left registered, a
    // paused greeter woke on it forever without ever reading it: the split-VT replacement
    // greeter spun at ~96 % CPU for hours once the session's compositor exited (2026-12-28).
    void watch_input() { loop_.add_source(&*input_source_); }
    void unwatch_input() { loop_.remove_source(&*input_source_); }

    bool prepare(lx::runtime::clock_time& timeout) override {
        timeout = session_.dispatch_timeout_ns();
        return bus_ready_ || timeout == 0;
    }

    bool check() override { return bus_ready_ || session_.dispatch_timeout_ns() == 0; }
    [[nodiscard]] int poll_fd() const override { return session_.bus_fd(); }
    void on_readable() override { bus_ready_ = true; }

    bool dispatch() override {
        bus_ready_ = false;
        session_.dispatch();
        if (session_.bus_fd() < 0 || event_overflow_) {
            abort(lx::make_error(lx::io_err::broken_pipe, "greeter logind event stream failed"));
            return true;
        }
        apply_session_events();
        return true;
    }

    struct device_event {
        unsigned major;
        unsigned minor;
        lx::session::device_pause kind;
    };

    void record_pause(unsigned major, unsigned minor, lx::session::device_pause kind) {
        if (!session_.holds_device(major, minor))
            return;
        if (kind != lx::session::device_pause::gone)
            pause_owed_ = true;
        if (kind != lx::session::device_pause::force &&
            !device_events_.try_push_back({major, minor, kind}))
            event_overflow_ = true;
    }

    void apply_session_events() {
        const bool pause = std::exchange(pause_owed_, false);
        const bool resume = std::exchange(resume_owed_, false);
        if (pause || !session_.is_active()) {
            vt_switch_pending_ = false;
            pause_session();
        }
        for (const auto& event : device_events_) {
            if (event.kind == lx::session::device_pause::gone) {
                if (kms_.owns_device(event.major, event.minor))
                    kms_.device_gone(event.major, event.minor);
            } else if (session_.holds_device(event.major, event.minor)) {
                session_.complete_pause(event.major, event.minor);
            }
        }
        device_events_.clear();
        if (std::exchange(switch_failed_, false)) {
            vt_switch_pending_ = false;
            log_dm.warn("greeter VT switch was refused by logind");
        }
        if (!stopping_ && resume && session_.is_active()) {
            // Active can precede DRM master restoration. Retry on the matching ResumeDevice
            // even when the input seat was already resumed on the Active edge.
            if (auto result = kms_.resume(); !result) {
                abort(result.get_error());
                return;
            }
            if (!engaged_) {
                if (auto result = resume_input(); !result) {
                    abort(result.get_error());
                    return;
                }
                engaged_ = true;
                start_conversation();
            }
        }
    }

    void start_conversation() {
        if (!greetd_started_) {
            greetd_started_ = true;
            conversation_.reconnect();
        }
    }

    void abort(lx::error error) {
        log_dm.error(error);
        stopping_ = true;
        pause_session();
        loop_.quit(conversation_.view().exit_code().value_or(1));
    }

    void pause_session() {
        if (!std::exchange(engaged_, false))
            return;
        clear_focus();
        presented_revision_ = 0;
        kms_.suspend();
        input_.suspend();
        unwatch_input();
        auto& seat = input_.default_seat();
        seat.clear_pressed();
        (void)seat.keymap().reset_depressed();
    }

    void clear_focus() {
        cancel_pointer();
        stop_repeat();
        reset_compose();
        const auto screen = conversation_.view();
        if (screen.state == dm::phase::secret && screen.mask_length != 0) {
            invalidate_form_revision();
            conversation_.clear_input();
        }
    }

    void cancel_pointer() {
        touch_slot_.reset();
        root_.pointer_cancel();
        root_.pointer_leave();
    }

    [[nodiscard]] lx::point2i position(double x, double y) const {
        const auto display = kms_.display_rect();
        return {display.x + static_cast<int>(std::clamp(x, 0.0, double(display.width - 1))),
                display.y + static_cast<int>(std::clamp(y, 0.0, double(display.height - 1)))};
    }

    [[nodiscard]] lx::point2i logical_point(lx::point2i point) const {
        const int scale = kms_.scale();
        return {(point.x - form_.x) / scale, (point.y - form_.y) / scale};
    }

    void press_field(lx::point2i point) {
        if (!conversation_.editable())
            return;
        if (const auto caret = presented_field_.caret_at(logical_point(point))) {
            reset_compose();
            stop_repeat();
            conversation_.place_caret(*caret);
        }
    }

    bool route_position(lx::point2i point) {
        const lx::point2i local{point.x - form_.x, point.y - form_.y};
        if (local.x < 0 || local.y < 0 || local.x >= form_.width || local.y >= form_.height) {
            root_.pointer_leave();
            return false;
        }
        root_.pointer_move(logical_point(point));
        return true;
    }

    void pointer_motion(const lx::input::pointer_motion_event& event) {
        if (!seat_active() || touch_slot_)
            return;
        const auto display = kms_.display_rect();
        if (display.width <= 0 || display.height <= 0)
            return;
        if (!pointer_initialized_) {
            pointer_x_ = display.width / 2.0;
            pointer_y_ = display.height / 2.0;
            pointer_initialized_ = true;
        }
        pointer_x_ = std::clamp(event.absolute ? event.x * display.width : pointer_x_ + event.dx,
                                0.0, double(display.width - 1));
        pointer_y_ = std::clamp(event.absolute ? event.y * display.height : pointer_y_ + event.dy,
                                0.0, double(display.height - 1));
        const auto point = position(pointer_x_, pointer_y_);
        kms_.move_pointer(point.x, point.y);
        if (accepts_input())
            (void)route_position(point);
    }

    void pointer_button(const lx::input::pointer_button_event& event) {
        if (!accepts_input() || touch_slot_ || event.which != lx::input::button::left)
            return;
        if (event.device_removed) {
            cancel_pointer();
        } else if (pointer_initialized_) {
            const auto point = position(pointer_x_, pointer_y_);
            if (route_position(point)) {
                if (event.pressed)
                    press_field(point);
                root_.pointer_button(lx::ui::mouse_button::left, event.pressed);
            } else if (!event.pressed) {
                root_.pointer_cancel();
            }
        }
    }

    void touch(const lx::input::touch_event& event) {
        using phase = lx::input::touch_event::phase;
        if (!accepts_input())
            return;
        if (event.kind == phase::cancel) {
            cancel_pointer();
            return;
        }
        if (event.kind == phase::down) {
            if (touch_slot_)
                return;
            root_.pointer_cancel();
            touch_slot_ = event.slot;
        } else if (touch_slot_ != event.slot) {
            return;
        }
        if (event.kind == phase::up) {
            touch_slot_.reset();
            root_.pointer_button(lx::ui::mouse_button::left, false);
            root_.pointer_leave();
            return;
        }
        const auto display = kms_.display_rect();
        const auto point = position(event.x * display.width, event.y * display.height);
        if (!route_position(point)) {
            root_.pointer_cancel();
        } else if (event.kind == phase::down) {
            press_field(point);
            root_.pointer_button(lx::ui::mouse_button::left, true);
        }
    }

    void key(const lx::input::key_event& event) {
        if (!seat_active())
            return;
        if (!event.pressed) {
            if (repeat_key_ == event.evdev_keycode)
                stop_repeat();
            if (event.device_removed)
                reset_compose();
            return;
        }
        auto& keymap = input_.default_seat().keymap();
        const unsigned sym = keymap.keysym(event.evdev_keycode);
        const auto mods = keymap.named();
        unsigned vt = 0;
        if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12)
            vt = sym - XKB_KEY_XF86Switch_VT_1 + 1;
        else if (mods.ctrl && mods.alt && event.evdev_keycode >= KEY_F1 &&
                 event.evdev_keycode <= KEY_F10)
            vt = event.evdev_keycode - KEY_F1 + 1;
        else if (mods.ctrl && mods.alt &&
                 (event.evdev_keycode == KEY_F11 || event.evdev_keycode == KEY_F12))
            vt = event.evdev_keycode - KEY_F11 + 11;
        if (vt != 0) {
            if (vt != session_.vt_number()) {
                if (auto result = session_.switch_vt(vt); !result) {
                    log_dm.warn("greeter could not request VT switch: {}",
                                lx::format_error(result.get_error()));
                } else {
                    vt_switch_pending_ = true;
                    clear_focus();
                }
            }
            return;
        }
        input_.update_leds();
        if (!accepts_input())
            return;
        const auto old_revision = form_revision_;
        const bool repeatable = handle_key(event.evdev_keycode, false);
        if (repeatable && keymap.repeats(event.evdev_keycode) && form_revision_ == old_revision) {
            repeat_key_ = event.evdev_keycode;
            repeat_.schedule_at(loop_.now() + k_repeat_delay_ns);
        }
    }

    // Rebase both maps: either their frame is on screen now or it can be next.
    void edit_input(auto edit) {
        const auto length = [](const dm::screen& value) -> std::size_t {
            if (value.state == dm::phase::secret)
                return value.mask_length;
            return std::ranges::count_if(value.visible_value, dm::field_detail::scalar_start);
        };
        const auto before = conversation_.view();
        const auto old_length = length(before);
        edit();
        const auto after = conversation_.view();
        const auto new_length = length(after);
        if (old_length == new_length)
            return;
        const auto first = std::min(before.caret_index, after.caret_index);
        const auto removed = old_length > new_length ? old_length - new_length : 0;
        const auto inserted = new_length > old_length ? new_length - old_length : 0;
        painted_field_.rebase(first, removed, inserted);
        presented_field_.rebase(first, removed, inserted);
    }

    bool handle_key(unsigned code, bool repeated) {
        auto& keymap = input_.default_seat().keymap();
        const unsigned sym = keymap.keysym(code);
        if (conversation_.editable()) {
            switch (sym) {
            case XKB_KEY_BackSpace:
                reset_compose();
                edit_input([this] { conversation_.erase(); });
                return true;
            case XKB_KEY_Delete:
                reset_compose();
                edit_input([this] { conversation_.erase_forward(); });
                return true;
            case XKB_KEY_Left:
            case XKB_KEY_Right:
                reset_compose();
                conversation_.move_caret((sym == XKB_KEY_Left) != presented_field_.rtl ? -1 : 1);
                return true;
            case XKB_KEY_Home:
            case XKB_KEY_End:
                reset_compose();
                conversation_.place_caret(sym == XKB_KEY_Home ? 0 : std::string_view::npos);
                return false;
            default:
                break;
            }
        }
        if (!repeated && sym == XKB_KEY_Escape) {
            reset_compose();
            edit_input([this] { conversation_.cancel(); });
        } else if (!repeated && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) {
            reset_compose();
            submit_conversation();
        } else if (conversation_.editable()) {
            const auto mods = keymap.named();
            if (!mods.ctrl && !mods.super)
                return type_key(code, sym);
        }
        return false;
    }

    void stop_repeat() {
        repeat_key_.reset();
        repeat_.set_enabled(false);
    }

    void repeat_key() {
        if (!repeat_key_ || !accepts_input() || !handle_key(*repeat_key_, true))
            stop_repeat();
    }

    void make_compose() {
        const char* locale = nullptr;
        for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
            locale = ::getenv(name);
            if (locale && locale[0])
                break;
        }
        const std::unique_ptr<xkb_context, decltype(&xkb_context_unref)> xkb{
            xkb_context_new(XKB_CONTEXT_NO_FLAGS), &xkb_context_unref};
        if (!xkb)
            return;
        const std::unique_ptr<xkb_compose_table, decltype(&xkb_compose_table_unref)> table{
            xkb_compose_table_new_from_locale(xkb.get(), locale && locale[0] ? locale : "C",
                                              XKB_COMPOSE_COMPILE_NO_FLAGS),
            &xkb_compose_table_unref};
        if (table)
            compose_.reset(xkb_compose_state_new(table.get(), XKB_COMPOSE_STATE_NO_FLAGS));
    }

    void reset_compose() {
        if (compose_)
            xkb_compose_state_reset(compose_.get());
    }

    // Typed UTF-8 goes directly from xkbcommon into the conversation, never through lx.ui.
    bool type_key(unsigned code, unsigned keysym) {
        if (compose_ &&
            xkb_compose_state_feed(compose_.get(), keysym) == XKB_COMPOSE_FEED_ACCEPTED) {
            switch (xkb_compose_state_get_status(compose_.get())) {
            case XKB_COMPOSE_COMPOSING:
                return false;
            case XKB_COMPOSE_COMPOSED: {
                char utf8[64]{};
                const int n = xkb_compose_state_get_utf8(compose_.get(), utf8, sizeof(utf8));
                reset_compose();
                const bool got_text = n > 0 && static_cast<std::size_t>(n) < sizeof(utf8);
                if (got_text)
                    edit_input([&] { conversation_.append({utf8, static_cast<std::size_t>(n)}); });
                ::explicit_bzero(utf8, sizeof(utf8));
                return got_text;
            }
            case XKB_COMPOSE_CANCELLED:
                reset_compose();
                return false;
            case XKB_COMPOSE_NOTHING:
                break;
            }
        }
        char utf8[8]{};
        const auto n = input_.default_seat().keymap().utf8(code, utf8, sizeof(utf8));
        if (n > 0 && n < sizeof(utf8))
            edit_input([&] { conversation_.append({utf8, n}); });
        ::explicit_bzero(utf8, sizeof(utf8));
        return n > 0 && n < sizeof(utf8);
    }

    // Advance for prompt and action changes, not for ordinary typing or hover. The host
    // may paint later in this same dispatch pass, so set the revision before it can do so.
    void invalidate_form_revision() {
        form_revision_ = ++frame_revision_;
        kms_.request_frame(frame_revision_);
    }

    void begin_handoff() {
        handoff_revision_ = frame_revision_;
        root_.set_describer(&describe);
        handoff_timeout_.schedule_at(loop_.now() + k_handoff_wait_ns);
    }

    void changed() {
        const auto screen = conversation_.view();
        const bool phase_changed = screen.state != last_phase_;
        const bool notice_changed = screen.status != last_notice_;
        if (phase_changed || notice_changed) {
            // A button can call changed() during pointer dispatch: do not reenter the root.
            cancel_pointer_owed_ = true;
        }
        if (phase_changed) {
            reset_compose();
            stop_repeat();
            last_phase_ = screen.state;
            if (screen.state != dm::phase::authenticating)
                submitted_.valid = false;
        }
        if (notice_changed) {
            switch (screen.status) {
            case dm::notice::disconnected:
                log_dm.warn("sign-in service disconnected");
                break;
            case dm::notice::service_error:
                log_dm.warn("sign-in service rejected a request");
                break;
            case dm::notice::bad_peer:
                log_dm.error("greetd socket or peer verification failed");
                break;
            case dm::notice::protocol:
                log_dm.error("invalid greetd protocol response");
                break;
            case dm::notice::uncertain_start:
                log_dm.error("greetd session start not confirmed");
                break;
            default:
                break;
            }
            last_notice_ = screen.status;
        }
        if (screen.state == dm::phase::started && !stopping_ && engaged_ && session_.is_active()) {
            invalidate_form_revision();
            begin_handoff();
        } else if (const auto exit = screen.exit_code()) {
            stopping_ = true;
            loop_.quit(*exit);
        } else if (!stopping_) {
            if (phase_changed) {
                // Prompt phases arrive a few milliseconds apart. Let the chain settle,
                // then paint once with the final prompt and fade it in.
                fade_pending_ = true;
                settle_.schedule_at(loop_.now() + k_phase_settle_ns);
            } else {
                // This repaint may be the first look at the settled phase (a notice
                // arriving inside the settle window): fade it in here, not at settle.
                if (fade_pending_)
                    start_body_fade();
                kms_.request_frame(++frame_revision_);
                root_.set_describer(&describe);
            }
        }
    }

    // Starts (or continues) the body fade-in for the settled phase. Retargeting
    // while a fade runs keeps already-painted content from blanking for a frame.
    void start_body_fade() {
        fade_pending_ = false;
        if (form_fade_.running())
            form_fade_.retarget(1.f, lx::ui::k_motion_ms);
        else
            form_fade_.start(0.f, 1.f, lx::ui::k_motion_ms);
    }

    // The settle timer: the pending prompt chain has ended; paint the final prompt
    // once and fade it in. Paused sessions latch the request until they resume.
    void settle_phase() {
        if (stopping_)
            return;
        if (fade_pending_)
            start_body_fade();
        invalidate_form_revision();
        root_.set_describer(&describe);
    }

    // Snapshot what was submitted so the field can hold it, dimmed, while it is
    // checked. Secret input is kept as a bullet count, never as text.
    void submit_conversation() {
        if (const auto screen = conversation_.view(); screen.state == dm::phase::username ||
                                                      screen.state == dm::phase::visible ||
                                                      screen.state == dm::phase::secret) {
            submitted_.text = std::string{screen.visible_value};
            submitted_.mask_chars = screen.mask_length;
            submitted_.valid = true;
        }
        conversation_.submit();
    }

    static lx::ui::child describe(lx::ui::build_context& build) {
        using namespace lx::ui;
        using lx::layout::px;
        const auto screen = active->conversation_.view();
        const auto copy = [&](std::string_view text) -> const char* {
            if (text.empty())
                return "";
            auto* out = build.alloc_chars(static_cast<unsigned>(text.size() + 1));
            if (!out)
                return "";
            std::ranges::copy(text, out);
            out[text.size()] = '\0';
            return out;
        };
        const auto submit = [](int) { active->submit_conversation(); };
        const auto cancel = [](int) { active->conversation_.cancel(); };
        const auto primary = [&](const char* title, bool enabled = true) -> child {
            return button(title)
                .tint(tint_color::accent)
                .size(button_size::large)
                .on_press(submit)
                .disabled(!enabled);
        };
        const auto secondary = button("Cancel")
                                   .style(button_style::outlined_ghost)
                                   .size(button_size::large)
                                   .on_press(cancel);
        const bool editable = active->conversation_.editable();
        const bool message = screen.state == dm::phase::info || screen.state == dm::phase::error;
        const bool authenticating = screen.state == dm::phase::authenticating;
        std::array<child, 6> parts{};
        std::size_t n = 0;
        parts[n++] = label("LUMEN").color(tok::text_accent).size_px(13).bold();
        parts[n++] = label("Sign in").size_px(27).bold();
        if (screen.state == dm::phase::started) {
            parts[n++] = label("Starting your session…");
            return div(style{}
                           .size_full()
                           .p(px(24))
                           .bg(tok::surface_background)
                           .flex_col()
                           .items_center()
                           .justify_center()
                           .gap(px(12)),
                       {parts.data(), n});
        }
        // Everything below the headings follows the prompt phase: it is painted once
        // per settled phase and fades in as one body, so a prompt chain cannot flash
        // the form through its intermediate states.
        std::array<child, 4> body_parts{};
        std::size_t b = 0;
        if (const char* status = notice_label(screen.status))
            body_parts[b++] = label(status).color(tok::text_muted);
        if (!screen.prompt.empty())
            body_parts[b++] = label(copy(screen.prompt))
                                  .color(screen.state == dm::phase::error ? tok::error : tok::text);
        else if (const char* hint = phase_label(screen.state))
            body_parts[b++] = label(hint);

        if (editable)
            body_parts[b++] =
                dm::greeter_field(screen.visible_value, screen.state == dm::phase::secret,
                                  screen.mask_length, screen.caret_index);
        else if (authenticating && active->submitted_.valid)
            body_parts[b++] =
                dm::greeter_field(active->submitted_.text, active->submitted_.mask_chars > 0,
                                  active->submitted_.mask_chars, 0, false);

        const bool can_submit = editable || message || screen.state == dm::phase::offline;
        std::array<child, 2> actions{};
        std::size_t a = 0;
        if (screen.state != dm::phase::username && (editable || message || authenticating))
            actions[a++] = secondary;
        if (can_submit || authenticating)
            actions[a++] =
                primary(screen.state == dm::phase::offline ? "Retry" : "Continue", can_submit);
        if (a)
            body_parts[b++] =
                div(style{}.w_full().flex_row().justify_end().gap(px(10)), {actions.data(), a});

        const child body =
            div(style{}.w_full().flex_col().gap(px(12)).opacity(active->form_fade_.value()),
                {body_parts.data(), b});
        parts[n++] = body;

        const child form =
            div(style{}.w_full().max_w(px(420)).flex_col().gap(px(12)), {parts.data(), n});
        return div(style{}
                       .size_full()
                       .p(px(24))
                       .bg(tok::surface_background)
                       .flex_col()
                       .items_center()
                       .justify_center(),
                   {&form, 1});
    }

    lx::runtime::event_loop& loop_;
    lx::session::logind_session& session_;
    lx::runtime::memory_arena arena_{64 * 1024};
    lx::gfx::atlas atlas_{};
    lx::text::glyph_cache glyphs_{atlas_};
    lx::scene::draw_list draws_{};
    lx::gfx::ui_cpu_renderer renderer_{};
    lx::ui::ui_root root_{arena_};
    dm::kms_host kms_;
    lx::input::input_manager input_{};
    std::optional<lx::runtime::fd_source> input_source_{};
    lx::runtime::timer_source repeat_{k_repeat_step_ns, [this] { repeat_key(); }};
    lx::runtime::timer_source handoff_timeout_{0, [this] { stop(); }, false};
    lx::runtime::timer_source settle_{0, [this] { settle_phase(); }, false};
    dm::conversation conversation_;
    const bool split_vt_;
    lx::rect2i form_{};
    dm::field_hit_map painted_field_{};
    dm::field_hit_map presented_field_{};

    // What the last submit sent, held dimmed on screen only while it is checked.
    // Secret input never leaves the conversation: only the bullet count is kept.
    struct submitted_prompt {
        std::string text;
        std::size_t mask_chars = 0;
        bool valid = false;
    };
    submitted_prompt submitted_{};
    // Fades the form body in when a prompt phase settles; 1 when no fade is due.
    lx::ui::transition form_fade_{};
    // A phase chain is waiting for its settle paint (or an earlier repaint took it).
    bool fade_pending_ = false;
    std::uint64_t painted_revision_ = 0;
    std::uint64_t frame_revision_ = 1;
    std::uint64_t form_revision_ = 1;
    std::uint64_t presented_revision_ = 0;
    std::uint64_t handoff_revision_ = 0;
    std::uint64_t retain_revision_ = 0;
    double pointer_x_ = 0.0;
    double pointer_y_ = 0.0;
    std::optional<unsigned> repeat_key_{};
    std::optional<int> touch_slot_{};
    // logind holds at most 64 devices; overflow fails closed rather than dropping a pause.
    std::inplace_vector<device_event, 64> device_events_{};
    bool engaged_ = false;
    bool greetd_started_ = false;
    bool stopping_ = false;
    bool bus_ready_ = false;
    bool pause_owed_ = false;
    bool resume_owed_ = false;
    bool switch_failed_ = false;
    bool event_overflow_ = false;
    bool cancel_pointer_owed_ = false;
    bool vt_switch_pending_ = false;
    bool display_present_ = false;
    bool keyboard_ready_ = false;
    bool kernel_presented_ = false;
    bool presentation_reported_ = false;
    bool interactive_logged_ = false;
    bool pointer_initialized_ = false;
    dm::phase last_phase_ = dm::phase::offline;
    dm::notice last_notice_ = dm::notice::none;
    std::unique_ptr<xkb_compose_state, decltype(&xkb_compose_state_unref)> compose_{
        nullptr, &xkb_compose_state_unref};
};

int fail(lx::error error) {
    log_dm.error(error);
    return 1;
}

#ifdef LUMEN_DM_TEST_FORM
// Test clock for the form: the fade tween is sampled deterministically against it.
std::uint64_t dm_test_ui_clock_ns = 1'000'000'000;

// Exercise the real greeter form and rasterizer without opening logind or a DRM device.
bool test_form_pixels() {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::ui::set_active_builtin_theme(lx::ui::appearance::dark);
    lx::ui::set_ui_clock([] { return dm_test_ui_clock_ns; });
    lx::runtime::event_loop loop{};
    lx::session::logind_session session{};
    greeter view{loop, session, {}, {}};
    lx::ui::ui_resources resources{};
    resources.text = {{}, &view.glyphs_, nullptr};
    lx::ui::set_ui_resources(resources);
    active = &view;
    view.root_.set_describer(&greeter::describe);
    constexpr lx::rect2i bounds{0, 0, 468, 360};
    if (!view.configure(bounds))
        return false;
    std::vector<std::uint32_t> pixels(bounds.width * bounds.height);
    const lx::gfx::pixel_surface target{
        .pixels = reinterpret_cast<unsigned char*>(pixels.data()),
        .width = bounds.width,
        .height = bounds.height,
        .stride = bounds.width * sizeof(std::uint32_t),
        .format = static_cast<lx::fourcc>(lx::pixel_format::xrgb8888),
    };
    if (!view.paint(target))
        return false;
    // Reject a frame that only cleared the form canvas, without painting the form.
    const auto painted = [&](auto first, auto last) {
        return std::count_if(first, last, [](std::uint32_t pixel) {
            return (pixel & 0x00ff'ffffu) != background_xrgb();
        });
    };
    const auto middle = pixels.begin() + pixels.size() / 2;
    if (painted(pixels.begin(), middle) <= 100 || painted(middle, pixels.end()) <= 100)
        return false;

    const auto draw_field = [&](lx::ui::describe_fn describe_field) {
        view.root_.set_describer(describe_field);
        ++view.frame_revision_;
        return view.paint(target).has_value();
    };
    const auto caret_color = lx::ui::active_theme().color(lx::ui::tok::player0_cursor);
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.f, 1.f) * 255.f + 0.5f);
    };
    const auto caret_pixel =
        (channel(caret_color.r) << 16) | (channel(caret_color.g) << 8) | channel(caret_color.b);
    const auto caret_column = [&]() -> int {
        const auto b = view.painted_field_.bounds;
        const int y = b.y + b.height / 2;
        for (int x = b.x; x < b.x + b.width; ++x) {
            if ((pixels[y * bounds.width + x] & 0x00ff'ffffu) == caret_pixel)
                return x;
        }
        return -1;
    };
    if (!draw_field(+[](lx::ui::build_context&) { return dm::greeter_field({}, false, 0, 0); }))
        return false;
    const int empty = caret_column();
    if (empty < 0 ||
        !draw_field(+[](lx::ui::build_context&) { return dm::greeter_field("abc", false, 0, 1); }))
        return false;
    const int middle_caret = caret_column();
    const auto b = view.painted_field_.bounds;
    const lx::point2i hit{middle_caret, b.y + b.height / 2};
    if (middle_caret <= empty || view.painted_field_.caret_at(hit) != 1)
        return false;
    // An insertion before this still-visible stop must not shift a click to the wrong gap.
    auto shown = view.painted_field_;
    shown.rebase(0, 0, 1);
    if (shown.caret_at(hit) != 2)
        return false;
    shown.rebase(0, 1, 0);
    if (shown.caret_at(hit) != 1)
        return false;
    if (!draw_field(
            +[](lx::ui::build_context&) { return dm::greeter_field("abc", false, 0, 3); }) ||
        caret_column() <= middle_caret)
        return false;
    if (!draw_field(+[](lx::ui::build_context&) { return dm::greeter_field({}, true, 100, 95); }))
        return false;
    const auto* mask = dm::find_field(*view.root_.tree());
    const auto* label =
        mask ? static_cast<const lx::ui::text_block_node*>(mask->child_at(0)) : nullptr;
    if (!label || label->layout().text().size() != 32 * 3)
        return false;
    const auto masked_bounds = view.painted_field_.bounds;
    if (caret_column() < 0 ||
        view.painted_field_.caret_at(
            {caret_column(), masked_bounds.y + masked_bounds.height / 2}) != 95)
        return false;

    // ── Prompt-phase settle: a phase chain repaints once, faded in ──
    const auto lit_in_field = [&] {
        const auto b = view.painted_field_.bounds;
        int lit = 0;
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                lit += (pixels[y * bounds.width + x] & 0x00ff'ffffu) != background_xrgb();
        return lit;
    };
    const auto field_snapshot = [&] {
        const auto b = view.painted_field_.bounds;
        std::vector<std::uint32_t> out;
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                out.push_back(pixels[y * bounds.width + x]);
        return out;
    };
    // The held field is the interactive field at 45 % opacity. On the flat skin —
    // interior pixels the interactive paint leaves exactly at the skin colour, well
    // clear of the rounded corners, border and caret — the dimmed paint must be the
    // exact 45 % blend of that colour over the screen background.
    const auto skin_color = lx::ui::active_theme().color(lx::ui::tok::background);
    const auto skin_pixel =
        (channel(skin_color.r) << 16) | (channel(skin_color.g) << 8) | channel(skin_color.b);
    const auto at = [](std::uint32_t px, int shift) {
        return static_cast<unsigned>((px >> shift) & 0xffu);
    };
    const auto dim_matches = [&](const std::vector<std::uint32_t>& dim,
                                 const std::vector<std::uint32_t>& full) {
        const auto b = view.painted_field_.bounds;
        if (dim.size() != full.size() || b.width <= 24 || b.height <= 24)
            return false;
        const auto bg = background_xrgb();
        int flat = 0;
        for (int y = b.y + 12; y < b.y + b.height - 12; ++y) {
            for (int x = b.x + 12; x < b.x + b.width - 12; ++x) {
                const auto i = static_cast<std::size_t>(y - b.y) * b.width + (x - b.x);
                if ((full[i] & 0x00ff'ffffu) != skin_pixel)
                    continue;
                ++flat;
                for (const int shift : {0, 8, 16}) {
                    const unsigned want =
                        (at(skin_pixel, shift) * 115u + at(bg, shift) * 140u + 127u) / 255u;
                    if (std::abs(static_cast<int>(at(dim[i], shift)) - static_cast<int>(want)) > 2)
                        return false;
                }
            }
        }
        return flat > 50;
    };

    dm::conversation_test::set_phase(view.conversation_, dm::phase::username);
    view.conversation_.clear_input();
    view.conversation_.append("sally");
    view.submitted_ = {};
    view.form_fade_.set(1.f);
    if (!draw_field(&greeter::describe) || lit_in_field() == 0 ||
        dm::find_field(*view.root_.tree()) == nullptr)
        return false;
    const auto interactive_field = field_snapshot();

    // The phase change defers its repaint: nothing moves until the chain settles.
    const auto before_settle = view.frame_revision_;
    dm::conversation_test::set_phase(view.conversation_, dm::phase::secret);
    view.changed();
    if (view.frame_revision_ != before_settle)
        return false;
    lx::runtime::timer_source settle_guard{0, [&] { loop.quit(1); }, false};
    settle_guard.schedule_at(loop.now() + 1'000'000'000);
    loop.add_source(&settle_guard);
    loop.add_source(&view.settle_);
    const int settled = loop.run();
    loop.remove_source(&settle_guard);
    loop.remove_source(&view.settle_);
    if (settled != 1 || view.frame_revision_ == before_settle || !view.form_fade_.running())
        return false;
    // Settled frame at the tween's start: the form body is still invisible.
    if (!draw_field(&greeter::describe) || lit_in_field() != 0)
        return false;
    // Half-way and settled: the body fades in to the same field the username showed.
    dm_test_ui_clock_ns += 10'000'000;
    if (!draw_field(&greeter::describe))
        return false;
    const auto mid_field = field_snapshot();
    dm_test_ui_clock_ns += 200'000'000;
    if (!draw_field(&greeter::describe) || lit_in_field() == 0)
        return false;
    const auto full_field = field_snapshot();
    if (mid_field == full_field)
        return false;
    view.form_fade_.set(1.f);

    // While the check runs, the submitted prompt holds the field open: dimmed, no
    // caret, and visibly different from the interactive field.
    view.submitted_ = {.text = "sally", .mask_chars = 0, .valid = true};
    const auto before_check = view.frame_revision_;
    dm::conversation_test::set_phase(view.conversation_, dm::phase::authenticating);
    view.changed();
    if (view.frame_revision_ != before_check)
        return false;
    settle_guard.schedule_at(loop.now() + 1'000'000'000);
    loop.add_source(&settle_guard);
    loop.add_source(&view.settle_);
    (void)loop.run();
    loop.remove_source(&settle_guard);
    loop.remove_source(&view.settle_);
    dm_test_ui_clock_ns += 400'000'000;
    if (!draw_field(&greeter::describe) || lit_in_field() == 0 || caret_column() >= 0 ||
        dm::find_field(*view.root_.tree()) == nullptr)
        return false;
    if (!dim_matches(field_snapshot(), interactive_field))
        return false;
    // Without a submitted prompt nothing holds the field open.
    view.submitted_.valid = false;
    if (!draw_field(&greeter::describe) || dm::find_field(*view.root_.tree()) != nullptr)
        return false;
    view.form_fade_.set(1.f);

    // A confirmed user session must still launch if the neutral frame never flips.
    dm::conversation_test::set_phase(view.conversation_, dm::phase::started);
    loop.add_source(&view.handoff_timeout_);
    lx::runtime::timer_source guard{0, [&] { loop.quit(1); }, false};
    guard.schedule_at(loop.now() + 1'000'000'000);
    loop.add_source(&guard);
    view.begin_handoff();
    const int status = loop.run();
    loop.remove_source(&guard);
    return status == 0 && view.stopping_ && view.retain_revision_ == 0;
}

// A loop with nothing to do wakes once inside a window: for the guard that ends it. A
// source left ready wakes it on every iteration, as fast as it can turn them over.
constexpr lx::runtime::clock_time k_idle_wakeups = 16;
constexpr lx::runtime::clock_time k_window_ns = 2'000'000'000;

struct loop_activity {
    lx::runtime::clock_time wakeups = 0;
    lx::runtime::clock_time cpu_ns = 0;
};

// Runs the loop for `window_ns` under a guard that ends the run, and reports how often it
// woke and what CPU that cost.
[[nodiscard]] loop_activity run_window(lx::runtime::event_loop& loop,
                                       lx::runtime::clock_time window_ns) {
    lx::runtime::timer_source guard{0, [&] { loop.quit(0); }, false};
    guard.schedule_at(loop.now() + window_ns);
    loop.add_source(&guard);
    const auto before = loop.wakeups();
    timespec started{};
    timespec ended{};
    (void)!::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &started);
    (void)loop.run();
    (void)!::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ended);
    loop.remove_source(&guard);
    const auto ns = [](const timespec& t) {
        return static_cast<lx::runtime::clock_time>(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
    };
    return {static_cast<lx::runtime::clock_time>(loop.wakeups() - before), ns(ended) - ns(started)};
}

// The pause must leave the loop idle: no wakeups beyond the guard, next to no CPU.
[[nodiscard]] bool idles(const loop_activity& activity, lx::runtime::clock_time window_ns) {
    return activity.wakeups < k_idle_wakeups && activity.cpu_ns < window_ns / 10;
}

// A paused greeter must idle — the split-VT session-worker spin (2026-12-28).
//
// When libinput suspends it queues its neutral-state events outside dispatch() and latches
// a wake byte on its own tickle pipe to announce them; only dispatch() drains that byte,
// and a paused greeter does not dispatch. With its input fd left in the loop, the byte kept
// the loop ready forever: the replacement greeter, started as the session's compositor
// exited, spun at ~96 % CPU for hours (353,812 epoll returns in 8 s, every one for that
// fd, one byte latched in the pipe). A stand-in pipe plays the tickle pipe, and the byte is
// latched AFTER the pause, as libinput does it: a fix that only drained before suspending
// does not pass.
bool test_pause_idles() {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::ui::set_active_builtin_theme(lx::ui::appearance::dark);
    lx::runtime::event_loop loop{};
    lx::session::logind_session session{};
    greeter view{loop, session, {}, {}};
    int fds[2];
    if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) < 0)
        return false;
    const lx::unique_fd tickle_read{fds[0]};
    const lx::unique_fd tickle_write{fds[1]};
    const auto latch = [&] { return ::write(tickle_write.get(), "", 1) == 1; };

    // Engaged input, registered the way resume_input() registers it.
    view.input_source_.emplace(tickle_read.get(), [&view] { view.input_ready(); });
    view.watch_input();
    view.engaged_ = true;
    const auto engaged = loop.source_count();

    // The VT goes to the desktop: the real pause path, then libinput's latch.
    view.pause_session();
    if (!latch())
        return false;
    const auto paused = run_window(loop, k_window_ns);
    std::println("paused greeter, {} ms window: {} loop wakeups, {:.1f} ms CPU",
                 k_window_ns / 1'000'000, paused.wakeups,
                 static_cast<double>(paused.cpu_ns) / 1.0e6);
    if (!idles(paused, k_window_ns) || view.engaged_ || loop.source_count() != engaged - 1)
        return false;

    // Back on the foreground VT: resume_input() returns the fd to the loop exactly once,
    // and the next pause takes it out again.
    if (!view.resume_input() || loop.source_count() != engaged)
        return false;
    view.engaged_ = true;
    view.pause_session();
    if (!latch())
        return false;
    constexpr lx::runtime::clock_time k_again_ns = 300'000'000;
    const auto again = run_window(loop, k_again_ns);
    return idles(again, k_again_ns) && !view.engaged_ && loop.source_count() == engaged - 1;
}

// The same pause on the real libinput: 1.33 latches the tickle byte in suspend() itself.
// Nothing is grabbed, written or lit, and no event reaches a sink. Skipped, never failed,
// where no seat input device can be opened (no active seat session, no device grant) or
// where this libinput latches nothing — as bench_ui_composite skips without a render node.
bool test_pause_idles_libinput() {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::ui::set_active_builtin_theme(lx::ui::appearance::dark);
    const lx::input::device_provider provider{
        .open_device =
            [](const char* path, int, void*) {
                const int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
                return fd >= 0 ? fd : -errno;
            },
        .close_device = [](int fd, void*) { ::close(fd); },
    };
    auto opened = lx::input::input_manager::open(provider, "seat0");
    if (!opened) {
        std::println("libinput pause: skipped ({})", opened.get_error().message);
        return true;
    }
    auto input = std::move(*opened);
    (void)input.dispatch(); // the initial device-added batch
    if (input.device_count() == 0) {
        std::println("libinput pause: skipped (no seat input device can be opened)");
        return true;
    }
    lx::runtime::event_loop loop{};
    lx::session::logind_session session{};
    greeter view{loop, session, {}, {}};
    const unsigned devices = input.device_count();
    view.input_ = std::move(input);
    view.input_source_.emplace(view.input_.fd(), [&view] { view.input_ready(); });
    view.watch_input();
    view.engaged_ = true;
    view.pause_session();
    pollfd readable{.fd = view.input_.fd(), .events = POLLIN, .revents = 0};
    if (::poll(&readable, 1, 0) <= 0) {
        std::println("libinput pause: skipped (this libinput latches no wake byte on suspend)");
        return true;
    }
    const auto paused = run_window(loop, k_window_ns);
    std::println("paused greeter on libinput ({} devices closed), {} ms window: {} loop wakeups, "
                 "{:.1f} ms CPU",
                 devices, k_window_ns / 1'000'000, paused.wakeups,
                 static_cast<double>(paused.cpu_ns) / 1.0e6);
    return idles(paused, k_window_ns);
}
#endif

} // namespace

#ifdef LUMEN_DM_TEST_FORM
int main() {
    if (!test_form_pixels())
        return fail(lx::invalid_argument("greeter form pixels are missing"));
    if (!test_pause_idles())
        return fail(lx::invalid_argument("a paused greeter does not idle"));
    if (!test_pause_idles_libinput())
        return fail(lx::invalid_argument("a paused greeter does not idle on libinput"));
    return 0;
}
#else
int main(int argc, char** argv) {
    if (::getuid() == 0 || ::geteuid() == 0 || ::getuid() != ::geteuid())
        return fail(lx::make_error(lx::io_err::permission_denied, "greeter must run unprivileged"));
    const bool split_vt = argc == 3 && std::string_view{argv[2]} == "--split-vt";
    auto command = argc == 2 || split_vt ? dm::session_word(argv[1]) : std::nullopt;
    if (!command || !trusted_session(argv[1]) ||
        (split_vt && std::string_view{argv[1]} != "/usr/bin/lumen-session"))
        return fail(lx::invalid_argument("expected an installed lumen-session path [--split-vt]"));
    // Do not change inherited rlimits: the target session is a separate greetd child.
    // Make this process non-dumpable before any credentials can enter it.
    if (::prctl(PR_SET_DUMPABLE, 0L, 0L, 0L, 0L) < 0)
        return fail(
            lx::make_error(lx::io_err::permission_denied, "cannot disable greeter core dumps"));
    const char* socket = ::getenv("GREETD_SOCK");
    if (!socket || socket[0] != '/')
        return fail(lx::invalid_argument("expected an absolute GREETD_SOCK path"));

    // Finish resource teardown on service stop, including when stopped during startup.
    sigset_t signals{};
    ::sigemptyset(&signals);
    ::sigaddset(&signals, SIGTERM);
    ::sigaddset(&signals, SIGINT);
    if (::sigprocmask(SIG_BLOCK, &signals, nullptr) < 0)
        return fail(lx::make_error(lx::error_domain::io, 0, "cannot block greeter stop signals"));
    const lx::unique_fd signal_fd{::signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC)};
    if (signal_fd.get() < 0)
        return fail(lx::make_error(lx::error_domain::io, 0, "cannot create greeter signal fd"));

    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::ui::set_active_builtin_theme(lx::ui::appearance::dark);
    lx::runtime::event_loop loop{};
    auto session = lx::session::logind_session::open_greeter();
    if (!session)
        return fail(session.get_error());
    greeter view{loop, *session, socket, std::move(*command), split_vt};
    lx::runtime::fd_source stop{signal_fd.get(), [&] {
                                    signalfd_siginfo signal{};
                                    if (::read(signal_fd.get(), &signal, sizeof(signal)) ==
                                        static_cast<ssize_t>(sizeof(signal)))
                                        view.stop();
                                }};
    loop.add_source(&stop);
    const auto result = view.open();
    const int status = result ? loop.run() : fail(result.get_error());
    loop.remove_source(&stop);
    return status;
}
#endif
