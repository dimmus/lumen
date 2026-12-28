module;

#include <stdio.h>

// Text input and input methods (text-input-unstable-v3 v2, input-method-unstable-v2): the
// relay between the focused client's zwp_text_input_v3 objects and the seat's one
// zwp_input_method_v2, and where the input method's popups go. Pure and Wayland-free:
// resources and clients are opaque pointers, every event leaves through a `text_input_sink`
// the wire units implement (wire_text_input.cppm, wire_input_method.cppm). UI affinity
// throughout. See docs/architecture.md, "Text input and input methods". The member bodies are
// at the end of this unit.
//
// Focus (TI1). Text-input focus is the keyboard focus, and only while an input method is
// bound (sway): `enter` goes to every text input of the focused surface's client when both
// hold, `leave` when either stops. A toolkit treats an entered text input as "an input method
// is here" and routes text through it; entered without one, GTK and Qt lose their own
// compose / dead-key handling for nothing. When the input method goes, text inputs get
// `leave` (which also clears any preedit they show) and get `enter` again when one returns.
// After `leave`, requests are ignored until the next `enter` — commits are still counted,
// because `done` must carry the client's own commit count.
//
// State (TI2). Requests edit the pending state; `enable` and `disable` reset it (the spec's
// "resets all state" and "all state information is invalidated"); `commit` makes it current.
// The cause resets to input_method after each commit. A text input is *active* when it is
// enabled and focused; an enable while another text input of the seat is enabled is ignored.
// Version 2's cursor rectangle is two-stage: the text-input commit stages it, the next
// wl_surface.commit of the focused surface applies it (`surface_committed`), so the popup
// moves in the same frame as the text it points at; enable/disable and focus changes drop
// both. Version 1 applies it at the text-input commit.
//
// The input method (TI3, TI4). Becoming active: `activate`, then the state, then `done`;
// a state commit while active: the state again (surrounding text and the cause reset at
// every IM `done`, so they are always resent — sway does the same), then `done`; losing
// activity: `deactivate`, `done`. A text input enabled again while already enabled (a new
// field) is a `deactivate` and an `activate` in one `done`: the input method resets its
// context (fcitx5 releases and re-takes its grab on exactly that). The input method's commit
// counts only when its serial equals the `done`s sent; otherwise its pending state is dropped
// (wlroots). A valid commit sends the active text input the preedit, commit string and
// deletion that were set, then `done(commits)`.
//
// Popups (TI5). A zwp_input_popup_surface_v2 is shown while the input method is active and
// the popup has content, placed at the active text input's cursor rectangle in global
// logical coordinates through `:positioner`: below and right of it, flipped above / to its
// left (sway's rule) when that does not fit the output, slid as a last resort.
// `text_input_rectangle` tells the popup where the cursor rectangle is relative to itself,
// on every change. Without a cursor rectangle the anchor is the whole surface (sway); a v2
// text input whose first rectangle is still staged has its popups wait for the commit that
// applies it, so they never appear in one place and jump to another. The relay asks the
// sink where the focused surface is
// (`surface_rect`); the compositor maps the popup in the IME popup layer.

export module lx.compositor:text_input;

import std;
import lx.foundation;

import :positioner;

