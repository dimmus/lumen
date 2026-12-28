module;

#include <wayland-client.h>

// lx.wayland.client:data — data devices on a seat, their offers and this client's sources,
// for both selections: the clipboard (wl_data_device, which also carries drag and drop) and
// the primary selection (zwp_primary_selection_device_v1). The kind is chosen at creation;
// the objects are the same to their user. An offer keeps the mime types it was announced
// with in a fixed table; the device keeps the offer being announced, the selection, the
// drag's over this client and a dropped one until its data is read. The data itself moves
// through pipes the caller makes and reads or writes on its own loop. Bodies in data.cpp.

// Bodies of lx.wayland.client:data — wl_data_device / zwp_primary_selection_device_v1, their
// offers and sources. The offers live in the device's fixed slots: no allocation per event.

#include "client_glue.h"

export module lx.wayland.client:data;

import std;

import lx.foundation;
import :types;
import :seat;
import :display;
import :surface;

import lx.trace;
export namespace lx::wayland {

/// Mime types kept per offer, and bytes per type with the NUL; past either the type is
/// counted in `dropped_mimes` and not kept.
inline constexpr unsigned k_offer_mimes = 16;
inline constexpr unsigned k_mime_bytes = 96;

/// One offer (wl_data_offer or zwp_primary_selection_offer_v1). Owned by its data_device.
/// UI affinity.
class data_offer {
public:
    data_offer() = default;
    ~data_offer();
    data_offer(const data_offer&) = delete;
    data_offer& operator=(const data_offer&) = delete;

    [[nodiscard]] selection_kind kind() const { return kind_; }
    [[nodiscard]] unsigned mime_count() const { return count_; }
    [[nodiscard]] const char* mime_at(unsigned i) const { return i < count_ ? mimes_[i] : nullptr; }
    [[nodiscard]] bool has_mime(const char* mime) const;
    [[nodiscard]] unsigned dropped_mimes() const { return dropped_; }
    /// The source writes `mime` into `fd` (the write end of a pipe; marshalling duplicates
    /// it, so the caller closes its own copy after).
    void receive(const char* mime, int fd);

    // Drag and drop (a clipboard device's drag offer; no-ops otherwise).
    /// The type this client would take at the pointer (null: none), answering `serial`
    /// (the enter's).
    void accept(std::uint32_t serial, const char* mime);
    /// The actions this client takes and the one it prefers (`k_dnd_*`; version 3).
    void set_actions(std::uint32_t actions, std::uint32_t preferred);
    /// The source's actions and the one the compositor chose (`k_dnd_*`).
    [[nodiscard]] std::uint32_t source_actions() const { return source_actions_; }
    [[nodiscard]] std::uint32_t action() const { return action_; }
    [[nodiscard]] void* native() const { return proxy_; }

    // Event entry points.
    void on_offer(const char* mime);
    void on_source_actions(std::uint32_t actions) { source_actions_ = actions; }
    void on_action(std::uint32_t action) { action_ = action; }

private:
    friend class data_device;
    void adopt(void* proxy, selection_kind kind, std::uint32_t version);
    void destroy();
    /// Drag and drop's end for the target (version 3): the data was taken.
    void finish();

    void* proxy_ = nullptr;
    selection_kind kind_ = selection_kind::clipboard;
    std::uint32_t version_ = 0;
    unsigned count_ = 0;
    unsigned dropped_ = 0;
    std::uint32_t source_actions_ = k_dnd_none;
    std::uint32_t action_ = k_dnd_none;
    bool accepted_ = false;
    char mimes_[k_offer_mimes][k_mime_bytes]{};
};

/// One source (wl_data_source or zwp_primary_selection_source_v1): what this client offers.
/// Used once (one set_selection or start_drag). UI affinity.
class data_source {
public:
    data_source() = default;
    ~data_source();
    data_source(const data_source&) = delete;
    data_source& operator=(const data_source&) = delete;

    [[nodiscard]] lx::result<void> create(display& d,
                                          selection_kind kind = selection_kind::clipboard);
    void destroy();
    [[nodiscard]] bool valid() const { return proxy_ != nullptr; }
    [[nodiscard]] selection_kind kind() const { return kind_; }
    void set_handler(data_source_handler* h) { handler_ = h; }
    /// Announces a mime type; before it is used.
    void offer(const char* mime);
    /// The drag-and-drop actions it allows (`k_dnd_*`; a clipboard source of version 3,
    /// before start_drag).
    void set_actions(std::uint32_t actions);
    [[nodiscard]] void* native() const { return proxy_; }

