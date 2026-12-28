module;

// lx.ui.host:roles — what a `surface` is to the compositor (ADR-010 §7 Phase 5). Each role
// wraps lx.wayland.client's object, turns its configure into a `surface_configure` and acks
// it at the commit that shows it. This is Qt's QWaylandShellIntegration seam (what
// layer-shell-qt plugs into) rather than GTK 4's closed GdkToplevel / GdkPopup pair, which
// gtk4-layer-shell has to interpose on libwayland-client to extend.
//
// - toplevel_role: xdg_toplevel with a server-side decoration request; maximized, tiled,
//   fullscreen and resizing configures bound the size; xdg_toplevel.close → its handler.
// - layer_role: zwlr_layer_surface_v1; the configure's size, 0 on an axis the client's;
//   keyboard interactivity and the layer switchable live (committed at once); closed → its
//   handler.
// - popup_role: xdg_popup on a toplevel, popup or layer parent; its geometry's size is the
//   surface's; grab before `surface::show`; popup_done → its handler.
// - subsurface_role: wl_subsurface over a parent wl_surface, desynchronized by default (it
//   draws on its own frame callbacks); its size is the client's, configured at once.
//
// Create order: `surface::create`, the role's `create`, then `surface::show`. Destroy the
// role before the surface. UI affinity.

// Bodies of lx.ui.host:roles.

export module lx.ui.host:roles;

import std;

import lx.foundation;
import lx.wayland.client;

import :surface;

import lx.runtime;
import :context;
export namespace lx::ui::host {

class toplevel_role final : public surface_role, public lx::wayland::toplevel_handler {
public:
    toplevel_role() = default;
    ~toplevel_role() override;
    toplevel_role(const toplevel_role&) = delete;
    toplevel_role& operator=(const toplevel_role&) = delete;

    /// xdg_toplevel on `s` (created, not shown); the min size from `s`'s options.
    [[nodiscard]] lx::result<void> create(surface& s, const lx::wayland::toplevel_options& options);
    void destroy();
    [[nodiscard]] bool valid() const { return toplevel_.valid(); }
    /// xdg_toplevel.close: `fn(user)` (none: ignored).
    void set_close_handler(void (*fn)(void* user), void* user) {
        close_fn_ = fn;
        close_user_ = user;
    }
    [[nodiscard]] lx::wayland::toplevel& toplevel() { return toplevel_; }
    [[nodiscard]] const lx::wayland::toplevel& toplevel() const { return toplevel_; }

    void role_ack(std::uint32_t serial) override;
    void role_surface_destroyed() override { destroy(); }
    void on_configure(lx::wayland::toplevel& t, const lx::wayland::toplevel_configure& c) override;
    void on_close(lx::wayland::toplevel& t) override;

private:
    surface* surface_ = nullptr;
    lx::wayland::toplevel toplevel_{};
    void (*close_fn_)(void*) = nullptr;
    void* close_user_ = nullptr;
};

struct layer_role_options {
    lx::wayland::layer_options layer{};
    /// Logical px; 0 on an axis: stretched between its anchors (the compositor's size).
    lx::size2i size{};
    std::uint32_t anchor = 0;
    std::int32_t exclusive_zone = 0;
    /// top, right, bottom, left.
    std::int32_t margin[4]{};
    lx::wayland::keyboard_interactivity keyboard = lx::wayland::keyboard_interactivity::none;
};

class layer_role final : public surface_role, public lx::wayland::layer_handler {
public:
    layer_role() = default;
    ~layer_role() override;
    layer_role(const layer_role&) = delete;
    layer_role& operator=(const layer_role&) = delete;