export namespace lx::compositor {

/// Bytes of text either protocol carries in one string (their own limit, under libwayland's
/// 4096-byte message).
inline constexpr unsigned k_ime_text_max = 4000;

/// zwp_text_input_v3 state, double-buffered by its commit (pending → current).
struct text_input_state {
    bool enabled = false;
    bool has_surrounding = false;
    unsigned cursor = 0;
    unsigned anchor = 0;
    unsigned change_cause = 0;
    bool has_content_type = false;
    unsigned hint = 0;
    unsigned purpose = 0;
    bool has_cursor_rect = false;
    lx::rect2i cursor_rect{};
    /// v2 set_available_actions: one bit per zwp_text_input_v3.action value.
    unsigned actions = 0;
    unsigned surrounding_len = 0;
    char surrounding[k_ime_text_max + 1]{};
};

/// One zwp_text_input_v3. Allocated by the wire unit per get_text_input (client-driven,
/// never per frame), registered with the relay for its lifetime.
struct text_input_record {
    void* resource = nullptr;
    /// The owning wl_client*.
    void* client = nullptr;
    unsigned version = 1;
    /// The wl_surface it was sent `enter` for; null after `leave` (or before any enter).
    void* focus = nullptr;
    /// An enable or disable request since the last commit.
    bool toggled = false;
    text_input_state pending{};
    text_input_state current{};
    /// Commit requests so far: the serial of every `done` (the spec's count).
    unsigned commits = 0;
    /// v2: the cursor rectangle the last commit staged, applied at the focused surface's
    /// next wl_surface.commit.
    bool rect_staged = false;
    bool staged_has_rect = false;
    lx::rect2i staged_rect{};
    text_input_record* prev = nullptr;
    text_input_record* next = nullptr;
    bool linked = false;
};

/// A string the input method set, double-buffered by its commit.
struct ime_string {
    bool set = false;
    unsigned len = 0;
    char text[k_ime_text_max + 1]{};
};

/// zwp_input_method_v2. Allocated per get_input_method.
struct input_method_record {
    void* resource = nullptr;
    void* client = nullptr;
    /// The seat's input method. False for one that was sent `unavailable` (another was bound
    /// already) and for one the relay has let go of: every request is then ignored.
    bool live = false;
    /// `activate` was sent and no `deactivate` since.
    bool active = false;
    /// `done` events sent: what a commit's serial must equal.
    unsigned dones = 0;
    ime_string preedit{};
    int preedit_begin = 0;
    int preedit_end = 0;
    ime_string commit{};
    bool has_delete = false;
    unsigned delete_before = 0;
    unsigned delete_after = 0;
};

/// zwp_input_popup_surface_v2. Allocated per get_input_popup_surface.
struct input_popup_record {
    void* resource = nullptr;
    /// Its wl_surface resource.
    void* surface = nullptr;
    /// The input method it belongs to; null once that is gone (inert: never shown again).
    input_method_record* im = nullptr;
    bool has_content = false;
    lx::size2i size{};
    /// Shown at `origin` (global logical), as the sink was last told.
    bool shown = false;
    lx::point2i origin{};
    bool rect_sent = false;
    lx::rect2i sent_rect{};
    input_popup_record* prev = nullptr;
    input_popup_record* next = nullptr;
    bool linked = false;
};

/// Where the relay's decisions go (the wire units; tests record them).
struct text_input_sink {
    void* user = nullptr;
    // zwp_text_input_v3
    void (*enter)(void* user, void* text_input, void* surface) = nullptr;
    void (*leave)(void* user, void* text_input, void* surface) = nullptr;
    /// `text` null: no preedit (never sent by the relay today; kept for symmetry).
    void (*preedit)(void* user, void* text_input, const char* text, int begin, int end) = nullptr;
    void (*commit_string)(void* user, void* text_input, const char* text) = nullptr;
    void (*delete_surrounding)(void* user, void* text_input, unsigned before,
                               unsigned after) = nullptr;
    void (*done)(void* user, void* text_input, unsigned serial) = nullptr;
    // zwp_input_method_v2
    void (*im_activate)(void* user, void* im) = nullptr;
    void (*im_deactivate)(void* user, void* im) = nullptr;
    void (*im_surrounding)(void* user, void* im, const char* text, unsigned cursor,
                           unsigned anchor) = nullptr;
    void (*im_change_cause)(void* user, void* im, unsigned cause) = nullptr;
    void (*im_content_type)(void* user, void* im, unsigned hint, unsigned purpose) = nullptr;
    void (*im_done)(void* user, void* im) = nullptr;
    /// Keys go to the input method's keyboard grab (true) or to the focused client (false):
    /// the input method became active or stopped being so (design T2).
    void (*routing)(void* user, bool to_input_method) = nullptr;
    /// Where `surface` is (global logical rect of its node) and the logical rect of the
    /// output to keep popups on. False when it is not on screen (no popup is shown then).
    bool (*surface_rect)(void* user, void* surface, lx::rect2i& global, lx::rect2i& bounds) = nullptr;
    // zwp_input_popup_surface_v2
    void (*popup_show)(void* user, void* popup, void* surface, lx::point2i origin) = nullptr;
    void (*popup_hide)(void* user, void* popup, void* surface) = nullptr;
    void (*popup_rect)(void* user, void* popup, lx::rect2i rect) = nullptr;
};

/// Popup placement: the popup's global logical origin and the cursor rectangle relative to it.
struct input_popup_placement {
    lx::point2i origin{};
    lx::rect2i text_rect{};
};

/// Places a popup of `size` at `anchor` (the cursor rectangle, global logical; zero-sized when
/// the text input has none) within `bounds` (the output's logical rect): below and starting at
/// its left edge, flipped above and/or to end at its right edge when that does not fit (sway),
/// slid inside as the last resort. Through `:positioner`'s tested constraint code.
[[nodiscard]] input_popup_placement place_input_popup(lx::rect2i anchor, lx::size2i size,
                                                      lx::rect2i bounds);

/// The longest prefix of `text` that is at most `max` bytes and does not end inside a UTF-8
/// sequence.
[[nodiscard]] unsigned utf8_truncate(std::string_view text, unsigned max);

/// The text-input ↔ input-method relay of the seat. UI affinity.
class text_input_relay {
public:
    void set_sink(const text_input_sink& sink);

