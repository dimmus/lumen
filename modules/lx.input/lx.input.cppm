module;

#ifdef LUMEN_HAS_INPUT
#include <errno.h>
#include <fcntl.h>
#include <libinput.h>
#include <libudev.h>
#include <linux/input-event-codes.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

import lx.foundation;
import lx.runtime;

export module lx.input;

import std;

export import :keymap;
export import :device_config;

export namespace lx::input {

enum class button { left, middle, right, side, extra, unknown };
enum class axis { horizontal_scroll, vertical_scroll };

/// Where a scroll came from. Clients treat these differently — a wheel click is a discrete
/// notch, a touchpad is continuous and kinetic — and `wl_pointer.axis_source` exists to
/// tell them apart.
enum class axis_source { wheel, finger, continuous, wheel_tilt, unknown };

struct pointer_motion_event {
    /// Relative movement, already accelerated by libinput.
    double dx = 0.0;
    double dy = 0.0;
    /// The same movement without pointer acceleration, in the device's units normalised to
    /// 1000 dpi (libinput's `get_dx_unaccelerated`): what relative-pointer-unstable-v1 hands
    /// games and VM viewers alongside the accelerated delta.
    double dx_unaccel = 0.0;
    double dy_unaccel = 0.0;
    /// Pointer position. After relative motion it is the seat position in output
    /// coordinates; for an `absolute` device it is normalised to [0, 1] of the device's
    /// box, and the compositor — which alone knows the output layout — scales it.
    double x = 0.0;
    double y = 0.0;
    bool absolute = false;
    /// An `absolute` device's previous position (normalised like `x`, `y`) when
    /// `has_prev`: the compositor scales the difference into a relative delta (sway does the
    /// same), because a tablet or a VM console mouse reports no motion of its own — and a
    /// locked pointer must still yield one.
    double prev_x = 0.0;
    double prev_y = 0.0;
    bool has_prev = false;
    unsigned time_ms = 0;
    /// libinput's microsecond timestamp (CLOCK_MONOTONIC). `time_ms` is what the wire
    /// carries; this is what latency is measured against.
    unsigned long long time_us = 0;
};

/// A touchpad gesture (libinput's swipe, pinch and hold), for pointer-gestures-unstable-v1.
/// One struct for the three kinds and their phases: begin carries the finger count, update
/// the deltas (and for a pinch the scale since begin and the rotation since the last
/// update, in degrees clockwise), end whether it was cancelled.
struct gesture_event {
    enum class kind : unsigned char { swipe, pinch, hold } type = kind::swipe;
    enum class phase : unsigned char { begin, update, end } stage = phase::begin;
    unsigned fingers = 0;
    double dx = 0.0;
    double dy = 0.0;
    double dx_unaccel = 0.0;
    double dy_unaccel = 0.0;
    double scale = 1.0;
    double rotation = 0.0;
    bool cancelled = false;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
};

struct pointer_button_event {
    button which = button::unknown;
    unsigned evdev_code = 0;
    bool pressed = false;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
    /// A release libinput made because the device is going away (revoked at a VT switch,
    /// unplugged, the seat suspended) — not the user letting go.
    bool device_removed = false;
};

struct pointer_axis_event {
    double horizontal = 0.0;
    double vertical = 0.0;
    /// Wheel clicks, in units of one notch. Zero for continuous sources.
    double horizontal_discrete = 0.0;
    double vertical_discrete = 0.0;
    axis_source source = axis_source::unknown;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
    /// The device's configured scroll multiplier (`pointer_config::scroll_factor`), applied
    /// by the compositor to the values it sends.
    double scroll_factor = 1.0;
};

struct key_event {
    unsigned evdev_keycode = 0;
    bool pressed = false;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
    /// As `pointer_button_event::device_removed`.
    bool device_removed = false;
};

struct touch_event {
    int slot = 0;
    double x = 0.0;
    double y = 0.0;
    enum class phase { down, motion, up, cancel } kind = phase::down;
    unsigned time_ms = 0;
};

/// libinput's high-level tool type (`libinput_tablet_tool_type`, in its order). A
/// drawing tablet's pen and eraser are different tools with different behaviour; a
/// mouse or lens-cursor tool is driven relative, not absolute.
enum class tablet_tool_type : unsigned char {
    pen,
    eraser,
    brush,
    pencil,
    airbrush,
    mouse,
    lens,
    totem,
    unknown
};

[[nodiscard]] constexpr const char* tablet_tool_type_name(tablet_tool_type t) {
    switch (t) {
    case tablet_tool_type::pen:
        return "pen";
    case tablet_tool_type::eraser:
        return "eraser";
    case tablet_tool_type::brush:
        return "brush";
    case tablet_tool_type::pencil:
        return "pencil";
    case tablet_tool_type::airbrush:
        return "airbrush";
    case tablet_tool_type::mouse:
        return "mouse";
    case tablet_tool_type::lens:
        return "lens";
    case tablet_tool_type::totem:
        return "totem";
    case tablet_tool_type::unknown:
        break;
    }
    return "unknown";
}

/// The identity of a tablet tool, constant across events: libinput tracks tools across
/// proximity sequences, keyed by hardware serial when the hardware provides one.
struct tablet_tool_identity {
    /// Hardware serial (`libinput_tablet_tool_get_serial`). 0 when `is_unique` is false —
    /// then libinput creates one tool per type per tablet and no serial exists.
    unsigned long long serial = 0;
    /// The hardware tool id (`libinput_tablet_tool_get_tool_id`): what distinguishes a
    /// grip pen from an airbrush shipped with the same tablet.
    unsigned tool_id = 0;
    tablet_tool_type type = tablet_tool_type::unknown;
    bool is_unique = false;
    /// The axes this tool can report (`libinput_tablet_tool_has_*`). A tool only ever
    /// carries what it has; `tablet_tool_event` marks what each event actually changed.
    bool has_pressure = false;
    bool has_distance = false;
    bool has_tilt = false;
    bool has_rotation = false;
    bool has_slider = false;
    bool has_wheel = false;
    bool has_size = false;
};

/// A tablet tool event (axis, tip, proximity, button). One struct for the four kinds,
/// like `gesture_event` is one for three: every event carries the tool's identity and
/// the full axis state, and the `*_changed` flags say what this event is about — the
/// same shape as libinput's own report.
struct tablet_tool_event {
    enum class kind : unsigned char { axis, proximity, tip, button } type = kind::axis;
    tablet_tool_identity tool{};
    enum class proximity_state : unsigned char { out, in } proximity = proximity_state::out;
    enum class tip_state : unsigned char { up, down } tip = tip_state::up;
    /// Position on the tablet, normalised to [0, 1] of its box — the compositor scales
    /// into output space, as for an absolute pointer.
    double x = 0.0;
    double y = 0.0;
    bool x_changed = false;
    bool y_changed = false;
    /// Relative motion, for the mouse and lens-cursor tools libinput drives relative.
    double dx = 0.0;
    double dy = 0.0;
    /// Axis values (meaningful only where the identity has the capability) and what this
    /// event changed. Pressure normalised [0, 1]; distance [0, 1]; tilt in degrees from
    /// vertical, [-90, 90]; rotation degrees clockwise around the tool's own axis;
    /// slider [-1, 1]; `wheel` the tablet-mouse wheel delta and `wheel_discrete` in
    /// clicks of one notch; size in millimetres.
    double pressure = 0.0;
    double distance = 0.0;
    double tilt_x = 0.0;
    double tilt_y = 0.0;
    double rotation = 0.0;
    double slider = 0.0;
    double wheel = 0.0;
    double wheel_discrete = 0.0;
    double size_major = 0.0;
    double size_minor = 0.0;
    bool pressure_changed = false;
    bool distance_changed = false;
    bool tilt_x_changed = false;
    bool tilt_y_changed = false;
    bool rotation_changed = false;
    bool slider_changed = false;
    bool wheel_changed = false;
    bool size_changed = false;
    unsigned evdev_code = 0;
    bool pressed = false;
    /// A tip-up or button-release libinput made because the device is going away (a
    /// revoked fd at a VT switch, an unplug, the seat suspended) — not the user lifting
    /// the tool. As `pointer_button_event::device_removed`.
    bool device_removed = false;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
};

/// Where a pad ring/strip interaction came from. A finger source carries a terminating
/// position of -1 when lifted (the trigger for kinetic scrolling); a control without
/// positional tracking reports `unknown`.
enum class pad_axis_source : unsigned char { unknown, finger };

/// A tablet pad event (button, key, ring, strip, dial). One struct for the five kinds;
/// fields outside the event's kind stay zero. `number` is the 0-based control index —
/// the evdev key code for a `key` event. A ring position is degrees clockwise (-1 when
/// the finger was lifted), a strip position normalised [0, 1] (-1 likewise), a dial
/// delta v120-normalised (one notch = 120, as scroll's v120). Pads have no mode-group
/// state for keys and (libinput documents only button/ring/strip as grouped) none for
/// dials, so `group`/`mode` are meaningful on the other three kinds only.
struct tablet_pad_event {
    enum class kind : unsigned char { button, key, ring, strip, dial } type = kind::button;
    unsigned number = 0;
    bool pressed = false;
    double position = 0.0;
    double dial_delta = 0.0;
    pad_axis_source source = pad_axis_source::unknown;
    /// The mode group the control belongs to and the group's active mode at this event —
    /// how a mode switch is observed: a toggle button's press arrives with the new mode,
    /// and the consumer compares against the mode it saw last.
    unsigned group = 0;
    unsigned mode = 0;
    /// A button-release libinput made because the device is going away. As
    /// `pointer_button_event::device_removed`.
    bool device_removed = false;
    unsigned time_ms = 0;
    unsigned long long time_us = 0;
};

/// One mode group of a tablet pad: which controls belong together and how many modes
/// the group serves. A pad without mode switching has one group, one mode, and every
/// control as a member.
struct tablet_pad_group {
    unsigned mode_count = 1;
    unsigned mode = 0;
    static constexpr unsigned k_max_buttons = 32;
    static constexpr unsigned k_max_axes = 4;
    /// The controls in this group (indices into the pad's buttons, rings, strips) and
    /// which of its buttons switch the mode. Dropped beyond capacity.
    std::inplace_vector<unsigned, k_max_buttons> buttons{};
    std::inplace_vector<unsigned, k_max_axes> rings{};
    std::inplace_vector<unsigned, k_max_axes> strips{};
    std::inplace_vector<unsigned, k_max_buttons> toggles{};
};

/// A tablet device's description, delivered once when the device appears (a drawing
/// tablet, its pad, or a device that is both). The strings point into libinput's device
/// and the handler's stack — valid for the duration of the callback; copy anything
/// kept longer, exactly like `event_sink::device_added`'s name.
struct tablet_device_info {
    /// libinput's device name, as `event_sink::device_added` reports it.
    const char* name = nullptr;
    /// USB vendor/product (`libinput_device_get_id_vendor` / `get_id_product`).
    unsigned vid = 0;
    unsigned pid = 0;
    /// The evdev node the kernel opened for the device, and the device's sysfs path.
    const char* devnode = nullptr;
    const char* syspath = nullptr;
    bool tool = false; ///< LIBINPUT_DEVICE_CAP_TABLET_TOOL
    bool pad = false;  ///< LIBINPUT_DEVICE_CAP_TABLET_PAD
    /// Pad topology: control counts, then the mode groups with their modes and members.
    unsigned buttons = 0;
    unsigned rings = 0;
    unsigned strips = 0;
    unsigned dials = 0;
    static constexpr unsigned k_max_groups = 4;
    std::inplace_vector<tablet_pad_group, k_max_groups> groups{};
};

/// Where translated events go. Plain function pointers with a context, not `runtime::task`:
/// these fire synchronously inside `dispatch()` rather than being queued, and the seat must
/// not allocate on the input path.
struct event_sink {
    void (*pointer_motion)(const pointer_motion_event&, void*) = nullptr;
    void (*pointer_button)(const pointer_button_event&, void*) = nullptr;
    void (*pointer_axis)(const pointer_axis_event&, void*) = nullptr;
    void (*key)(const key_event&, void*) = nullptr;
    /// Fired only when the state actually changed — clients redraw on modifier events, so
    /// sending one per keystroke is wasteful and visible.
    void (*modifiers)(const modifier_state&, void*) = nullptr;
    void (*touch)(const touch_event&, void*) = nullptr;
    /// Touchpad gestures (every phase of every kind).
    void (*gesture)(const gesture_event&, void*) = nullptr;
    /// Tablet tools: axis, tip, proximity and button, every phase of every kind. The
    /// tool's identity rides in each event, so a proximity-in needs no separate lookup.
    void (*tablet_tool)(const tablet_tool_event&, void*) = nullptr;
    /// Tablet pads: button, key, ring, strip and dial.
    void (*tablet_pad)(const tablet_pad_event&, void*) = nullptr;
    /// A device appeared, with its libinput name and what it can do. Reported because
    /// "nothing happens when I type" is usually a keyboard that was never opened, and a
    /// device count alone cannot tell you that.
    /// `gesture`: a touchpad whose swipes, pinches and holds libinput reports.
    void (*device_added)(const char* name, bool keyboard, bool pointer, bool touch, bool gesture,
                         void*) = nullptr;
    /// A tablet device appeared — a drawing tablet, its pad, or a device that is both —
    /// with its descriptor (`tablet_device_info`). A capability list cannot describe a
    /// pad: the mode groups and their members are what the pad's buttons mean.
    void (*tablet_added)(const tablet_device_info&, void*) = nullptr;
    void* user = nullptr;
};

/// Opens and closes device nodes on libinput's behalf.
///
/// A compositor does not have permission to open `/dev/input/*` directly; logind does it
/// and passes back a file descriptor. This indirection is how that gets plugged in without
/// `lx.input` depending on `lx.session` — and it is also what makes the seat testable, by
/// substituting a provider that opens fixtures.
struct device_provider {
    int (*open_device)(const char* path, int flags, void* user) = nullptr;
    void (*close_device)(int fd, void* user) = nullptr;
    void* user = nullptr;
};

/// Keyboard focus and the seat's serial counter.
///
/// Serials are not decoration. A client validates the serial on a popup grab, a drag start
/// and an activation request, and reusing or inventing one is how grabs get rejected or,
/// worse, accepted when they should not be.
class seat {
public:
    [[nodiscard]] lx::seat_id id() const { return id_; }