    /// zwlr_layer_surface_v1 on `s` (created, not shown) with its initial state.
    [[nodiscard]] lx::result<void> create(surface& s, const layer_role_options& options);
    void destroy();
    [[nodiscard]] bool valid() const { return layer_.valid(); }
    /// zwlr_layer_surface_v1.closed: `fn(user)` (none: ignored; the surface stays unmapped).
    void set_closed_handler(void (*fn)(void* user), void* user) {
        closed_fn_ = fn;
        closed_user_ = user;
    }
    /// Live changes, committed at once (double-buffered layer state). False when the bound
    /// version lacks the request (nothing sent).
    bool set_keyboard_interactivity(lx::wayland::keyboard_interactivity k);
    bool set_layer(lx::wayland::layer l);
    void set_exclusive_zone(std::int32_t zone);
    [[nodiscard]] lx::wayland::layer_surface& layer() { return layer_; }
    [[nodiscard]] const lx::wayland::layer_surface& layer() const { return layer_; }

    void role_ack(std::uint32_t serial) override;
    void role_surface_destroyed() override { destroy(); }
    void on_configure(lx::wayland::layer_surface& l, const lx::wayland::layer_configure& c) override;
    void on_closed(lx::wayland::layer_surface& l) override;

private:
    surface* surface_ = nullptr;
    lx::wayland::layer_surface layer_{};
    void (*closed_fn_)(void*) = nullptr;
    void* closed_user_ = nullptr;
};

class popup_role final : public surface_role, public lx::wayland::popup_handler {
public:
    popup_role() = default;
    ~popup_role() override;
    popup_role(const popup_role&) = delete;
    popup_role& operator=(const popup_role&) = delete;

    /// xdg_popup on `s` (created, not shown), placed by `where` against the parent.
    [[nodiscard]] lx::result<void> create(surface& s, toplevel_role& parent,
                                          const lx::wayland::positioner_desc& where);
    [[nodiscard]] lx::result<void> create(surface& s, popup_role& parent,
                                          const lx::wayland::positioner_desc& where);
    [[nodiscard]] lx::result<void> create(surface& s, layer_role& parent,
                                          const lx::wayland::positioner_desc& where);
    void destroy();
    [[nodiscard]] bool valid() const { return popup_.valid(); }
    /// xdg_popup.popup_done: `fn(user)` (dismissed; destroy it).
    void set_done_handler(void (*fn)(void* user), void* user) {
        done_fn_ = fn;
        done_user_ = user;
    }
    /// An explicit grab for the press / key `serial` on the default seat; before `show`.
    void grab(std::uint32_t serial);
    void reposition(const lx::wayland::positioner_desc& where, std::uint32_t token);
    [[nodiscard]] lx::wayland::popup& popup() { return popup_; }
    [[nodiscard]] const lx::wayland::popup& popup() const { return popup_; }

    void role_ack(std::uint32_t serial) override;
    void role_surface_destroyed() override { destroy(); }
    void on_configure(lx::wayland::popup& p, const lx::wayland::popup_configure& c) override;
    void on_done(lx::wayland::popup& p) override;

private:
    [[nodiscard]] lx::result<void> created(surface& s, lx::result<void> made);

    surface* surface_ = nullptr;
    lx::wayland::popup popup_{};
    void (*done_fn_)(void*) = nullptr;
    void* done_user_ = nullptr;
};

class subsurface_role final : public surface_role {
public:
    subsurface_role() = default;
    ~subsurface_role();
    subsurface_role(const subsurface_role&) = delete;
    subsurface_role& operator=(const subsurface_role&) = delete;

    /// wl_subsurface of `s` over `parent` at `at` (logical px from the parent's origin),
    /// desynchronized, configured at once at `s`'s option size.
    [[nodiscard]] lx::result<void> create(surface& s, lx::wayland::surface& parent, lx::point2i at);
    void destroy();
    [[nodiscard]] bool valid() const { return sub_.valid(); }
    /// Double-buffered on the parent: applied by the parent's next commit.
    void set_position(lx::point2i at) { sub_.set_position(at); }
    void place_above(lx::wayland::surface& sibling) { sub_.place_above(sibling); }
    void place_below(lx::wayland::surface& sibling) { sub_.place_below(sibling); }
    /// A new size (logical px): drawn at the next frame.
    void resize(lx::size2i size);
    [[nodiscard]] lx::wayland::subsurface& subsurface() { return sub_; }