    // ── keyboard focus ──

    /// The keyboard focus moved to `surface` (a wl_surface resource of `client`; null: none).
    void keyboard_focus(void* surface, void* client);
    /// The focused wl_surface is being destroyed: text inputs lose it without `leave`.
    void focus_destroyed(void* surface);

    // ── zwp_text_input_v3 ──

    /// A new text input (get_text_input). It gets `enter` at once when its client has the
    /// keyboard focus and an input method is bound.
    void add(text_input_record& ti);
    /// Destroyed: an active text input deactivates the input method.
    void remove(text_input_record& ti);
    void enable(text_input_record& ti);
    void disable(text_input_record& ti);
    /// `text` (truncated to k_ime_text_max at a UTF-8 boundary); `cursor` and `anchor` are
    /// clamped into it.
    void set_surrounding(text_input_record& ti, std::string_view text, int cursor, int anchor);
    void set_change_cause(text_input_record& ti, unsigned cause);
    void set_content_type(text_input_record& ti, unsigned hint, unsigned purpose);
    void set_cursor_rect(text_input_record& ti, lx::rect2i rect);
    void set_actions(text_input_record& ti, unsigned actions);
    void commit(text_input_record& ti);
    /// wl_surface.commit of `surface` was applied: v2 staged cursor rectangles of text inputs
    /// focused on it become current.
    void surface_committed(void* surface);
    /// `surface` moved on screen, or the outputs changed: popups follow.
    void surface_moved(void* surface);
    void outputs_changed();

    // ── zwp_input_method_v2 ──

    /// A new input method. False when the seat has one already: the caller sends
    /// `unavailable`, and the record stays not live.
    [[nodiscard]] bool add_input_method(input_method_record& im);
    /// Destroyed (or its client is gone): focused text inputs get `leave`, popups go inert.
    void remove_input_method(input_method_record& im);
    void im_commit_string(input_method_record& im, std::string_view text);
    void im_preedit(input_method_record& im, std::string_view text, int begin, int end);
    void im_delete_surrounding(input_method_record& im, unsigned before, unsigned after);
    void im_commit(input_method_record& im, unsigned serial);

    // ── zwp_input_popup_surface_v2 ──

    void add_popup(input_popup_record& popup, input_method_record& im);
    /// Destroyed (or its wl_surface is): hidden if shown.
    void remove_popup(input_popup_record& popup);
    /// The popup's wl_surface committed: `has_content` and its logical size.
    void popup_committed(input_popup_record& popup, bool has_content, lx::size2i size);

    // ── queries ──