    [[nodiscard]] unsigned next_serial() { return ++serial_; }
    [[nodiscard]] unsigned last_serial() const { return serial_; }

    void set_keyboard_focus(lx::surface_id surface) { keyboard_focus_ = surface; }
    [[nodiscard]] lx::surface_id keyboard_focus() const { return keyboard_focus_; }

    void set_pointer_focus(lx::surface_id surface) { pointer_focus_ = surface; }
    [[nodiscard]] lx::surface_id pointer_focus() const { return pointer_focus_; }

    void set_pointer_position(double x, double y) {
        pointer_x_ = x;
        pointer_y_ = y;
    }
    [[nodiscard]] double pointer_x() const { return pointer_x_; }
    [[nodiscard]] double pointer_y() const { return pointer_y_; }

    /// Clamps the pointer into a region, which is what keeps it on screen.
    void constrain_pointer(lx::rect2i region) {
        if (region.width <= 0 || region.height <= 0)
            return;
        const double max_x = region.x + region.width - 1;
        const double max_y = region.y + region.height - 1;
        if (pointer_x_ < region.x) pointer_x_ = region.x;
        if (pointer_y_ < region.y) pointer_y_ = region.y;
        if (pointer_x_ > max_x) pointer_x_ = max_x;
        if (pointer_y_ > max_y) pointer_y_ = max_y;
    }

    [[nodiscard]] keyboard_keymap& keymap() { return keymap_; }
    [[nodiscard]] const keyboard_keymap& keymap() const { return keymap_; }