    void role_ack(std::uint32_t serial) override { (void)serial; }
    void role_surface_destroyed() override { destroy(); }

private:
    surface* surface_ = nullptr;
    lx::wayland::subsurface sub_{};
};

} // namespace lx::ui::host

namespace lx::ui::host {

namespace {

[[nodiscard]] lx::result<void> not_created(const char* what) {
    return lx::invalid_argument(what);
}

} // namespace

// ── toplevel ──

toplevel_role::~toplevel_role() { destroy(); }

lx::result<void> toplevel_role::create(surface& s, const lx::wayland::toplevel_options& options) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid())
        return not_created("lx::ui::host::toplevel_role::create: the surface is not created");
    if (valid())
        return lx::invalid_argument("lx::ui::host::toplevel_role::create: already created");
    if (auto made = toplevel_.create(s.owner().display(), s.wl(), options); !made)
        return made;
    toplevel_.set_handler(this);
    surface_ = &s;
    s.set_role(this);
    return {};
}

void toplevel_role::destroy() {
    if (surface_)
        surface_->set_role(nullptr);
    surface_ = nullptr;
    toplevel_.destroy();
}

void toplevel_role::role_ack(std::uint32_t serial) { toplevel_.ack_configure(serial); }

void toplevel_role::on_configure(lx::wayland::toplevel& t, const lx::wayland::toplevel_configure& c) {
    (void)t;
    if (!surface_)
        return;
    // A maximized or tiled size is the size; a fullscreen or resizing one the most it may
    // take (xdg-shell): the client's minimum does not apply to either.
    namespace wl = lx::wayland;
    const std::uint32_t bounded_states = wl::state_maximized | wl::state_fullscreen |
                                         wl::state_resizing | wl::state_tiled_left |
                                         wl::state_tiled_right | wl::state_tiled_top |
                                         wl::state_tiled_bottom;
    surface_->configure({c.serial, c.size, (c.states & bounded_states) != 0});
}

void toplevel_role::on_close(lx::wayland::toplevel& t) {
    (void)t;
    if (close_fn_)
        close_fn_(close_user_);
}

// ── layer surface ──

layer_role::~layer_role() { destroy(); }

lx::result<void> layer_role::create(surface& s, const layer_role_options& options) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid())
        return not_created("lx::ui::host::layer_role::create: the surface is not created");
    if (valid())
        return lx::invalid_argument("lx::ui::host::layer_role::create: already created");
    if (auto made = layer_.create(s.owner().display(), s.wl(), options.layer); !made)
        return made;
    layer_.set_handler(this);
    // The initial state goes with the initial commit (`surface::show`).
    layer_.set_size(options.size);
    if (options.anchor)
        layer_.set_anchor(options.anchor);
    if (options.exclusive_zone)
        layer_.set_exclusive_zone(options.exclusive_zone);
    if (options.margin[0] || options.margin[1] || options.margin[2] || options.margin[3])
        layer_.set_margin(options.margin[0], options.margin[1], options.margin[2], options.margin[3]);
    if (options.keyboard != lx::wayland::keyboard_interactivity::none)
        (void)layer_.set_keyboard_interactivity(options.keyboard);
    surface_ = &s;
    s.set_role(this);
    return {};
}

void layer_role::destroy() {
    if (surface_)
        surface_->set_role(nullptr);
    surface_ = nullptr;
    layer_.destroy();
}

bool layer_role::set_keyboard_interactivity(lx::wayland::keyboard_interactivity k) {
    if (!layer_.set_keyboard_interactivity(k))
        return false;
    if (surface_)
        surface_->commit_state();
    return true;
}

bool layer_role::set_layer(lx::wayland::layer l) {
    if (!layer_.set_layer(l))
        return false;
    if (surface_)
        surface_->commit_state();
    return true;
}

void layer_role::set_exclusive_zone(std::int32_t zone) {
    layer_.set_exclusive_zone(zone);
    if (surface_)
        surface_->commit_state();
}