    [[nodiscard]] text_input_record* active() const { return active_; }
    [[nodiscard]] input_method_record* input_method() const { return im_; }
    /// Keys go to the input method's grab.
    [[nodiscard]] bool routing() const { return routing_; }
    [[nodiscard]] void* focus() const { return focus_; }
    [[nodiscard]] unsigned text_input_count() const { return ti_count_; }
    [[nodiscard]] unsigned popup_count() const { return popup_count_; }
    /// Every popup record, newest first (the hit-test walks the shown ones).
    template<class Fn>
    void for_each_popup(Fn&& fn) const {
        for (input_popup_record* p = popups_; p; p = p->next)
            fn(*p);
    }

private:
    void send_enter(text_input_record& ti, void* surface);
    void send_leave(text_input_record& ti);
    void update_active(text_input_record* reenabled);
    void send_state(const text_input_record& ti);
    void im_done();
    void set_routing(bool on);
    void update_popups();
    void hide_popup(input_popup_record& p);
    [[nodiscard]] bool other_enabled(const text_input_record& ti) const;

    text_input_sink sink_{};
    text_input_record* tis_ = nullptr;
    unsigned ti_count_ = 0;
    input_popup_record* popups_ = nullptr;
    unsigned popup_count_ = 0;
    input_method_record* im_ = nullptr;
    text_input_record* active_ = nullptr;
    void* focus_ = nullptr;
    void* focus_client_ = nullptr;
    bool routing_ = false;
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

void reset_state(text_input_state& s) {
    s.enabled = false;
    s.has_surrounding = false;
    s.cursor = 0;
    s.anchor = 0;
    s.change_cause = 0;
    s.has_content_type = false;
    s.hint = 0;
    s.purpose = 0;
    s.has_cursor_rect = false;
    s.cursor_rect = {};
    s.actions = 0;
    s.surrounding_len = 0;
    s.surrounding[0] = '\0';
}

/// pending → current: the scalars and only the text bytes in use (not the 4 KiB buffer).
void copy_state(text_input_state& dst, const text_input_state& src) {
    dst.enabled = src.enabled;
    dst.has_surrounding = src.has_surrounding;
    dst.cursor = src.cursor;
    dst.anchor = src.anchor;
    dst.change_cause = src.change_cause;
    dst.has_content_type = src.has_content_type;
    dst.hint = src.hint;
    dst.purpose = src.purpose;
    dst.has_cursor_rect = src.has_cursor_rect;
    dst.cursor_rect = src.cursor_rect;
    dst.actions = src.actions;
    dst.surrounding_len = src.surrounding_len;
    std::memcpy(dst.surrounding, src.surrounding, src.surrounding_len);
    dst.surrounding[src.surrounding_len] = '\0';
}

void reset_im_pending(input_method_record& im) {
    im.preedit.set = false;
    im.preedit.len = 0;
    im.preedit.text[0] = '\0';
    im.preedit_begin = 0;
    im.preedit_end = 0;
    im.commit.set = false;
    im.commit.len = 0;
    im.commit.text[0] = '\0';
    im.has_delete = false;
    im.delete_before = 0;
    im.delete_after = 0;
}

void set_string(ime_string& out, std::string_view text) {
    const unsigned n = utf8_truncate(text, k_ime_text_max);
    text.copy(out.text, n);
    out.text[n] = '\0';
    out.len = n;
    out.set = true;
}

[[nodiscard]] bool same_rect(lx::rect2i a, lx::rect2i b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

template<class T>
void link_front(T*& head, T& item) {
    item.prev = nullptr;
    item.next = head;
    if (head)
        head->prev = &item;
    head = &item;
    item.linked = true;
}

template<class T>
void unlink(T*& head, T& item) {
    if (item.prev)
        item.prev->next = item.next;
    else
        head = item.next;
    if (item.next)
        item.next->prev = item.prev;
    item.prev = nullptr;
    item.next = nullptr;
    item.linked = false;
}

} // namespace

unsigned utf8_truncate(std::string_view text, unsigned max) {
    if (text.size() <= max)
        return static_cast<unsigned>(text.size());
    unsigned n = max;
    // text[n] is the first byte left out: while it continues a sequence, the sequence it
    // belongs to started inside the prefix and is cut — drop it whole.
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0u) == 0x80u)
        --n;
    return n;
}