    /// Keys currently held, so a focus change can tell the newly focused surface what is
    /// already down — `wl_keyboard.enter` carries that array, and getting it wrong leaves
    /// clients with stuck modifiers.
    [[nodiscard]] const unsigned* pressed_keys() const { return pressed_.data(); }
    [[nodiscard]] unsigned pressed_count() const { return static_cast<unsigned>(pressed_.size()); }
    void note_key(unsigned evdev_keycode, bool pressed);
    /// No key is held any more (a session pause released them all).
    void clear_pressed() { pressed_.clear(); }

private:
    static constexpr unsigned k_max_pressed = 32;

    lx::seat_id id_{1};
    unsigned serial_ = 0;
    lx::surface_id keyboard_focus_{};
    lx::surface_id pointer_focus_{};
    double pointer_x_ = 0.0;
    double pointer_y_ = 0.0;
    keyboard_keymap keymap_{};
    std::inplace_vector<unsigned, k_max_pressed> pressed_;
};

/// libinput context bound to a udev seat.
class input_manager {
public:
    input_manager() = default;
    ~input_manager();

    input_manager(const input_manager&) = delete;
    input_manager& operator=(const input_manager&) = delete;
    input_manager(input_manager&& other) noexcept;
    input_manager& operator=(input_manager&& other) noexcept;

    /// `seat_name` is a udev seat, almost always "seat0". The provider supplies device fds.
    /// `keymap` is the layout the seat's keymap is compiled with (empty: the system default);
    /// `num_lock` starts the session with Num Lock on. `compiled`, when valid, is that
    /// keymap compiled already (moved in; not compiled twice).
    [[nodiscard]] static lx::result<input_manager> open(device_provider provider,
                                                        const char* seat_name = "seat0",
                                                        keymap_config keymap = {},
                                                        bool num_lock = false,
                                                        keyboard_keymap* compiled = nullptr);

    /// The configuration a pointer device should have: fills `out` for the device named
    /// `name` of class `kind` and returns true; false leaves the device as libinput set it.
    /// Called for every pointer device as it appears, and for all of them by
    /// `reapply_device_config` (a configuration reload). UI affinity, like `dispatch`.
    using device_config_fn = bool (*)(void* user, const char* name, device_class kind,
                                      pointer_config& out);
    /// After applying (or finding a setting unsupported): one line's worth for the log.
    using device_report_fn = void (*)(void* user, const char* name, device_class kind,
                                      const apply_report& report);
    void set_device_config(device_config_fn fn, device_report_fn report, void* user) {
        device_config_ = fn;
        device_report_ = report;
        device_config_user_ = user;
    }
    /// Applies the configuration to every device present again.
    void reapply_device_config();
    /// The keyboards' LEDs follow the keymap's state (Caps Lock, Num Lock): after a
    /// modifier change or a new keymap. Only when the lit set changed.
    void update_leds();
    /// libinput's device configuration calls (what `apply_pointer_config` is given).
    [[nodiscard]] static const device_ops& libinput_ops();

    /// Poll this in the event loop; readable means events are waiting.
    [[nodiscard]] int fd() const;

    void set_sink(event_sink sink) { sink_ = sink; }
    [[nodiscard]] seat& default_seat() { return seat_; }

    /// Drains libinput, updates keyboard state, and calls the sink. Returns how many events
    /// were translated.
    unsigned dispatch();

    /// Devices currently attached. Zero is legitimate — a machine can boot with none.
    [[nodiscard]] unsigned device_count() const { return device_count_; }
    /// Calls `fn(name, kind, keyboard)` for every device present (libinput's names, the
    /// class sections' kinds). UI affinity, while the devices are open.
    using device_visit = void (*)(void* user, const char* name, device_class kind,
                                  bool keyboard);
    unsigned enumerate_devices(device_visit fn, void* user) const {
        if (!fn)
            return static_cast<unsigned>(devices_.size());
        for (const device_entry& e : devices_)
            fn(user, libinput_device_get_name(static_cast<libinput_device*>(e.device)), e.kind,
               e.keyboard);
        return static_cast<unsigned>(devices_.size());
    }


    /// Suspend and resume for VT switching: on switch away the fds must be released or the
    /// next session cannot claim them. `suspend` closes every device (each close goes back
    /// through the provider) and drains the queue at once: libinput emits a release for
    /// every key and button still down, and those must reach the sink now, through the
    /// normal path, so clients end with balanced state (Clutter drains the same way).
    /// `resume` re-enumerates the seat and reopens every device through the provider.
    void suspend();
    [[nodiscard]] lx::result<void> resume();
    [[nodiscard]] bool suspended() const { return suspended_; }

private:
    void destroy();
    void handle_event(void* libinput_event);
    /// Hands every queued event to `handle_event`, a fixed-size batch at a time. A device
    /// going away (a revoked fd, an unplug, `suspend`) has libinput release its held keys
    /// and buttons before DEVICE_REMOVED, in the same batch: those releases are marked
    /// `device_removed`, so a Super tap or a drop is not read into them.
    unsigned drain();

    void* udev_ = nullptr;
    void* libinput_ = nullptr;
    event_sink sink_{};
    seat seat_{};
    /// Heap-allocated because libinput stores this pointer for the life of the context and
    /// calls back through it — including from `libinput_unref`, to close the devices it
    /// still holds. A by-value member would move with the manager and leave libinput
    /// pointing at a destroyed object; the crash then lands at teardown, far from the move
    /// that caused it, and only when devices actually opened.
    std::unique_ptr<device_provider> provider_{};
    unsigned device_count_ = 0;
    /// The devices present (a reference held on each), their class and scroll multiplier.
    struct device_entry {
        void* device = nullptr; // libinput_device*
        device_class kind = device_class::other;
        bool keyboard = false;
        double scroll_factor = 1.0;
    };
    unsigned leds_ = ~0u;
    static constexpr unsigned k_max_devices = 32;
    std::inplace_vector<device_entry, k_max_devices> devices_{};
    device_config_fn device_config_ = nullptr;
    device_report_fn device_report_ = nullptr;
    void* device_config_user_ = nullptr;
    void configure_device(device_entry& e);
    void release_devices();
    bool suspended_ = false;
    /// The event being handled comes from a device that is going away (see `dispatch`).
    bool removing_ = false;
    /// The last position of each absolute pointer device (`pointer_motion_event::prev_x`),
    /// fixed storage: a seat has one or two such devices; beyond the table a device simply
    /// reports no previous position.
    struct absolute_track {
        void* device = nullptr;
        double x = 0.0;
        double y = 0.0;
    };
    static constexpr unsigned k_absolute_tracks = 8;
    absolute_track absolute_[k_absolute_tracks]{};
    /// A tablet device's tracked state: which of its tools are in proximity and how many
    /// pad buttons are down, cleared when the device goes away — a re-added tablet must
    /// not come back mid-drawing (see `absolute_`'s reset on removal). The counters have
    /// no reader yet: they are reserved until the compositor's cancel-drawing task lands
    /// and consumes them. The descriptor itself is not stored: it is delivered to the
    /// sink once, from libinput's own device, and the consumer copies what it keeps.
    struct tablet_entry {
        void* device = nullptr; // libinput_device*
        unsigned in_proximity = 0;
        unsigned pressed_buttons = 0;
    };
    static constexpr unsigned k_max_tablets = 8;
    std::inplace_vector<tablet_entry, k_max_tablets> tablets_{};
};

} // namespace lx::input

module :private;

void lx::input::seat::note_key(unsigned evdev_keycode, bool pressed) {
    for (unsigned& key : pressed_) {
        if (key != evdev_keycode)
            continue;
        if (!pressed) {
            key = pressed_.back();
            pressed_.pop_back();
        }
        return; // already recorded, or just removed
    }
    if (pressed)
        pressed_.try_push_back(evdev_keycode); // dropped when full
}

#ifdef LUMEN_HAS_INPUT