void layer_role::role_ack(std::uint32_t serial) { layer_.ack_configure(serial); }

void layer_role::on_configure(lx::wayland::layer_surface& l, const lx::wayland::layer_configure& c) {
    (void)l;
    // 0 on an axis: the size the client asked for (the surface's options) — the role's
    // `size` is what it asked, the surface's own the fallback.
    if (surface_)
        surface_->configure({c.serial, c.size, false});
}

void layer_role::on_closed(lx::wayland::layer_surface& l) {
    (void)l;
    if (closed_fn_)
        closed_fn_(closed_user_);
}

// ── popup ──

popup_role::~popup_role() { destroy(); }

lx::result<void> popup_role::created(surface& s, lx::result<void> made) {
    if (!made)
        return made;
    popup_.set_handler(this);
    surface_ = &s;
    s.set_role(this);
    return {};
}

lx::result<void> popup_role::create(surface& s, toplevel_role& parent,
                                    const lx::wayland::positioner_desc& where) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid() || !parent.valid())
        return not_created("lx::ui::host::popup_role::create: the surface or parent is not created");
    return created(s, popup_.create(s.owner().display(), s.wl(), parent.toplevel(), where));
}

lx::result<void> popup_role::create(surface& s, popup_role& parent,
                                    const lx::wayland::positioner_desc& where) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid() || !parent.valid())
        return not_created("lx::ui::host::popup_role::create: the surface or parent is not created");
    return created(s, popup_.create(s.owner().display(), s.wl(), parent.popup(), where));
}

lx::result<void> popup_role::create(surface& s, layer_role& parent,
                                    const lx::wayland::positioner_desc& where) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid() || !parent.valid())
        return not_created("lx::ui::host::popup_role::create: the surface or parent is not created");
    return created(s, popup_.create(s.owner().display(), s.wl(), parent.layer(), where));
}

void popup_role::destroy() {
    if (surface_)
        surface_->set_role(nullptr);
    surface_ = nullptr;
    popup_.destroy();
}

void popup_role::grab(std::uint32_t serial) {
    if (!surface_)
        return;
    if (lx::wayland::seat* seat = surface_->owner().display().default_seat())
        popup_.grab(*seat, serial);
}

void popup_role::reposition(const lx::wayland::positioner_desc& where, std::uint32_t token) {
    popup_.reposition(where, token);
}

void popup_role::role_ack(std::uint32_t serial) { popup_.ack_configure(serial); }

void popup_role::on_configure(lx::wayland::popup& p, const lx::wayland::popup_configure& c) {
    (void)p;
    // The geometry's size is the popup's (the compositor's constraint solution).
    if (surface_)
        surface_->configure({c.serial, {c.geometry.width, c.geometry.height}, true});
}

void popup_role::on_done(lx::wayland::popup& p) {
    (void)p;
    if (done_fn_)
        done_fn_(done_user_);
}

// ── subsurface ──

subsurface_role::~subsurface_role() { destroy(); }

lx::result<void> subsurface_role::create(surface& s, lx::wayland::surface& parent, lx::point2i at) {
    lx::runtime::assert_affinity(lx::runtime::affinity::ui);
    if (!s.valid())
        return not_created("lx::ui::host::subsurface_role::create: the surface is not created");
    if (valid())
        return lx::invalid_argument("lx::ui::host::subsurface_role::create: already created");
    if (auto made = sub_.create(s.owner().display(), s.wl(), parent); !made)
        return made;
    sub_.set_position(at);
    // Its own frame callbacks: a desynchronized child commits without waiting for the parent.
    sub_.set_desync();
    surface_ = &s;
    s.set_role(this);
    // No configure event: the client's size is the size, drawn at once.
    s.configure({0, {}, false});
    return {};
}

void subsurface_role::destroy() {
    if (surface_)
        surface_->set_role(nullptr);
    surface_ = nullptr;
    sub_.destroy();
}

void subsurface_role::resize(lx::size2i size) {
    if (surface_)
        surface_->configure({0, size, true});
}

} // namespace lx::ui::host