input_popup_placement place_input_popup(lx::rect2i anchor, lx::size2i size, lx::rect2i bounds) {
    positioner_rules r{};
    r.size = size;
    r.size_set = true;
    r.anchor_rect = anchor;
    r.anchor_rect_set = true;
    r.anchor = 6;  // bottom_left: below the cursor, starting at its left edge
    r.gravity = 8; // bottom_right: the popup grows right and down from there
    r.adjustment = k_adjust_flip_x | k_adjust_flip_y | k_adjust_slide_x | k_adjust_slide_y;
    const positioner_result placed = positioner_place(r, bounds);
    input_popup_placement out{};
    out.origin = {placed.rect.x, placed.rect.y};
    out.text_rect = {anchor.x - placed.rect.x, anchor.y - placed.rect.y, anchor.width,
                     anchor.height};
    return out;
}

void text_input_relay::set_sink(const text_input_sink& sink) { sink_ = sink; }

// ── keyboard focus ──────────────────────────────────────────────────────────

void text_input_relay::send_enter(text_input_record& ti, void* surface) {
    ti.focus = surface;
    ti.toggled = false;
    ti.rect_staged = false;
    reset_state(ti.pending);
    reset_state(ti.current);
    if (sink_.enter)
        sink_.enter(sink_.user, ti.resource, surface);
}

void text_input_relay::send_leave(text_input_record& ti) {
    void* surface = ti.focus;
    ti.focus = nullptr;
    ti.toggled = false;
    ti.rect_staged = false;
    reset_state(ti.pending);
    reset_state(ti.current);
    if (sink_.leave && surface)
        sink_.leave(sink_.user, ti.resource, surface);
}

void text_input_relay::keyboard_focus(void* surface, void* client) {
    focus_ = surface;
    focus_client_ = surface ? client : nullptr;
    for (text_input_record* ti = tis_; ti; ti = ti->next)
        if (ti->focus && ti->focus != surface)
            send_leave(*ti);
    if (im_ && surface)
        for (text_input_record* ti = tis_; ti; ti = ti->next)
            if (ti->client == client && ti->focus != surface)
                send_enter(*ti, surface);
    update_active(nullptr);
}

void text_input_relay::focus_destroyed(void* surface) {
    if (!surface)
        return;
    for (text_input_record* ti = tis_; ti; ti = ti->next) {
        if (ti->focus != surface)
            continue;
        // No `leave`: the surface it would name is gone.
        ti->focus = nullptr;
        ti->toggled = false;
        ti->rect_staged = false;
        reset_state(ti->pending);
        reset_state(ti->current);
    }
    if (focus_ == surface) {
        focus_ = nullptr;
        focus_client_ = nullptr;
    }
    update_active(nullptr);
}

// ── zwp_text_input_v3 ───────────────────────────────────────────────────────

void text_input_relay::add(text_input_record& ti) {
    if (ti.linked)
        return;
    link_front(tis_, ti);
    ++ti_count_;
    if (im_ && focus_ && ti.client == focus_client_)
        send_enter(ti, focus_);
}

void text_input_relay::remove(text_input_record& ti) {
    if (!ti.linked)
        return;
    unlink(tis_, ti);
    --ti_count_;
    ti.focus = nullptr;
    ti.current.enabled = false;
    if (active_ == &ti)
        update_active(nullptr);
}

void text_input_relay::enable(text_input_record& ti) {
    if (!ti.focus)
        return; // after leave, requests are ignored until the next enter
    // "This request resets all state associated with previous enable, disable,
    // set_surrounding_text, set_text_change_cause, set_content_type, and set_cursor_rectangle".
    reset_state(ti.pending);
    ti.pending.enabled = true;
    ti.toggled = true;
}

void text_input_relay::disable(text_input_record& ti) {
    if (!ti.focus)
        return;
    // "After an enter event or disable request all state information is invalidated".
    reset_state(ti.pending);
    ti.toggled = true;
}