    // Event entry points.
    void on_send(const char* mime, int fd);
    void on_cancelled();
    void on_target(const char* mime);
    void on_action(std::uint32_t action);
    void on_drop_performed();
    void on_dnd_finished();

private:
    void* proxy_ = nullptr;
    selection_kind kind_ = selection_kind::clipboard;
    data_source_handler* handler_ = nullptr;
};

/// A data device on one seat (wl_data_device or zwp_primary_selection_device_v1). UI
/// affinity. Destroyed before the display disconnects.
class data_device {
public:
    /// The offer being announced, the selection, a drag's, a dropped one being read.
    static constexpr unsigned k_offers = 5;

    data_device() = default;
    ~data_device();
    data_device(const data_device&) = delete;
    data_device& operator=(const data_device&) = delete;

    /// Fails with `wayland_err::missing_global` without the kind's manager.
    [[nodiscard]] lx::result<void> create(display& d, seat& s,
                                          selection_kind kind = selection_kind::clipboard);
    void destroy();
    [[nodiscard]] bool valid() const { return proxy_ != nullptr; }
    [[nodiscard]] selection_kind kind() const { return kind_; }
    void set_handler(data_device_handler* h) { handler_ = h; }

    /// Makes `source` (null: none) this seat's selection of the device's kind. `serial` is
    /// the serial of the input event that asked for it (the compositor refuses another,
    /// cancelling the source).
    void set_selection(data_source* source, std::uint32_t serial);
    /// The current selection's offer; null when there is none.
    [[nodiscard]] data_offer* selection() const { return selection_; }

    /// Starts dragging `source` from `origin` (a clipboard device): `serial` is the press of
    /// the button still held (the compositor refuses another, cancelling the source).
    /// `icon` — a plain wl_surface with a buffer already attached and committed — follows
    /// the pointer for the drag's length (the device's version 2+; null: the pointer
    /// itself shows the drag).
    void start_drag(data_source& source, surface& origin, std::uint32_t serial,
                    wl_surface* icon = nullptr);
    /// The drag over this client's surfaces (null: none) and the dropped offer being read.
    [[nodiscard]] data_offer* drag_offer() const { return drag_; }
    [[nodiscard]] data_offer* dropped_offer() const { return dropped_; }
    /// The dropped offer was read (or given up): `finish` it when it was taken (version 3)
    /// and destroy it.
    void finish_drop(bool taken);
    /// Offers destroyed at once because every slot was held (never expected).
    [[nodiscard]] unsigned dropped_offers() const { return dropped_count_; }

    // Event entry points.
    void on_data_offer(void* proxy);
    void on_enter(std::uint32_t serial, void* wl_surface, double x, double y, void* proxy);
    void on_motion(double x, double y);
    void on_leave();
    void on_drop();
    void on_selection(void* proxy);

private:
    [[nodiscard]] data_offer* find(const void* proxy);
    void retire(data_offer*& slot);

    void* proxy_ = nullptr;
    display* display_ = nullptr;
    data_device_handler* handler_ = nullptr;
    selection_kind kind_ = selection_kind::clipboard;
    data_offer offers_[k_offers]{};
    data_offer* selection_ = nullptr;
    data_offer* drag_ = nullptr;
    data_offer* dropped_ = nullptr;
    std::uint32_t version_ = 0;
    unsigned dropped_count_ = 0;
};

} // namespace lx::wayland