namespace {

/// udev tagged `path` an accelerometer (ID_INPUT_ACCELEROMETER, 60-input-id.rules).
[[nodiscard]] bool lx_is_accelerometer(const char* path) {
    struct stat st{};
    if (!path || ::stat(path, &st) != 0 || !S_ISCHR(st.st_mode))
        return false;
    udev* u = udev_new();
    if (!u)
        return false;
    bool accelerometer = false;
    if (udev_device* d = udev_device_new_from_devnum(u, 'c', st.st_rdev)) {
        const char* v = udev_device_get_property_value(d, "ID_INPUT_ACCELEROMETER");
        accelerometer = v && v[0] == '1';
        udev_device_unref(d);
    }
    udev_unref(u);
    return accelerometer;
}

int lx_open_restricted(const char* path, int flags, void* user) {
    // libinput opens every evdev node of the seat and only then drops an accelerometer
    // ("device is an accelerometer, ignoring"): it never drives one. Opening one can be
    // slow in the kernel — HP's lis3lv02d DriveGuard sensor took 7.8 s, nearly all of a
    // notebook's start-up, and a VT switch back or a resume reopens it — so it is refused
    // before it is opened, as a node that went away. The seat ends up with the same devices.
    if (lx_is_accelerometer(path))
        return -ENODEV;
    auto* provider = static_cast<lx::input::device_provider*>(user);
    if (provider && provider->open_device)
        return provider->open_device(path, flags, provider->user);
    // No provider: direct open. Works when the process already has the privilege — running
    // as root, or a member of the input group — and fails cleanly when it does not.
    const int fd = ::open(path, flags | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}

void lx_close_restricted(int fd, void* user) {
    auto* provider = static_cast<lx::input::device_provider*>(user);
    if (provider && provider->close_device) {
        provider->close_device(fd, provider->user);
        return;
    }
    ::close(fd);
}

const libinput_interface k_interface = {
    .open_restricted = lx_open_restricted,
    .close_restricted = lx_close_restricted,
};

[[nodiscard]] lx::input::button to_button(unsigned code) {
    switch (code) {
    case BTN_LEFT: return lx::input::button::left;
    case BTN_MIDDLE: return lx::input::button::middle;
    case BTN_RIGHT: return lx::input::button::right;
    case BTN_SIDE: return lx::input::button::side;
    case BTN_EXTRA: return lx::input::button::extra;
    default: return lx::input::button::unknown;
    }
}

/// The tool's identity from libinput's cached handle — plain field reads, safe for the
/// handler's scope (the handle from `libinput_event_tablet_tool_get_tool` transfers no
/// reference, and nothing is kept beyond the event).
void fill_tool_identity(lx::input::tablet_tool_identity& out, libinput_tablet_tool* tool) {
    out.serial = libinput_tablet_tool_get_serial(tool);
    out.tool_id = libinput_tablet_tool_get_tool_id(tool);
    out.is_unique = libinput_tablet_tool_is_unique(tool) != 0;
    // libinput numbers pen..totem 1..8; anything a newer header maps to lands as unknown.
    const unsigned v = static_cast<unsigned>(libinput_tablet_tool_get_type(tool));
    out.type = v >= 1 && v <= 8 ? static_cast<lx::input::tablet_tool_type>(v - 1)
                                : lx::input::tablet_tool_type::unknown;
    out.has_pressure = libinput_tablet_tool_has_pressure(tool) != 0;
    out.has_distance = libinput_tablet_tool_has_distance(tool) != 0;
    out.has_tilt = libinput_tablet_tool_has_tilt(tool) != 0;
    out.has_rotation = libinput_tablet_tool_has_rotation(tool) != 0;
    out.has_slider = libinput_tablet_tool_has_slider(tool) != 0;
    out.has_wheel = libinput_tablet_tool_has_wheel(tool) != 0;
    out.has_size = libinput_tablet_tool_has_size(tool) != 0;
}

/// The mode group a pad button, ring or strip belongs to, with its active mode. Pad
/// keys and dials have no group per libinput's contract — the caller only routes
/// button, ring and strip events here.
void fill_pad_group(lx::input::tablet_pad_event& out, libinput_event_tablet_pad* p) {
    if (libinput_tablet_pad_mode_group* g = libinput_event_tablet_pad_get_mode_group(p)) {
        out.group = libinput_tablet_pad_mode_group_get_index(g);
        out.mode = libinput_tablet_pad_mode_group_get_mode(g);
    }
}

} // namespace

#endif // LUMEN_HAS_INPUT

lx::input::input_manager::~input_manager() { destroy(); }

void lx::input::input_manager::release_devices() {
#ifdef LUMEN_HAS_INPUT
    for (const device_entry& e : devices_)
        libinput_device_unref(static_cast<libinput_device*>(e.device));
#endif
    devices_.clear();
}

void lx::input::input_manager::destroy() {
    release_devices();
#ifdef LUMEN_HAS_INPUT
    // Order matters: unref closes every device libinput still holds, and each close goes
    // back through the provider. Releasing the provider first would free it out from under
    // those callbacks.
    if (libinput_)
        libinput_unref(static_cast<struct libinput*>(libinput_));
    if (udev_)
        udev_unref(static_cast<struct udev*>(udev_));
#endif
    libinput_ = nullptr;
    udev_ = nullptr;
    provider_.reset();
    device_count_ = 0;
}

lx::input::input_manager::input_manager(input_manager&& other) noexcept
    : udev_{other.udev_},
      libinput_{other.libinput_},
      sink_{other.sink_},
      seat_{std::move(other.seat_)},
      provider_{std::move(other.provider_)},
      device_count_{other.device_count_},
      devices_{other.devices_},
      device_config_{other.device_config_},
      device_report_{other.device_report_},
      device_config_user_{other.device_config_user_},
      suspended_{other.suspended_},
      tablets_{other.tablets_} {
    other.udev_ = nullptr;
    other.libinput_ = nullptr;
    other.device_count_ = 0;
    other.devices_.clear();
    other.tablets_.clear();
}

lx::input::input_manager& lx::input::input_manager::operator=(input_manager&& other) noexcept {
    if (this == &other)
        return *this;
    destroy();
    udev_ = other.udev_;
    libinput_ = other.libinput_;
    sink_ = other.sink_;
    // The seat carries the compiled keymap. Leaving it behind silently drops xkb
    // translation — keys keep arriving, with no keysym and no modifiers.
    seat_ = std::move(other.seat_);
    provider_ = std::move(other.provider_);
    device_count_ = other.device_count_;
    devices_ = other.devices_;
    device_config_ = other.device_config_;
    device_report_ = other.device_report_;
    device_config_user_ = other.device_config_user_;
    suspended_ = other.suspended_;
    tablets_ = other.tablets_;
    other.udev_ = nullptr;
    other.libinput_ = nullptr;
    other.device_count_ = 0;
    other.devices_.clear();
    other.tablets_.clear();
    return *this;
}

lx::result<lx::input::input_manager> lx::input::input_manager::open(device_provider provider,
                                                                    const char* seat_name,
                                                                    keymap_config keymap,
                                                                    bool num_lock,
                                                                    keyboard_keymap* compiled) {
#ifdef LUMEN_HAS_INPUT
    input_manager mgr;
    mgr.provider_ = std::make_unique<device_provider>(provider);

    auto* udev = udev_new();
    if (!udev)
        return lx::make_error(lx::error_domain::io, 0, "udev_new failed");
    mgr.udev_ = udev;

    // The provider is handed to libinput as user data and must outlive the context, at a
    // fixed address: libinput calls back through it from `libinput_unref` as well as at
    // open time. The manager owns the allocation, so moves carry the pointer rather than
    // relocating the object.
    auto* li = libinput_udev_create_context(&k_interface, mgr.provider_.get(), udev);
    if (!li) {
        return lx::make_error(lx::error_domain::io, 0, "libinput_udev_create_context failed");
    }
    mgr.libinput_ = li;

    if (libinput_udev_assign_seat(li, seat_name ? seat_name : "seat0") != 0) {
        return lx::make_error(lx::error_domain::io, 0,
                              "libinput_udev_assign_seat failed — no permission for the seat");
    }

    // Compile a keymap up front. Without one, keys arrive as codes with no meaning and
    // clients get no keymap at all.
    if (compiled && compiled->valid()) {
        mgr.seat_.keymap() = std::move(*compiled);
    } else if (auto built = mgr.seat_.keymap().compile(keymap); !built) {
        // A configured layout that does not compile must not leave the seat without a
        // keymap: the system default instead (the caller reports the configuration error).
        if (!keymap.layout && !keymap.variant && !keymap.options && !keymap.model && !keymap.rules)
            return built.get_error();
        if (auto fallback = mgr.seat_.keymap().compile(); !fallback)
            return fallback.get_error();
    }
    if (num_lock)
        (void)mgr.seat_.keymap().set_num_lock(true);

    return mgr;
#else
    (void)provider;
    (void)seat_name;
    (void)keymap;
    (void)num_lock;
    (void)compiled;
    return lx::not_implemented("lx::input::input_manager::open");
#endif
}

int lx::input::input_manager::fd() const {
#ifdef LUMEN_HAS_INPUT
    if (!libinput_)
        return -1;
    return libinput_get_fd(static_cast<struct libinput*>(libinput_));
#else
    return -1;
#endif
}

void lx::input::input_manager::suspend() {
#ifdef LUMEN_HAS_INPUT
    if (libinput_ && !suspended_) {
        auto* li = static_cast<struct libinput*>(libinput_);
        libinput_suspend(li);
        suspended_ = true;
        // The neutral-state events libinput_suspend queued: key and button releases, touch
        // cancels, then DEVICE_REMOVED for each device.
        (void)drain();
    }
#endif
}

lx::result<void> lx::input::input_manager::resume() {
#ifdef LUMEN_HAS_INPUT
    if (!libinput_ || !suspended_)
        return {};
    if (libinput_resume(static_cast<struct libinput*>(libinput_)) != 0)
        return lx::make_error(lx::error_domain::io, 0, "libinput_resume failed");
    suspended_ = false;
    return {};
#else
    return lx::not_implemented("lx::input::input_manager::resume");
#endif
}

#ifdef LUMEN_HAS_INPUT

void lx::input::input_manager::handle_event(void* raw) {
    auto* ev = static_cast<libinput_event*>(raw);
    const auto type = libinput_event_get_type(ev);

    switch (type) {
    case LIBINPUT_EVENT_DEVICE_ADDED: {
        ++device_count_;
        auto* added = libinput_event_get_device(ev);
        // The LEDs follow the xkb state, not whatever the text console (or another session)
        // left on the keyboard.
        if (libinput_device_has_capability(added, LIBINPUT_DEVICE_CAP_KEYBOARD))
            libinput_device_led_update(added,
                                       static_cast<libinput_led>(seat_.keymap().led_mask()));
        const bool pointer = libinput_device_has_capability(added, LIBINPUT_DEVICE_CAP_POINTER);
        const bool keys = libinput_device_has_capability(added, LIBINPUT_DEVICE_CAP_KEYBOARD);
        const bool tool_cap =
            libinput_device_has_capability(added, LIBINPUT_DEVICE_CAP_TABLET_TOOL);
        const bool pad_cap = libinput_device_has_capability(added, LIBINPUT_DEVICE_CAP_TABLET_PAD);
        if ((pointer || keys || tool_cap || pad_cap) && devices_.size() < k_max_devices) {
            device_entry e{};
            e.device = libinput_device_ref(added);
            e.keyboard = keys;
            if (!pointer) {
                e.kind = device_class::other;
            } else if (libinput_device_config_tap_get_finger_count(added) > 0) {
                e.kind = device_class::touchpad;
            } else {
                e.kind = device_class::mouse;
                if (udev_device* ud = libinput_device_get_udev_device(added)) {
                    const char* stick = udev_device_get_property_value(ud, "ID_INPUT_POINTINGSTICK");
                    if (stick && std::strcmp(stick, "1") == 0)
                        e.kind = device_class::trackpoint;
                    udev_device_unref(ud);
                }
            }
            devices_.push_back(e);
            configure_device(devices_.back());
        }
        // A tablet device (a drawing tablet, its pad, or both in one) is described once,
        // from libinput's own device: identity, paths and the pad's mode groups. The
        // strings point into libinput or these stack buffers — the sink copies anything
        // it keeps. The entry in `tablets_` only tracks the neutral state a removal
        // must clear.
        if (tool_cap || pad_cap) {
            tablet_device_info info{};
            info.name = libinput_device_get_name(added);
            info.vid = libinput_device_get_id_vendor(added);
            info.pid = libinput_device_get_id_product(added);
            info.tool = tool_cap;
            info.pad = pad_cap;
            char devnode[64] = "";
            char syspath[256] = "";
            if (udev_device* ud = libinput_device_get_udev_device(added)) {
                if (const char* node = udev_device_get_devnode(ud))
                    *std::format_to_n(devnode, sizeof(devnode) - 1, "{}", node).out = '\0';
                if (const char* path = udev_device_get_syspath(ud))
                    *std::format_to_n(syspath, sizeof(syspath) - 1, "{}", path).out = '\0';
                udev_device_unref(ud);
            }
            info.devnode = devnode[0] ? devnode : nullptr;
            info.syspath = syspath[0] ? syspath : nullptr;
            if (pad_cap) {
                info.buttons = libinput_device_tablet_pad_get_num_buttons(added);
                info.rings = libinput_device_tablet_pad_get_num_rings(added);
                info.strips = libinput_device_tablet_pad_get_num_strips(added);
#ifdef LUMEN_HAS_LIBINPUT_PAD_DIAL
                info.dials = libinput_device_tablet_pad_get_num_dials(added);
#endif
                const unsigned n_groups = libinput_device_tablet_pad_get_num_mode_groups(added);
                for (unsigned gi = 0; gi < n_groups && info.groups.size() < info.k_max_groups;
                     ++gi) {
                    libinput_tablet_pad_mode_group* g =
                        libinput_device_tablet_pad_get_mode_group(added, gi);
                    if (!g)
                        continue;
                    tablet_pad_group out{};
                    out.mode_count = libinput_tablet_pad_mode_group_get_num_modes(g);
                    out.mode = libinput_tablet_pad_mode_group_get_mode(g);
                    for (unsigned b = 0; b < info.buttons && out.buttons.size() < out.k_max_buttons;
                         ++b) {
                        if (libinput_tablet_pad_mode_group_has_button(g, b))
                            out.buttons.try_push_back(b);
                        if (libinput_tablet_pad_mode_group_button_is_toggle(g, b))
                            out.toggles.try_push_back(b);
                    }
                    for (unsigned r = 0; r < info.rings && out.rings.size() < out.k_max_axes; ++r)
                        if (libinput_tablet_pad_mode_group_has_ring(g, r))
                            out.rings.try_push_back(r);
                    for (unsigned s = 0; s < info.strips && out.strips.size() < out.k_max_axes; ++s)
                        if (libinput_tablet_pad_mode_group_has_strip(g, s))
                            out.strips.try_push_back(s);
                    // The device getter transfers no reference (wlroots' pad backend
                    // uses the handle the same way) — nothing to unref.
                    info.groups.try_push_back(out);
                }
            }
            // Track only the reset-on-removal state; at capacity (no seat has nine
            // tablets) the descriptor still reaches the sink, just nothing is kept.
            if (tablets_.size() < k_max_tablets)
                tablets_.try_push_back(tablet_entry{.device = added});
            if (sink_.tablet_added)
                sink_.tablet_added(info, sink_.user);
        }
        if (sink_.device_added) {
            auto* dev = added;
            sink_.device_added(
                libinput_device_get_name(dev),
                libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_KEYBOARD) != 0,
                libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_POINTER) != 0,
                libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_TOUCH) != 0,
                libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_GESTURE) != 0,
                sink_.user);
        }
        break;
    }
    case LIBINPUT_EVENT_DEVICE_REMOVED:
        if (device_count_ > 0)
            --device_count_;
        for (unsigned i = 0; i < devices_.size(); ++i) {
            if (devices_[i].device != libinput_event_get_device(ev))
                continue;
            libinput_device_unref(static_cast<libinput_device*>(devices_[i].device));
            devices_[i] = devices_.back();
            devices_.pop_back();
            break;
        }
        // A device that comes back starts without a previous position.
        for (auto& t : absolute_)
            if (t.device == libinput_event_get_device(ev))
                t = {};
        // ...and without in-proximity tools or pad buttons held down: the removal
        // (unplug, VT switch, suspend) ends any drawing and release everything.
        for (unsigned i = 0; i < tablets_.size(); ++i) {
            if (tablets_[i].device != libinput_event_get_device(ev))
                continue;
            tablets_[i] = tablets_.back();
            tablets_.pop_back();
            break;
        }
        break;

    case LIBINPUT_EVENT_POINTER_MOTION: {
        auto* p = libinput_event_get_pointer_event(ev);
        pointer_motion_event out{};
        out.dx = libinput_event_pointer_get_dx(p);
        out.dy = libinput_event_pointer_get_dy(p);
        out.dx_unaccel = libinput_event_pointer_get_dx_unaccelerated(p);
        out.dy_unaccel = libinput_event_pointer_get_dy_unaccelerated(p);
        out.time_ms = libinput_event_pointer_get_time(p);
        out.time_us = libinput_event_pointer_get_time_usec(p);
        seat_.set_pointer_position(seat_.pointer_x() + out.dx, seat_.pointer_y() + out.dy);
        out.x = seat_.pointer_x();
        out.y = seat_.pointer_y();
        if (sink_.pointer_motion)
            sink_.pointer_motion(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE: {
        auto* p = libinput_event_get_pointer_event(ev);
        pointer_motion_event out{};
        out.absolute = true;
        // Transformed against a unit box; the compositor scales into output space, since
        // only it knows the layout.
        out.x = libinput_event_pointer_get_absolute_x_transformed(p, 1);
        out.y = libinput_event_pointer_get_absolute_y_transformed(p, 1);
        out.time_ms = libinput_event_pointer_get_time(p);
        out.time_us = libinput_event_pointer_get_time_usec(p);
        {
            void* dev = libinput_event_get_device(ev);
            absolute_track* slot = nullptr;
            for (auto& t : absolute_) {
                if (t.device == dev) {
                    slot = &t;
                    break;
                }
                if (!slot && !t.device)
                    slot = &t;
            }
            if (slot) {
                out.has_prev = slot->device == dev;
                out.prev_x = slot->x;
                out.prev_y = slot->y;
                *slot = {dev, out.x, out.y};
            }
        }
        if (sink_.pointer_motion)
            sink_.pointer_motion(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_POINTER_BUTTON: {
        auto* p = libinput_event_get_pointer_event(ev);
        pointer_button_event out{};
        out.evdev_code = libinput_event_pointer_get_button(p);
        out.which = to_button(out.evdev_code);
        out.pressed = libinput_event_pointer_get_button_state(p) ==
                      LIBINPUT_BUTTON_STATE_PRESSED;
        out.time_ms = libinput_event_pointer_get_time(p);
        out.time_us = libinput_event_pointer_get_time_usec(p);
        out.device_removed = removing_;
        if (sink_.pointer_button)
            sink_.pointer_button(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL:
    case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
    case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
        auto* p = libinput_event_get_pointer_event(ev);
        pointer_axis_event out{};
        out.time_ms = libinput_event_pointer_get_time(p);
        out.time_us = libinput_event_pointer_get_time_usec(p);
        // The source is the event type. libinput_event_pointer_get_axis_source() is only
        // valid for the deprecated LIBINPUT_EVENT_POINTER_AXIS, and calling it on these
        // makes libinput print "client bug: Invalid event type ... passed to
        // libinput_event_pointer_get_axis_source()" — which it did, 18 times in one run.
        for (const device_entry& d : devices_) {
            if (d.device == libinput_event_get_device(ev)) {
                out.scroll_factor = d.scroll_factor;
                break;
            }
        }
        out.source = type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL    ? axis_source::wheel
                     : type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER ? axis_source::finger
                                                                    : axis_source::continuous;
        if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)) {
            out.horizontal = libinput_event_pointer_get_scroll_value(
                p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL);
            if (type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL) {
                out.horizontal_discrete = libinput_event_pointer_get_scroll_value_v120(
                                              p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL) /
                                          120.0;
            }
        }
        if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)) {
            out.vertical = libinput_event_pointer_get_scroll_value(
                p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL);
            if (type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL) {
                out.vertical_discrete = libinput_event_pointer_get_scroll_value_v120(
                                            p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL) /
                                        120.0;
            }
        }
        if (sink_.pointer_axis)
            sink_.pointer_axis(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_KEYBOARD_KEY: {
        auto* k = libinput_event_get_keyboard_event(ev);
        key_event out{};
        out.evdev_keycode = libinput_event_keyboard_get_key(k);
        out.pressed = libinput_event_keyboard_get_key_state(k) ==
                      LIBINPUT_KEY_STATE_PRESSED;
        out.time_ms = libinput_event_keyboard_get_time(k);
        out.time_us = libinput_event_keyboard_get_time_usec(k);
        out.device_removed = removing_;

        // xkb state first: a client that reads modifiers after the key event must see the
        // state that key produced, and the compositor's own bindings need it too.
        const bool mods_changed = seat_.keymap().update_key(out.evdev_keycode, out.pressed);
        seat_.note_key(out.evdev_keycode, out.pressed);

        if (sink_.key)
            sink_.key(out, sink_.user);
        // After the key, and only on a real change — clients redraw on modifier events.
        if (mods_changed && sink_.modifiers)
            sink_.modifiers(seat_.keymap().modifiers(), sink_.user);
        break;
    }

    case LIBINPUT_EVENT_TOUCH_DOWN:
    case LIBINPUT_EVENT_TOUCH_MOTION:
    case LIBINPUT_EVENT_TOUCH_UP:
    case LIBINPUT_EVENT_TOUCH_CANCEL: {
        auto* t = libinput_event_get_touch_event(ev);
        touch_event out{};
        out.time_ms = libinput_event_touch_get_time(t);
        if (type == LIBINPUT_EVENT_TOUCH_DOWN || type == LIBINPUT_EVENT_TOUCH_MOTION) {
            out.slot = libinput_event_touch_get_slot(t);
            out.x = libinput_event_touch_get_x_transformed(t, 1);
            out.y = libinput_event_touch_get_y_transformed(t, 1);
        } else if (type == LIBINPUT_EVENT_TOUCH_UP) {
            out.slot = libinput_event_touch_get_slot(t);
        }
        out.kind = type == LIBINPUT_EVENT_TOUCH_DOWN     ? touch_event::phase::down
                   : type == LIBINPUT_EVENT_TOUCH_MOTION ? touch_event::phase::motion
                   : type == LIBINPUT_EVENT_TOUCH_UP     ? touch_event::phase::up
                                                         : touch_event::phase::cancel;
        if (sink_.touch)
            sink_.touch(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
    case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
    case LIBINPUT_EVENT_GESTURE_SWIPE_END:
    case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
    case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
    case LIBINPUT_EVENT_GESTURE_PINCH_END:
    case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
    case LIBINPUT_EVENT_GESTURE_HOLD_END: {
        auto* g = libinput_event_get_gesture_event(ev);
        gesture_event out{};
        switch (type) {
        case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
        case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
        case LIBINPUT_EVENT_GESTURE_SWIPE_END: out.type = gesture_event::kind::swipe; break;
        case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
        case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
        case LIBINPUT_EVENT_GESTURE_PINCH_END: out.type = gesture_event::kind::pinch; break;
        default: out.type = gesture_event::kind::hold; break;
        }
        out.stage = type == LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN ||
                            type == LIBINPUT_EVENT_GESTURE_PINCH_BEGIN ||
                            type == LIBINPUT_EVENT_GESTURE_HOLD_BEGIN
                        ? gesture_event::phase::begin
                    : type == LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE ||
                            type == LIBINPUT_EVENT_GESTURE_PINCH_UPDATE
                        ? gesture_event::phase::update
                        : gesture_event::phase::end;
        out.fingers = static_cast<unsigned>(libinput_event_gesture_get_finger_count(g));
        out.time_ms = libinput_event_gesture_get_time(g);
        out.time_us = libinput_event_gesture_get_time_usec(g);
        if (out.stage == gesture_event::phase::update) {
            out.dx = libinput_event_gesture_get_dx(g);
            out.dy = libinput_event_gesture_get_dy(g);
            out.dx_unaccel = libinput_event_gesture_get_dx_unaccelerated(g);
            out.dy_unaccel = libinput_event_gesture_get_dy_unaccelerated(g);
            if (out.type == gesture_event::kind::pinch) {
                out.scale = libinput_event_gesture_get_scale(g);
                out.rotation = libinput_event_gesture_get_angle_delta(g);
            }
        }
        if (out.stage == gesture_event::phase::end)
            out.cancelled = libinput_event_gesture_get_cancelled(g) != 0;
        if (sink_.gesture)
            sink_.gesture(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_TABLET_TOOL_AXIS:
    case LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY:
    case LIBINPUT_EVENT_TABLET_TOOL_TIP:
    case LIBINPUT_EVENT_TABLET_TOOL_BUTTON: {
        auto* t = libinput_event_get_tablet_tool_event(ev);
        tablet_tool_event out{};
        out.type = type == LIBINPUT_EVENT_TABLET_TOOL_AXIS ? tablet_tool_event::kind::axis
                   : type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY
                       ? tablet_tool_event::kind::proximity
                   : type == LIBINPUT_EVENT_TABLET_TOOL_TIP ? tablet_tool_event::kind::tip
                                                            : tablet_tool_event::kind::button;
        out.time_ms = libinput_event_tablet_tool_get_time(t);
        out.time_us = libinput_event_tablet_tool_get_time_usec(t);
        out.device_removed = removing_;
        fill_tool_identity(out.tool, libinput_event_tablet_tool_get_tool(t));
        // Position (transformed against a unit box, like an absolute pointer) and the
        // axes: every accessor reads the event's current state, valid across all four
        // kinds, and the has_changed pair per axis says what the event is about.
        out.x = libinput_event_tablet_tool_get_x_transformed(t, 1);
        out.y = libinput_event_tablet_tool_get_y_transformed(t, 1);
        out.x_changed = libinput_event_tablet_tool_x_has_changed(t) != 0;
        out.y_changed = libinput_event_tablet_tool_y_has_changed(t) != 0;
        out.dx = libinput_event_tablet_tool_get_dx(t);
        out.dy = libinput_event_tablet_tool_get_dy(t);
        out.pressure = libinput_event_tablet_tool_get_pressure(t);
        out.pressure_changed = libinput_event_tablet_tool_pressure_has_changed(t) != 0;
        out.distance = libinput_event_tablet_tool_get_distance(t);
        out.distance_changed = libinput_event_tablet_tool_distance_has_changed(t) != 0;
        out.tilt_x = libinput_event_tablet_tool_get_tilt_x(t);
        out.tilt_x_changed = libinput_event_tablet_tool_tilt_x_has_changed(t) != 0;
        out.tilt_y = libinput_event_tablet_tool_get_tilt_y(t);
        out.tilt_y_changed = libinput_event_tablet_tool_tilt_y_has_changed(t) != 0;
        out.rotation = libinput_event_tablet_tool_get_rotation(t);
        out.rotation_changed = libinput_event_tablet_tool_rotation_has_changed(t) != 0;
        out.slider = libinput_event_tablet_tool_get_slider_position(t);
        out.slider_changed = libinput_event_tablet_tool_slider_has_changed(t) != 0;
        out.wheel = libinput_event_tablet_tool_get_wheel_delta(t);
        out.wheel_discrete = libinput_event_tablet_tool_get_wheel_delta_discrete(t);
        out.wheel_changed = libinput_event_tablet_tool_wheel_has_changed(t) != 0;
        out.size_major = libinput_event_tablet_tool_get_size_major(t);
        out.size_minor = libinput_event_tablet_tool_get_size_minor(t);
        out.size_changed = libinput_event_tablet_tool_size_major_has_changed(t) != 0 ||
                           libinput_event_tablet_tool_size_minor_has_changed(t) != 0;
        // State getters are per-kind (calling them elsewhere is an application bug
        // libinput warns about — see the axis_source note in the scroll case).
        if (out.type == tablet_tool_event::kind::proximity)
            out.proximity = libinput_event_tablet_tool_get_proximity_state(t) ==
                                    LIBINPUT_TABLET_TOOL_PROXIMITY_STATE_IN
                                ? tablet_tool_event::proximity_state::in
                                : tablet_tool_event::proximity_state::out;
        if (out.type == tablet_tool_event::kind::tip)
            out.tip = libinput_event_tablet_tool_get_tip_state(t) == LIBINPUT_TABLET_TOOL_TIP_DOWN
                          ? tablet_tool_event::tip_state::down
                          : tablet_tool_event::tip_state::up;
        if (out.type == tablet_tool_event::kind::button) {
            out.evdev_code = libinput_event_tablet_tool_get_button(t);
            out.pressed =
                libinput_event_tablet_tool_get_button_state(t) == LIBINPUT_BUTTON_STATE_PRESSED;
        }
        for (auto& tab : tablets_) {
            if (tab.device != libinput_event_get_device(ev))
                continue;
            if (out.type == tablet_tool_event::kind::proximity) {
                if (out.proximity == tablet_tool_event::proximity_state::in)
                    ++tab.in_proximity;
                else if (tab.in_proximity > 0)
                    --tab.in_proximity;
            }
            break;
        }
        if (sink_.tablet_tool)
            sink_.tablet_tool(out, sink_.user);
        break;
    }

    case LIBINPUT_EVENT_TABLET_PAD_BUTTON:
    case LIBINPUT_EVENT_TABLET_PAD_KEY:
    case LIBINPUT_EVENT_TABLET_PAD_RING:
    case LIBINPUT_EVENT_TABLET_PAD_STRIP:
#ifdef LUMEN_HAS_LIBINPUT_PAD_DIAL
    case LIBINPUT_EVENT_TABLET_PAD_DIAL:
#endif
    {
        auto* p = libinput_event_get_tablet_pad_event(ev);
        tablet_pad_event out{};
        out.type = type == LIBINPUT_EVENT_TABLET_PAD_BUTTON  ? tablet_pad_event::kind::button
                   : type == LIBINPUT_EVENT_TABLET_PAD_KEY   ? tablet_pad_event::kind::key
                   : type == LIBINPUT_EVENT_TABLET_PAD_RING  ? tablet_pad_event::kind::ring
                   : type == LIBINPUT_EVENT_TABLET_PAD_STRIP ? tablet_pad_event::kind::strip
                                                             : tablet_pad_event::kind::dial;
        out.time_ms = libinput_event_tablet_pad_get_time(p);
        out.time_us = libinput_event_tablet_pad_get_time_usec(p);
        out.device_removed = removing_;
        switch (out.type) {
        case tablet_pad_event::kind::button:
            out.number = libinput_event_tablet_pad_get_button_number(p);
            out.pressed =
                libinput_event_tablet_pad_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED;
            fill_pad_group(out, p);
            break;
        case tablet_pad_event::kind::key:
            out.number = libinput_event_tablet_pad_get_key(p);
            out.pressed = libinput_event_tablet_pad_get_key_state(p) == LIBINPUT_KEY_STATE_PRESSED;
            break;
        case tablet_pad_event::kind::ring:
            out.number = libinput_event_tablet_pad_get_ring_number(p);
            out.position = libinput_event_tablet_pad_get_ring_position(p);
            out.source = libinput_event_tablet_pad_get_ring_source(p) ==
                                 LIBINPUT_TABLET_PAD_RING_SOURCE_FINGER
                             ? pad_axis_source::finger
                             : pad_axis_source::unknown;
            fill_pad_group(out, p);
            break;
        case tablet_pad_event::kind::strip:
            out.number = libinput_event_tablet_pad_get_strip_number(p);
            out.position = libinput_event_tablet_pad_get_strip_position(p);
            out.source = libinput_event_tablet_pad_get_strip_source(p) ==
                                 LIBINPUT_TABLET_PAD_STRIP_SOURCE_FINGER
                             ? pad_axis_source::finger
                             : pad_axis_source::unknown;
            fill_pad_group(out, p);
            break;
#ifdef LUMEN_HAS_LIBINPUT_PAD_DIAL
        case tablet_pad_event::kind::dial:
            out.number = libinput_event_tablet_pad_get_dial_number(p);
            out.dial_delta = libinput_event_tablet_pad_get_dial_delta_v120(p);
            break;
#else
        default: // dial events cannot arrive without the libinput 1.26 guard
            break;
#endif
        }
        // Pad buttons held: counted so a removal clears them (see `tablet_entry`).
        for (auto& tab : tablets_) {
            if (tab.device != libinput_event_get_device(ev))
                continue;
            if (out.type == tablet_pad_event::kind::button) {
                if (out.pressed)
                    ++tab.pressed_buttons;
                else if (tab.pressed_buttons > 0)
                    --tab.pressed_buttons;
            }
            break;
        }
        if (sink_.tablet_pad)
            sink_.tablet_pad(out, sink_.user);
        break;
    }

    default:
        break;
    }
}

#endif // LUMEN_HAS_INPUT

#ifdef LUMEN_HAS_INPUT
namespace {

libinput_device* li(void* d) { return static_cast<libinput_device*>(d); }

const lx::input::device_ops k_libinput_ops = {
    .tap_finger_count = [](void* d) { return libinput_device_config_tap_get_finger_count(li(d)); },
    .set_tap =
        [](void* d, bool on) {
            (void)libinput_device_config_tap_set_enabled(
                li(d), on ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
        },
    .set_tap_button_map =
        [](void* d, unsigned map) {
            (void)libinput_device_config_tap_set_button_map(
                li(d), map ? LIBINPUT_CONFIG_TAP_MAP_LMR : LIBINPUT_CONFIG_TAP_MAP_LRM);
        },
    .set_drag =
        [](void* d, bool on) {
            (void)libinput_device_config_tap_set_drag_enabled(
                li(d), on ? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
        },
    .set_drag_lock =
        [](void* d, bool on) {
            (void)libinput_device_config_tap_set_drag_lock_enabled(
                li(d), on ? LIBINPUT_CONFIG_DRAG_LOCK_ENABLED : LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
        },
#ifdef LUMEN_HAS_LIBINPUT_3FG_DRAG
    .three_finger_drag_fingers =
        [](void* d) { return static_cast<int>(libinput_device_config_3fg_drag_get_finger_count(li(d))); },
    .set_three_finger_drag =
        [](void* d, bool on) {
            (void)libinput_device_config_3fg_drag_set_enabled(
                li(d), on ? LIBINPUT_CONFIG_3FG_DRAG_ENABLED_3FG : LIBINPUT_CONFIG_3FG_DRAG_DISABLED);
        },
#else
    .three_finger_drag_fingers = nullptr,
    .set_three_finger_drag = nullptr,
#endif
    .natural_scroll_supported =
        [](void* d) { return libinput_device_config_scroll_has_natural_scroll(li(d)) != 0; },
    .set_natural_scroll =
        [](void* d, bool on) {
            (void)libinput_device_config_scroll_set_natural_scroll_enabled(li(d), on ? 1 : 0);
        },
    .scroll_methods =
        [](void* d) { return static_cast<unsigned>(libinput_device_config_scroll_get_methods(li(d))); },
    .default_scroll_method =
        [](void* d) {
            return static_cast<unsigned>(libinput_device_config_scroll_get_default_method(li(d)));
        },
    .set_scroll_method =
        [](void* d, unsigned m) {
            (void)libinput_device_config_scroll_set_method(
                li(d), static_cast<libinput_config_scroll_method>(m));
        },
    .click_methods =
        [](void* d) { return static_cast<unsigned>(libinput_device_config_click_get_methods(li(d))); },
    .default_click_method =
        [](void* d) {
            return static_cast<unsigned>(libinput_device_config_click_get_default_method(li(d)));
        },
    .set_click_method =
        [](void* d, unsigned m) {
            (void)libinput_device_config_click_set_method(
                li(d), static_cast<libinput_config_click_method>(m));
        },
    .accel_supported = [](void* d) { return libinput_device_config_accel_is_available(li(d)) != 0; },
    .accel_profiles =
        [](void* d) { return static_cast<unsigned>(libinput_device_config_accel_get_profiles(li(d))); },
    .default_accel_profile =
        [](void* d) {
            return static_cast<unsigned>(libinput_device_config_accel_get_default_profile(li(d)));
        },
    .set_accel_profile =
        [](void* d, unsigned p) {
            (void)libinput_device_config_accel_set_profile(
                li(d), static_cast<libinput_config_accel_profile>(p));
        },
    .set_accel_speed =
        [](void* d, double s) { (void)libinput_device_config_accel_set_speed(li(d), s); },
    .left_handed_supported =
        [](void* d) { return libinput_device_config_left_handed_is_available(li(d)) != 0; },
    .set_left_handed =
        [](void* d, bool on) { (void)libinput_device_config_left_handed_set(li(d), on ? 1 : 0); },
    .dwt_supported = [](void* d) { return libinput_device_config_dwt_is_available(li(d)) != 0; },
    .set_dwt =
        [](void* d, bool on) {
            (void)libinput_device_config_dwt_set_enabled(
                li(d), on ? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
        },
    .middle_emulation_supported =
        [](void* d) { return libinput_device_config_middle_emulation_is_available(li(d)) != 0; },
    .set_middle_emulation =
        [](void* d, bool on) {
            (void)libinput_device_config_middle_emulation_set_enabled(
                li(d), on ? LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED
                          : LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED);
        },
};

} // namespace
#endif

const lx::input::device_ops& lx::input::input_manager::libinput_ops() {
#ifdef LUMEN_HAS_INPUT
    return k_libinput_ops;
#else
    static const device_ops none{};
    return none;
#endif
}

void lx::input::input_manager::configure_device(device_entry& e) {
#ifdef LUMEN_HAS_INPUT
    if (!device_config_ || e.kind == device_class::other)
        return;
    const char* name = libinput_device_get_name(li(e.device));
    pointer_config c{};
    if (!device_config_(device_config_user_, name, e.kind, c))
        return;
    apply_report report{};
    apply_pointer_config(e.device, k_libinput_ops, e.kind, c, report);
    e.scroll_factor = c.scroll_factor;
    if (device_report_)
        device_report_(device_config_user_, name, e.kind, report);
#else
    (void)e;
#endif
}

void lx::input::input_manager::reapply_device_config() {
    for (device_entry& e : devices_)
        configure_device(e);
}

void lx::input::input_manager::update_leds() {
#ifdef LUMEN_HAS_INPUT
    const unsigned leds = seat_.keymap().led_mask();
    if (leds == leds_)
        return;
    leds_ = leds;
    for (const device_entry& e : devices_)
        if (e.keyboard)
            libinput_device_led_update(li(e.device), static_cast<libinput_led>(leds));
#endif
}

unsigned lx::input::input_manager::drain() {
#ifdef LUMEN_HAS_INPUT
    auto* li = static_cast<struct libinput*>(libinput_);
    if (!li)
        return 0;
    constexpr unsigned k_batch = 64;
    constexpr unsigned k_max_gone = 8;
    unsigned handled = 0;
    for (;;) {
        libinput_event* batch[k_batch];
        unsigned n = 0;
        while (n < k_batch) {
            libinput_event* ev = libinput_get_event(li);
            if (!ev)
                break;
            batch[n++] = ev;
        }
        if (n == 0)
            break;
        libinput_device* gone[k_max_gone];
        unsigned gone_count = 0;
        for (unsigned i = 0; i < n && gone_count < k_max_gone; ++i)
            if (libinput_event_get_type(batch[i]) == LIBINPUT_EVENT_DEVICE_REMOVED)
                gone[gone_count++] = libinput_event_get_device(batch[i]);
        for (unsigned i = 0; i < n; ++i) {
            removing_ = false;
            if (gone_count) {
                libinput_device* dev = libinput_event_get_device(batch[i]);
                for (unsigned g = 0; g < gone_count; ++g)
                    removing_ = removing_ || gone[g] == dev;
            }
            handle_event(batch[i]);
            libinput_event_destroy(batch[i]);
            ++handled;
        }
        removing_ = false;
    }
    return handled;
#else
    return 0;
#endif
}

unsigned lx::input::input_manager::dispatch() {
#ifdef LUMEN_HAS_INPUT
    if (!libinput_)
        return 0;
    auto* li = static_cast<struct libinput*>(libinput_);
    if (libinput_dispatch(li) != 0)
        return 0;

    return drain();
#else
    return 0;
#endif
}