void text_input_relay::set_surrounding(text_input_record& ti, std::string_view text, int cursor,
                                       int anchor) {
    if (!ti.focus)
        return;
    const unsigned n = utf8_truncate(text, k_ime_text_max);
    text.copy(ti.pending.surrounding, n);
    ti.pending.surrounding[n] = '\0';
    ti.pending.surrounding_len = n;
    const auto clamp = [n](int v) {
        return v < 0 ? 0u : static_cast<unsigned>(v) > n ? n : static_cast<unsigned>(v);
    };
    ti.pending.cursor = clamp(cursor);
    ti.pending.anchor = clamp(anchor);
    ti.pending.has_surrounding = true;
}

void text_input_relay::set_change_cause(text_input_record& ti, unsigned cause) {
    if (ti.focus)
        ti.pending.change_cause = cause;
}

void text_input_relay::set_content_type(text_input_record& ti, unsigned hint, unsigned purpose) {
    if (!ti.focus)
        return;
    ti.pending.has_content_type = true;
    ti.pending.hint = hint;
    ti.pending.purpose = purpose;
}

void text_input_relay::set_cursor_rect(text_input_record& ti, lx::rect2i rect) {
    if (!ti.focus)
        return;
    ti.pending.has_cursor_rect = true;
    ti.pending.cursor_rect = rect;
}

void text_input_relay::set_actions(text_input_record& ti, unsigned actions) {
    if (ti.focus)
        ti.pending.actions = actions;
}

bool text_input_relay::other_enabled(const text_input_record& ti) const {
    for (const text_input_record* o = tis_; o; o = o->next)
        if (o != &ti && o->current.enabled)
            return true;
    return false;
}

void text_input_relay::commit(text_input_record& ti) {
    // Counted whatever happens next: `done` carries the client's own count.
    ++ti.commits;
    const bool toggled = ti.toggled;
    ti.toggled = false;
    if (!ti.focus)
        return; // ignored until the next enter
    const bool was = ti.current.enabled;
    // "Requests to enable a text input when another text input is enabled on the same seat
    // must be ignored by compositor."
    if (ti.pending.enabled && !was && other_enabled(ti))
        ti.pending.enabled = false;
    const bool applied_has = ti.current.has_cursor_rect;
    const lx::rect2i applied = ti.current.cursor_rect;
    copy_state(ti.current, ti.pending);
    // "It must be applied and reset to initial at the next commit."
    ti.pending.change_cause = 0;
    bool rect_changed = false;
    if (ti.version >= 2) {
        // Stage 1 of 2: the rectangle waits for the focused surface's next commit; the one
        // applied stays — unless this commit carried an enable or disable, which drops both.
        bool keep_has = applied_has;
        lx::rect2i keep = applied;
        if (toggled) {
            keep_has = false;
            keep = {};
            ti.rect_staged = false;
        }
        ti.current.has_cursor_rect = keep_has;
        ti.current.cursor_rect = keep;
        if (ti.pending.has_cursor_rect) {
            ti.rect_staged = true;
            ti.staged_has_rect = true;
            ti.staged_rect = ti.pending.cursor_rect;
        }
        rect_changed = keep_has != applied_has || !same_rect(keep, applied);
    } else {
        rect_changed = ti.current.has_cursor_rect != applied_has ||
                       !same_rect(ti.current.cursor_rect, applied);
    }
    const bool reenabled = toggled && was && ti.current.enabled;
    if (active_ == &ti && ti.current.enabled && !reenabled) {
        // A state update of the active text input: the state again, then done.
        if (im_ && im_->active) {
            send_state(ti);
            im_done();
        }
        if (rect_changed)
            update_popups();
        return;
    }
    update_active(reenabled ? &ti : nullptr);
}

void text_input_relay::surface_committed(void* surface) {
    if (!tis_ || !surface)
        return;
    for (text_input_record* ti = tis_; ti; ti = ti->next) {
        if (ti->focus != surface || !ti->rect_staged)
            continue;
        ti->rect_staged = false;
        const bool changed = ti->current.has_cursor_rect != ti->staged_has_rect ||
                             !same_rect(ti->current.cursor_rect, ti->staged_rect);
        ti->current.has_cursor_rect = ti->staged_has_rect;
        ti->current.cursor_rect = ti->staged_rect;
        if (changed && ti == active_)
            update_popups();
    }
}