namespace lx::wayland {

namespace {

constexpr lx::trace::category log_data{"wayland.client.data"};

} // namespace

bool data_offer::has_mime(const char* mime) const {
    if (!mime)
        return false;
    for (unsigned i = 0; i < count_; ++i)
        if (std::strcmp(mimes_[i], mime) == 0)
            return true;
    return false;
}

void data_offer::on_offer(const char* mime) {
    const std::size_t n = mime ? std::strlen(mime) : 0;
    if (n == 0 || has_mime(mime))
        return;
    if (n >= k_mime_bytes || count_ >= k_offer_mimes) {
        ++dropped_;
        return;
    }
    std::memcpy(mimes_[count_], mime, n + 1);
    ++count_;
}

#if LX_WLC_REAL

namespace {

// ── listeners: user data is the C++ object ──

const wl_data_offer_listener k_offer_listener = {
    .offer = [](void* data, wl_data_offer*,
                const char* mime) { static_cast<data_offer*>(data)->on_offer(mime); },
    .source_actions = [](void* data, wl_data_offer*,
                         std::uint32_t a) { static_cast<data_offer*>(data)->on_source_actions(a); },
    .action = [](void* data, wl_data_offer*,
                 std::uint32_t a) { static_cast<data_offer*>(data)->on_action(a); },
};

const zwp_primary_selection_offer_v1_listener k_primary_offer_listener = {
    .offer = [](void* data, zwp_primary_selection_offer_v1*,
                const char* mime) { static_cast<data_offer*>(data)->on_offer(mime); },
};

const wl_data_source_listener k_source_listener = {
    .target = [](void* data, wl_data_source*,
                 const char* mime) { static_cast<data_source*>(data)->on_target(mime); },
    .send = [](void* data, wl_data_source*, const char* mime,
               std::int32_t fd) { static_cast<data_source*>(data)->on_send(mime, fd); },
    .cancelled = [](void* data,
                    wl_data_source*) { static_cast<data_source*>(data)->on_cancelled(); },
    .dnd_drop_performed =
        [](void* data, wl_data_source*) { static_cast<data_source*>(data)->on_drop_performed(); },
    .dnd_finished = [](void* data,
                       wl_data_source*) { static_cast<data_source*>(data)->on_dnd_finished(); },
    .action = [](void* data, wl_data_source*,
                 std::uint32_t a) { static_cast<data_source*>(data)->on_action(a); },
};

const zwp_primary_selection_source_v1_listener k_primary_source_listener = {
    .send = [](void* data, zwp_primary_selection_source_v1*, const char* mime,
               std::int32_t fd) { static_cast<data_source*>(data)->on_send(mime, fd); },
    .cancelled =
        [](void* data, zwp_primary_selection_source_v1*) {
            static_cast<data_source*>(data)->on_cancelled();
        },
};

const wl_data_device_listener k_device_listener = {
    .data_offer =
        [](void* data, wl_data_device*, wl_data_offer* offer) {
            static_cast<data_device*>(data)->on_data_offer(offer);
        },
    .enter =
        [](void* data, wl_data_device*, std::uint32_t serial, wl_surface* s, wl_fixed_t x,
           wl_fixed_t y, wl_data_offer* offer) {
            static_cast<data_device*>(data)->on_enter(serial, s, wl_fixed_to_double(x),
                                                      wl_fixed_to_double(y), offer);
        },
    .leave = [](void* data, wl_data_device*) { static_cast<data_device*>(data)->on_leave(); },
    .motion =
        [](void* data, wl_data_device*, std::uint32_t, wl_fixed_t x, wl_fixed_t y) {
            static_cast<data_device*>(data)->on_motion(wl_fixed_to_double(x),
                                                       wl_fixed_to_double(y));
        },
    .drop = [](void* data, wl_data_device*) { static_cast<data_device*>(data)->on_drop(); },
    .selection = [](void* data, wl_data_device*,
                    wl_data_offer* offer) { static_cast<data_device*>(data)->on_selection(offer); },
};

const zwp_primary_selection_device_v1_listener k_primary_device_listener = {
    .data_offer =
        [](void* data, zwp_primary_selection_device_v1*, zwp_primary_selection_offer_v1* offer) {
            static_cast<data_device*>(data)->on_data_offer(offer);
        },
    .selection =
        [](void* data, zwp_primary_selection_device_v1*, zwp_primary_selection_offer_v1* offer) {
            static_cast<data_device*>(data)->on_selection(offer);
        },
};

[[nodiscard]] bool clip(selection_kind k) {
    return k == selection_kind::clipboard;
}

} // namespace

// ── data_offer ──

data_offer::~data_offer() {
    destroy();
}

void data_offer::adopt(void* proxy, selection_kind kind, std::uint32_t version) {
    destroy();
    proxy_ = proxy;
    kind_ = kind;
    version_ = version;
    wl_proxy_set_tag(static_cast<wl_proxy*>(proxy_), &lx_wlc_tag);
    if (clip(kind))
        wl_data_offer_add_listener(static_cast<wl_data_offer*>(proxy_), &k_offer_listener, this);
    else
        zwp_primary_selection_offer_v1_add_listener(
            static_cast<zwp_primary_selection_offer_v1*>(proxy_), &k_primary_offer_listener, this);
}

void data_offer::destroy() {
    if (proxy_) {
        if (clip(kind_))
            wl_data_offer_destroy(static_cast<wl_data_offer*>(proxy_));
        else
            zwp_primary_selection_offer_v1_destroy(
                static_cast<zwp_primary_selection_offer_v1*>(proxy_));
    }
    proxy_ = nullptr;
    count_ = 0;
    dropped_ = 0;
    source_actions_ = action_ = k_dnd_none;
    accepted_ = false;
}

void data_offer::receive(const char* mime, int fd) {
    if (!proxy_ || !mime || fd < 0)
        return;
    if (clip(kind_))
        wl_data_offer_receive(static_cast<wl_data_offer*>(proxy_), mime, fd);
    else
        zwp_primary_selection_offer_v1_receive(static_cast<zwp_primary_selection_offer_v1*>(proxy_),
                                               mime, fd);
}

void data_offer::accept(std::uint32_t serial, const char* mime) {
    if (!proxy_ || !clip(kind_))
        return;
    wl_data_offer_accept(static_cast<wl_data_offer*>(proxy_), serial, mime);
    accepted_ = mime != nullptr;
}

void data_offer::set_actions(std::uint32_t actions, std::uint32_t preferred) {
    if (proxy_ && clip(kind_) && version_ >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION)
        wl_data_offer_set_actions(static_cast<wl_data_offer*>(proxy_), actions, preferred);
}

void data_offer::finish() {
    if (proxy_ && clip(kind_) && accepted_ && version_ >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
        wl_data_offer_finish(static_cast<wl_data_offer*>(proxy_));
}

// ── data_source ──

data_source::~data_source() {
    destroy();
}

lx::result<void> data_source::create(display& d, selection_kind kind) {
    d.check_affinity();
    if (proxy_)
        return lx::invalid_argument("lx::wayland::data_source::create: already created");
    kind_ = kind;
    if (clip(kind)) {
        auto* m =
            static_cast<wl_data_device_manager*>(d.native_global(global_kind::data_device_manager));
        if (!m)
            return lx::make_error(lx::wayland_err::missing_global,
                                  "wl_data_device_manager is not available");
        auto* p = wl_data_device_manager_create_data_source(m);
        if (p)
            wl_data_source_add_listener(p, &k_source_listener, this);
        proxy_ = p;
    } else {
        auto* m = static_cast<zwp_primary_selection_device_manager_v1*>(
            d.native_global(global_kind::primary_selection));
        if (!m)
            return lx::make_error(lx::wayland_err::missing_global,
                                  "zwp_primary_selection_device_manager_v1 is not available");
        auto* p = zwp_primary_selection_device_manager_v1_create_source(m);
        if (p)
            zwp_primary_selection_source_v1_add_listener(p, &k_primary_source_listener, this);
        proxy_ = p;
    }
    if (!proxy_)
        return lx::make_error(lx::wayland_err::object_failed, "create_data_source failed");
    wl_proxy_set_tag(static_cast<wl_proxy*>(proxy_), &lx_wlc_tag);
    return {};
}

void data_source::destroy() {
    if (proxy_) {
        if (clip(kind_))
            wl_data_source_destroy(static_cast<wl_data_source*>(proxy_));
        else
            zwp_primary_selection_source_v1_destroy(
                static_cast<zwp_primary_selection_source_v1*>(proxy_));
    }
    proxy_ = nullptr;
}

void data_source::offer(const char* mime) {
    if (!proxy_ || !mime || !*mime)
        return;
    if (clip(kind_))
        wl_data_source_offer(static_cast<wl_data_source*>(proxy_), mime);
    else
        zwp_primary_selection_source_v1_offer(static_cast<zwp_primary_selection_source_v1*>(proxy_),
                                              mime);
}

void data_source::set_actions(std::uint32_t actions) {
    if (proxy_ && clip(kind_) &&
        wl_data_source_get_version(static_cast<wl_data_source*>(proxy_)) >=
            WL_DATA_SOURCE_SET_ACTIONS_SINCE_VERSION)
        wl_data_source_set_actions(static_cast<wl_data_source*>(proxy_), actions);
}

void data_source::on_send(const char* mime, int fd) {
    if (handler_)
        handler_->on_send(*this, mime ? mime : "", fd);
    else if (fd >= 0)
        ::close(fd);
}

void data_source::on_cancelled() {
    if (handler_)
        handler_->on_cancelled(*this);
}

void data_source::on_target(const char* mime) {
    if (handler_)
        handler_->on_target(*this, mime);
}

void data_source::on_action(std::uint32_t action) {
    if (handler_)
        handler_->on_action(*this, action);
}

void data_source::on_drop_performed() {
    if (handler_)
        handler_->on_drop_performed(*this);
}

void data_source::on_dnd_finished() {
    if (handler_)
        handler_->on_dnd_finished(*this);
}

// ── data_device ──

data_device::~data_device() {
    destroy();
}

lx::result<void> data_device::create(display& d, seat& s, selection_kind kind) {
    d.check_affinity();
    if (proxy_)
        return lx::invalid_argument("lx::wayland::data_device::create: already created");
    if (!s.bound())
        return lx::make_error(lx::wayland_err::missing_global, "no seat for a data device");
    kind_ = kind;
    auto* seat_proxy = static_cast<wl_seat*>(s.native());
    if (clip(kind)) {
        auto* m =
            static_cast<wl_data_device_manager*>(d.native_global(global_kind::data_device_manager));
        if (!m)
            return lx::make_error(lx::wayland_err::missing_global,
                                  "wl_data_device_manager is not available");
        auto* p = wl_data_device_manager_get_data_device(m, seat_proxy);
        if (p) {
            version_ = wl_data_device_get_version(p);
            wl_data_device_add_listener(p, &k_device_listener, this);
        }
        proxy_ = p;
    } else {
        auto* m = static_cast<zwp_primary_selection_device_manager_v1*>(
            d.native_global(global_kind::primary_selection));
        if (!m)
            return lx::make_error(lx::wayland_err::missing_global,
                                  "zwp_primary_selection_device_manager_v1 is not available");
        auto* p = zwp_primary_selection_device_manager_v1_get_device(m, seat_proxy);
        if (p) {
            version_ = zwp_primary_selection_device_v1_get_version(p);
            zwp_primary_selection_device_v1_add_listener(p, &k_primary_device_listener, this);
        }
        proxy_ = p;
    }
    if (!proxy_)
        return lx::make_error(lx::wayland_err::object_failed, "get_data_device failed");
    display_ = &d;
    wl_proxy_set_tag(static_cast<wl_proxy*>(proxy_), &lx_wlc_tag);
    return {};
}

void data_device::destroy() {
    for (data_offer& o : offers_)
        o.destroy();
    selection_ = drag_ = dropped_ = nullptr;
    if (proxy_) {
        if (!clip(kind_))
            zwp_primary_selection_device_v1_destroy(
                static_cast<zwp_primary_selection_device_v1*>(proxy_));
        else if (version_ >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
            wl_data_device_release(static_cast<wl_data_device*>(proxy_));
        else
            wl_data_device_destroy(static_cast<wl_data_device*>(proxy_));
    }
    proxy_ = nullptr;
    display_ = nullptr;
}

void data_device::set_selection(data_source* source, std::uint32_t serial) {
    if (!proxy_ || (source && source->kind() != kind_))
        return;
    void* src = source ? source->native() : nullptr;
    if (clip(kind_))
        wl_data_device_set_selection(static_cast<wl_data_device*>(proxy_),
                                     static_cast<wl_data_source*>(src), serial);
    else
        zwp_primary_selection_device_v1_set_selection(
            static_cast<zwp_primary_selection_device_v1*>(proxy_),
            static_cast<zwp_primary_selection_source_v1*>(src), serial);
}

void data_device::start_drag(data_source& source, surface& origin, std::uint32_t serial,
                             wl_surface* icon) {
    if (!proxy_ || !clip(kind_) || !source.valid() || source.kind() != kind_)
        return;
    if (icon && wl_data_device_get_version(static_cast<wl_data_device*>(proxy_)) < 2)
        icon = nullptr; // v1 has no icon parameter: the pointer shows the drag
    wl_data_device_start_drag(static_cast<wl_data_device*>(proxy_),
                              static_cast<wl_data_source*>(source.native()),
                              static_cast<wl_surface*>(origin.native()),
                              icon,
                              serial);
}

void data_device::finish_drop(bool taken) {
    if (!dropped_)
        return;
    if (taken)
        dropped_->finish();
    retire(dropped_);
}

data_offer* data_device::find(const void* proxy) {
    if (!proxy)
        return nullptr;
    for (data_offer& o : offers_)
        if (o.proxy_ == proxy)
            return &o;
    return nullptr;
}

void data_device::retire(data_offer*& slot) {
    if (slot)
        slot->destroy();
    slot = nullptr;
}

void data_device::on_data_offer(void* proxy) {
    if (!proxy)
        return;
    // A free slot, else one held by none of the selection, a drag or a drop (an offer
    // announced and never used, which the protocol does not expect).
    data_offer* slot = nullptr;
    for (data_offer& o : offers_)
        if (!o.proxy_) {
            slot = &o;
            break;
        }
    if (!slot)
        for (data_offer& o : offers_)
            if (&o != selection_ && &o != drag_ && &o != dropped_) {
                slot = &o;
                break;
            }
    if (!slot) {
        ++dropped_count_;
        log_data.warn("data_device: no slot for a new offer; destroyed");
        if (clip(kind_))
            wl_data_offer_destroy(static_cast<wl_data_offer*>(proxy));
        else
            zwp_primary_selection_offer_v1_destroy(
                static_cast<zwp_primary_selection_offer_v1*>(proxy));
        return;
    }
    slot->adopt(proxy, kind_, version_);
}

void data_device::on_enter(std::uint32_t serial, void* wl_surface, double x, double y,
                           void* proxy) {
    data_offer* o = find(proxy);
    if (drag_ && drag_ != o)
        retire(drag_);
    drag_ = o;
    if (handler_)
        handler_->on_drag_enter(*this, drag_, surface::from_native(wl_surface), x, y, serial);
}

void data_device::on_motion(double x, double y) {
    if (handler_)
        handler_->on_drag_motion(*this, x, y);
}

void data_device::on_leave() {
    if (handler_)
        handler_->on_drag_leave(*this);
    retire(drag_);
}

void data_device::on_drop() {
    // The offer moves to the dropped slot: it lives until `finish_drop`, while a new drag
    // may enter. A drop with no offer (another client's internal drag) has nothing to read.
    if (dropped_ && dropped_ != drag_)
        retire(dropped_);
    dropped_ = drag_;
    drag_ = nullptr;
    if (handler_)
        handler_->on_drop(*this, dropped_);
    else
        retire(dropped_);
}

void data_device::on_selection(void* proxy) {
    data_offer* o = find(proxy);
    if (selection_ && selection_ != o)
        retire(selection_);
    selection_ = o;
    if (handler_)
        handler_->on_selection(*this, selection_);
}

#else // !LX_WLC_REAL

data_offer::~data_offer() = default;
void data_offer::adopt(void*, selection_kind, std::uint32_t) {}
void data_offer::destroy() {}
void data_offer::receive(const char*, int) {}
void data_offer::accept(std::uint32_t, const char*) {}
void data_offer::set_actions(std::uint32_t, std::uint32_t) {}
void data_offer::finish() {}

data_source::~data_source() = default;
lx::result<void> data_source::create(display&, selection_kind) {
    return lx::not_implemented("lx::wayland::data_source::create");
}
void data_source::destroy() {}
void data_source::offer(const char*) {}
void data_source::set_actions(std::uint32_t) {}
void data_source::on_send(const char*, int fd) {
    if (fd >= 0)
        ::close(fd);
}
void data_source::on_cancelled() {}
void data_source::on_target(const char*) {}
void data_source::on_action(std::uint32_t) {}
void data_source::on_drop_performed() {}
void data_source::on_dnd_finished() {}

data_device::~data_device() = default;
lx::result<void> data_device::create(display&, seat&, selection_kind) {
    return lx::not_implemented("lx::wayland::data_device::create");
}
void data_device::destroy() {}
void data_device::set_selection(data_source*, std::uint32_t) {}
void data_device::start_drag(data_source&, surface&, std::uint32_t, wl_surface*) {}
void data_device::finish_drop(bool) {}
data_offer* data_device::find(const void*) {
    return nullptr;
}
void data_device::retire(data_offer*& slot) {
    slot = nullptr;
}
void data_device::on_data_offer(void*) {}
void data_device::on_enter(std::uint32_t, void*, double, double, void*) {}
void data_device::on_motion(double, double) {}
void data_device::on_leave() {}
void data_device::on_drop() {}
void data_device::on_selection(void*) {}

#endif // LX_WLC_REAL

} // namespace lx::wayland