void text_input_relay::surface_moved(void* surface) {
    if (popups_ && active_ && active_->focus == surface)
        update_popups();
}

void text_input_relay::outputs_changed() {
    if (popups_)
        update_popups();
}

// ── the input method ────────────────────────────────────────────────────────

void text_input_relay::send_state(const text_input_record& ti) {
    if (!im_)
        return;
    const text_input_state& c = ti.current;
    // Surrounding text and the cause reset to their initial values at every IM done, so they
    // go out with every done (sway); the content type stays, but costs nothing to repeat.
    if (c.has_surrounding && sink_.im_surrounding)
        sink_.im_surrounding(sink_.user, im_->resource, c.surrounding, c.cursor, c.anchor);
    if (sink_.im_change_cause)
        sink_.im_change_cause(sink_.user, im_->resource, c.change_cause);
    if (c.has_content_type && sink_.im_content_type)
        sink_.im_content_type(sink_.user, im_->resource, c.hint, c.purpose);
}

void text_input_relay::im_done() {
    if (!im_)
        return;
    if (sink_.im_done)
        sink_.im_done(sink_.user, im_->resource);
    ++im_->dones;
}

void text_input_relay::set_routing(bool on) {
    if (routing_ == on)
        return;
    routing_ = on;
    if (sink_.routing)
        sink_.routing(sink_.user, on);
}

void text_input_relay::update_active(text_input_record* reenabled) {
    text_input_record* cand = nullptr;
    if (im_ && focus_)
        for (text_input_record* ti = tis_; ti; ti = ti->next)
            if (ti->current.enabled && ti->focus == focus_) {
                cand = ti;
                break;
            }
    if (cand == active_ && !reenabled)
        return;
    if (im_ && im_->active) {
        if (sink_.im_deactivate)
            sink_.im_deactivate(sink_.user, im_->resource);
        im_->active = false;
        // A switch straight to another text input (or the same one, enabled again) is one
        // done: the input method sees its context end and a new one begin.
        if (!cand)
            im_done();
    }
    active_ = cand;
    if (active_ && im_) {
        if (sink_.im_activate)
            sink_.im_activate(sink_.user, im_->resource);
        im_->active = true;
        send_state(*active_);
        im_done();
    }
    set_routing(im_ && im_->active);
    update_popups();
}

bool text_input_relay::add_input_method(input_method_record& im) {
    if (im_) {
        im.live = false;
        return false;
    }
    im_ = &im;
    im.live = true;
    im.active = false;
    im.dones = 0;
    reset_im_pending(im);
    // Text-input focus exists from now on: the focused client's text inputs are entered.
    if (focus_)
        for (text_input_record* ti = tis_; ti; ti = ti->next)
            if (ti->client == focus_client_ && ti->focus != focus_)
                send_enter(*ti, focus_);
    update_active(nullptr);
    return true;
}

void text_input_relay::remove_input_method(input_method_record& im) {
    const bool was_live = im.live;
    im.live = false;
    im.active = false;
    if (&im != im_ || !was_live)
        return;
    for (input_popup_record* p = popups_; p; p = p->next)
        if (p->im == &im) {
            hide_popup(*p);
            p->im = nullptr;
        }
    im_ = nullptr;
    // No input method: no text-input focus. `leave` also tells the client to drop its
    // preedit; the surface stays at hand for an input method that comes back.
    for (text_input_record* ti = tis_; ti; ti = ti->next)
        if (ti->focus)
            send_leave(*ti);
    active_ = nullptr;
    set_routing(false);
}

void text_input_relay::im_commit_string(input_method_record& im, std::string_view text) {
    if (im.live)
        set_string(im.commit, text);
}

void text_input_relay::im_preedit(input_method_record& im, std::string_view text, int begin,
                                  int end) {
    if (!im.live)
        return;
    set_string(im.preedit, text);
    im.preedit_begin = begin;
    im.preedit_end = end;
}

void text_input_relay::im_delete_surrounding(input_method_record& im, unsigned before,
                                             unsigned after) {
    if (!im.live)
        return;
    im.has_delete = true;
    im.delete_before = before;
    im.delete_after = after;
}

void text_input_relay::im_commit(input_method_record& im, unsigned serial) {
    if (!im.live)
        return;
    // "When the compositor receives a commit request with a serial different than the number
    // of past done events, it must proceed as normal, except it should not change the current
    // state" — its pending state is dropped (wlroots).
    if (serial != im.dones) {
        reset_im_pending(im);
        return;
    }
    text_input_record* ti = (&im == im_ && im.active) ? active_ : nullptr;
    if (ti) {
        if (im.preedit.set && sink_.preedit)
            sink_.preedit(sink_.user, ti->resource, im.preedit.text, im.preedit_begin,
                          im.preedit_end);
        if (im.commit.set && sink_.commit_string)
            sink_.commit_string(sink_.user, ti->resource, im.commit.text);
        if (im.has_delete && sink_.delete_surrounding)
            sink_.delete_surrounding(sink_.user, ti->resource, im.delete_before, im.delete_after);
        if (sink_.done)
            sink_.done(sink_.user, ti->resource, ti->commits);
    }
    reset_im_pending(im);
}

// ── popups ──────────────────────────────────────────────────────────────────

void text_input_relay::add_popup(input_popup_record& popup, input_method_record& im) {
    if (popup.linked)
        return;
    link_front(popups_, popup);
    ++popup_count_;
    popup.im = (im.live && &im == im_) ? &im : nullptr;
    popup.shown = false;
    popup.rect_sent = false;
}

void text_input_relay::remove_popup(input_popup_record& popup) {
    if (!popup.linked)
        return;
    hide_popup(popup);
    unlink(popups_, popup);
    --popup_count_;
    popup.im = nullptr;
}

void text_input_relay::popup_committed(input_popup_record& popup, bool has_content,
                                       lx::size2i size) {
    popup.has_content = has_content;
    popup.size = size;
    if (popup.linked)
        update_popups();
}

void text_input_relay::hide_popup(input_popup_record& p) {
    if (!p.shown)
        return;
    p.shown = false;
    p.rect_sent = false;
    if (sink_.popup_hide)
        sink_.popup_hide(sink_.user, p.resource, p.surface);
}

void text_input_relay::update_popups() {
    if (!popups_)
        return;
    bool show = im_ && im_->active && active_ && active_->focus;
    lx::rect2i srect{};
    lx::rect2i bounds{};
    if (show)
        show = sink_.surface_rect && sink_.surface_rect(sink_.user, active_->focus, srect, bounds);
    lx::rect2i anchor{};
    bool has_rect = false;
    // A v2 text input whose first rectangle is staged has its popup wait for the surface
    // commit that applies it: shown below the whole surface for one frame, it would jump.
    if (show && !active_->current.has_cursor_rect && active_->rect_staged &&
        active_->staged_has_rect)
        show = false;
    if (show) {
        const text_input_state& c = active_->current;
        has_rect = c.has_cursor_rect;
        // Without a cursor rectangle, the whole surface (sway): the popup goes below it.
        anchor = has_rect ? lx::rect2i{srect.x + c.cursor_rect.x, srect.y + c.cursor_rect.y,
                                       c.cursor_rect.width, c.cursor_rect.height}
                          : srect;
    }
    for (input_popup_record* p = popups_; p; p = p->next) {
        const bool want = show && p->im && p->im == im_ && p->has_content &&
                          p->size.width > 0 && p->size.height > 0;
        if (!want) {
            hide_popup(*p);
            continue;
        }
        const input_popup_placement at = place_input_popup(anchor, p->size, bounds);
        if (!p->shown || p->origin.x != at.origin.x || p->origin.y != at.origin.y) {
            p->shown = true;
            p->origin = at.origin;
            if (sink_.popup_show)
                sink_.popup_show(sink_.user, p->resource, p->surface, at.origin);
        }
        if (has_rect && (!p->rect_sent || !same_rect(p->sent_rect, at.text_rect))) {
            p->rect_sent = true;
            p->sent_rect = at.text_rect;
            if (sink_.popup_rect)
                sink_.popup_rect(sink_.user, p->resource, at.text_rect);
        }
    }
}

} // namespace lx::compositor
