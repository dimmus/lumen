module;

// Screen capture policy (design-app-compat-capture Part D): ext-image-copy-capture-v1
// sessions over ext-image-capture-source-v1 sources, and wlr-screencopy-unstable-v1 frames
// as one-shot sessions of the same model. Wayland-free and pure: the wire (wire_capture.cppm,
// wire_screencopy.cpp) keeps the protocol objects and asks this partition what a request
// means — which protocol error, whether a buffer fits the session's constraints, and what a
// requested frame gets now (a copy, the lock curtain, nothing yet, or `stopped`). The
// render-side work (blits, read-backs, re-composites) is `:capture_engine`'s.
//
// The rules, in short (design §0 CC1–CC10):
//   - one frame per session (the protocol's), at most `k_capture_sessions` sessions, 16 per
//     client — a session beyond either is created and stopped at once;
//   - an output session's frames are its output's composited scanout, a toplevel session's
//     its window's tree projected into the buffer (a capture view of the scene);
//   - from the lock request on, no frame carries session content: the next frame of every
//     session is a black curtain, then frames are held until unlock — except output
//     sessions of the client holding the lock, which see the lock surfaces once the scene
//     is locked (CC7);
//   - a paused (VT away) or dark output holds its sessions' frames (CC8);
//   - an output or window that goes stops its sessions (CC9).
//
// UI affinity. The bodies are at the end of this unit.

export module lx.compositor:capture;

import std;

import lx.foundation;
import lx.gfx;

export namespace lx::compositor {

inline constexpr unsigned k_capture_sessions = 64;
inline constexpr unsigned k_capture_sessions_per_client = 16;
/// Toplevel sessions render through scene capture views, one per captured window (several
/// sessions of one window share it).
inline constexpr unsigned k_capture_toplevel_views = 8;

/// wl_shm.format codes (what ext_image_copy_capture_session_v1.shm_format and
/// zwlr_screencopy_frame_v1.buffer carry).
inline constexpr std::uint32_t k_wl_shm_argb8888 = 0;
inline constexpr std::uint32_t k_wl_shm_xrgb8888 = 1;

enum class capture_source_kind : unsigned char { none, output, toplevel };

/// ext_image_copy_capture_frame_v1.failure_reason.
enum class capture_failure : unsigned { unknown = 0, buffer_constraints = 1, stopped = 2 };

/// ext_image_copy_capture_frame_v1.error (0: none).
enum class capture_frame_error : unsigned {
    none = 0,
    no_buffer = 1,
    invalid_buffer_damage = 2,
    already_captured = 3,
};

/// What a session accepts (ext_image_copy_capture_session_v1 constraint events): the buffer
/// size, shm formats (wl_shm codes), dma-buf formats (fourcc, LINEAR only) and the dma-buf
/// device. Sent at creation and whenever it changes, closed by `done`.
struct capture_constraints {
    lx::size2i size{};
    std::uint32_t shm_formats[2]{};
    unsigned shm_count = 0;
    lx::fourcc dmabuf_formats[2]{};
    unsigned dmabuf_count = 0;
    /// dev_t of the dma-buf device; 0: dma-buf is not offered.
    unsigned long long dmabuf_device = 0;

    [[nodiscard]] bool operator==(const capture_constraints& o) const;
    [[nodiscard]] bool valid() const { return size.width > 0 && size.height > 0; }
};

/// What the backend offers: shm only (CPU, Vulkan), or shm and LINEAR dma-buf (GL).
[[nodiscard]] capture_constraints make_capture_constraints(lx::size2i size, bool dmabuf,
                                                           unsigned long long dmabuf_device);

/// A client buffer as the wire found it.
enum class capture_buffer_kind : unsigned char { none, shm, dmabuf };
struct capture_buffer_desc {
    capture_buffer_kind kind = capture_buffer_kind::none;
    unsigned width = 0;
    unsigned height = 0;
    /// shm: the wl_shm format code; dma-buf: the fourcc.
    std::uint32_t format = 0;
    unsigned long long modifier = 0;
    unsigned stride = 0;
    /// dma-buf planes (only single-plane buffers are accepted).
    unsigned planes = 0;
};

/// Whether a buffer matches the constraints: its size, a format offered for its kind, and
/// for dma-buf one plane with the LINEAR (or the implicit, invalid) modifier, for shm a
/// stride of at least width × 4. False is `failed(buffer_constraints)`.
[[nodiscard]] bool capture_buffer_fits(const capture_constraints& c, const capture_buffer_desc& b);

/// The frame object's requests before capture (ext_image_copy_capture_frame_v1).
struct capture_frame_requests {
    bool buffer = false;
    bool captured = false;
    /// damage_buffer, buffer pixels (clipped to the buffer at capture).
    lx::gfx::damage_region damage{};
};
/// attach_buffer: `already_captured` after capture.
[[nodiscard]] capture_frame_error capture_frame_attach(capture_frame_requests& f);
/// damage_buffer: `invalid_buffer_damage` for x < 0, y < 0, w ≤ 0, h ≤ 0; `already_captured`
/// after capture. Otherwise the rect joins the frame's damage.
[[nodiscard]] capture_frame_error capture_frame_damage(capture_frame_requests& f, int x, int y,
                                                       int w, int h);
/// capture: `already_captured` the second time, `no_buffer` without an attached buffer.
[[nodiscard]] capture_frame_error capture_frame_capture(capture_frame_requests& f);

/// A session as the policy sees it.
struct capture_session {
    bool used = false;
    /// Bumped at every open of the slot: render jobs and completions name it, so neither a
    /// late completion nor a cancelled job reaches the slot's next session.
    unsigned generation = 0;
    capture_source_kind kind = capture_source_kind::none;
    /// lx client id of the session's owner (0 for none).
    unsigned client = 0;
    /// Output sessions: the output slot (render) and its id (the session's identity: a slot
    /// reused by another output is not the same source).
    unsigned output_slot = 0;
    lx::output_id output{};
    /// Toplevel sessions.
    lx::toplevel_id toplevel{};
    bool paint_cursors = false;
    /// A one-shot session of a wlr-screencopy frame.
    bool screencopy = false;
    bool stopped = false;
    /// A frame went ready (the first one carries full damage and is never held back).
    bool delivered = false;
    /// The lock curtain was delivered (frames are held until unlock, then full damage).
    bool curtained = false;
    /// The next delivered frame carries full damage (first frame, constraints changed,
    /// resume, unlock).
    bool full_damage = true;
    capture_constraints constraints{};
};

/// Fixed table of sessions. Index + 1 is a session's handle (0: none).
class capture_session_table {
public:
    /// A new session for `client`. 0 when the table or the client's share is full — the
    /// wire then makes the object and stops it at once.
    [[nodiscard]] unsigned open(unsigned client, capture_source_kind kind);
    void close(unsigned handle);
    /// `capture_session*`, or `const capture_session*` on a const table.
    [[nodiscard]] auto get(this auto& self, unsigned handle) -> decltype(&self.sessions_[0]) {
        if (handle == 0 || handle > k_capture_sessions || !self.sessions_[handle - 1].used)
            return nullptr;
        return &self.sessions_[handle - 1];
    }
    /// The session of `handle` if it is still of `generation`.
    [[nodiscard]] capture_session* get(unsigned handle, unsigned generation);
    [[nodiscard]] unsigned count() const { return count_; }
    [[nodiscard]] unsigned count_of(unsigned client) const;
    /// Calls `fn(handle, session)` for every open session.
    template <class Fn>
    void for_each(Fn&& fn) {
        if (count_ == 0)
            return;
        for (unsigned i = 0; i < k_capture_sessions; ++i)
            if (sessions_[i].used)
                fn(i + 1, sessions_[i]);
    }

private:
    capture_session sessions_[k_capture_sessions]{};
    unsigned count_ = 0;
};

/// The world a requested frame is decided in.
struct capture_env {
    /// From the lock request until unlock (ext-session-lock-v1: `locking` and `locked`).
    bool locked = false;
    /// The lx client id holding the lock (0: none).
    unsigned locker_client = 0;
    /// The source output has published a frame built with the scene locked (`lock_frame`):
    /// its scanout shows only lock surfaces from that frame on.
    bool lock_scene_shown = false;
    /// The source is gone (output removed, window unmapped).
    bool source_gone = false;
    /// The source output's display is stopped: VT away, powered off.
    bool held = false;
};

enum class capture_action : unsigned char {
    /// Nothing can be delivered yet (held, curtained and locked): stays requested.
    wait,
    /// Copy the source (the render thread waits for new content unless the frame is the
    /// session's first, or its full damage is due).
    copy,
    /// The black lock curtain, full damage; afterwards frames are held until unlock.
    curtain,
    /// failed(stopped).
    stop,
};

/// What a session's requested frame gets now (CC7–CC9).
[[nodiscard]] capture_action capture_decide(const capture_session& s, const capture_env& env);

/// The damage the render thread composited into one output since a point: a ring of the
/// last `k_depth` composites' damage, each numbered (`seq`, from 1). A capture session
/// remembers the seq it last copied; the copy region is everything since. Render affinity.
class capture_damage_ring {
public:
    static constexpr unsigned k_depth = 8;
    /// A composite with `damage` (output pixels) happened; returns its seq.
    unsigned record(const lx::gfx::damage_region& damage);
    /// Union of the damage of composites (`after`, `seq()`] into `out`. False when that range
    /// is older than the ring keeps (the caller copies everything). `after == seq()`: empty.
    [[nodiscard]] bool since(unsigned after, lx::gfx::damage_region& out) const;
    [[nodiscard]] unsigned seq() const { return seq_; }
    /// The content changed in a way damage does not describe (a new mode): every older seq
    /// now means "everything".
    void reset();

private:
    lx::gfx::damage_region ring_[k_depth]{};
    unsigned seq_ = 0;
    unsigned floor_ = 0;
};

/// Where the pointer image lands in an output's pixels: the image `img_w` x `img_h` with its
/// hotspot (`hot_x`, `hot_y`, already turned by the output's transform when it is), placed
/// at the layout point (`x`, `y`) on an output at `origin` / `scale` / `transform` with mode
/// `mode`. The same math as the cursor plane's. Returns the rect (may reach off the output).
[[nodiscard]] lx::rect2i capture_cursor_rect(double x, double y, lx::point2i origin, double scale,
                                             lx::buffer_transform transform, lx::size2i mode,
                                             unsigned img_w, unsigned img_h, int hot_x, int hot_y);

/// Premultiplied ARGB8888 `src` (`src_w` x `src_h`, `src_stride_px` words per row) over the
/// BGRA rows of `dst` (`dst_w` x `dst_h`, `dst_stride` bytes) at (`x`, `y`), clipped. Opaque
/// destinations (XRGB) keep their alpha byte at 0xFF.
void capture_blend_argb(unsigned char* dst, unsigned dst_w, unsigned dst_h, unsigned dst_stride,
                        const std::uint32_t* src, unsigned src_w, unsigned src_h,
                        unsigned src_stride_px, int x, int y);

/// The pointer a frame painted (paint_cursors), in source pixels: the next frame repaints
/// where it was and decides whether a pointer move alone is reason for a frame. Kept by UI
/// per session (per client and output for wlr-screencopy's one-shot frames) and carried by
/// every render job and completion — render keeps no per-session pointer state.
struct capture_cursor_memo {
    bool known = false;
    bool painted = false;
    lx::rect2i rect{};
    unsigned generation = 0;
};

/// wlr-screencopy `copy_with_damage`: per (client, output), the damage-ring seq of that
/// client's last copy of that output — its next frame waits for a composite past it and
/// reports the damage since. Fixed table; the least recently used entry is taken over (its
/// next frame is then full).
class screencopy_seq_table {
public:
    static constexpr unsigned k_entries = 32;
    /// False when the client has not copied that output yet (or its entry was taken over).
    [[nodiscard]] bool get(unsigned client, lx::output_id output, unsigned& seq,
                           capture_cursor_memo& cursor) const;
    void set(unsigned client, lx::output_id output, unsigned seq,
             const capture_cursor_memo& cursor);
    /// A client is gone: its entries are freed.
    void forget_client(unsigned client);

private:
    struct entry {
        unsigned client = 0;
        lx::output_id output{};
        unsigned seq = 0;
        capture_cursor_memo cursor{};
        unsigned long long used = 0;
        bool live = false;
    };
    entry entries_[k_entries]{};
    unsigned long long clock_ = 0;
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

/// DRM_FORMAT_MOD_LINEAR and DRM_FORMAT_MOD_INVALID (the implicit modifier a client that
/// passes none gets from linux-dmabuf).
constexpr unsigned long long k_mod_linear = 0;
constexpr unsigned long long k_mod_invalid = 0x00ffffffffffffffull;

constexpr lx::fourcc fourcc_of(char a, char b, char c, char d) {
    return static_cast<lx::fourcc>(static_cast<unsigned>(a) | (static_cast<unsigned>(b) << 8) |
                                   (static_cast<unsigned>(c) << 16) |
                                   (static_cast<unsigned>(d) << 24));
}
constexpr lx::fourcc k_xr24 = fourcc_of('X', 'R', '2', '4');
constexpr lx::fourcc k_ar24 = fourcc_of('A', 'R', '2', '4');

} // namespace

bool capture_constraints::operator==(const capture_constraints& o) const {
    if (size.width != o.size.width || size.height != o.size.height ||
        shm_count != o.shm_count || dmabuf_count != o.dmabuf_count ||
        dmabuf_device != o.dmabuf_device)
        return false;
    for (unsigned i = 0; i < shm_count; ++i)
        if (shm_formats[i] != o.shm_formats[i])
            return false;
    for (unsigned i = 0; i < dmabuf_count; ++i)
        if (dmabuf_formats[i] != o.dmabuf_formats[i])
            return false;
    return true;
}

capture_constraints make_capture_constraints(lx::size2i size, bool dmabuf,
                                             unsigned long long dmabuf_device) {
    capture_constraints c{};
    c.size = size;
    // XRGB first: the scanout has no alpha, and a client that takes the first format offered
    // (grim, xdpw) then gets exactly what the copy produces. The order never changes (niri:
    // clients depend on it).
    c.shm_formats[0] = k_wl_shm_xrgb8888;
    c.shm_formats[1] = k_wl_shm_argb8888;
    c.shm_count = 2;
    if (dmabuf && dmabuf_device != 0) {
        c.dmabuf_formats[0] = k_xr24;
        c.dmabuf_formats[1] = k_ar24;
        c.dmabuf_count = 2;
        c.dmabuf_device = dmabuf_device;
    }
    return c;
}

bool capture_buffer_fits(const capture_constraints& c, const capture_buffer_desc& b) {
    if (!c.valid() || b.width != static_cast<unsigned>(c.size.width) ||
        b.height != static_cast<unsigned>(c.size.height))
        return false;
    switch (b.kind) {
    case capture_buffer_kind::shm:
        if (b.stride < b.width * 4u)
            return false;
        for (unsigned i = 0; i < c.shm_count; ++i)
            if (c.shm_formats[i] == b.format)
                return true;
        return false;
    case capture_buffer_kind::dmabuf:
        if (b.planes != 1 || (b.modifier != k_mod_linear && b.modifier != k_mod_invalid))
            return false;
        for (unsigned i = 0; i < c.dmabuf_count; ++i)
            if (c.dmabuf_formats[i] == static_cast<lx::fourcc>(b.format))
                return true;
        return false;
    case capture_buffer_kind::none:
    default:
        return false;
    }
}

capture_frame_error capture_frame_attach(capture_frame_requests& f) {
    if (f.captured)
        return capture_frame_error::already_captured;
    f.buffer = true;
    return capture_frame_error::none;
}

capture_frame_error capture_frame_damage(capture_frame_requests& f, int x, int y, int w, int h) {
    // The XML lists the conditions in this order; already_captured is about the request
    // itself, so it wins over a malformed rect sent after capture.
    if (f.captured)
        return capture_frame_error::already_captured;
    if (x < 0 || y < 0 || w <= 0 || h <= 0)
        return capture_frame_error::invalid_buffer_damage;
    f.damage.add({x, y, w, h});
    return capture_frame_error::none;
}

capture_frame_error capture_frame_capture(capture_frame_requests& f) {
    if (f.captured)
        return capture_frame_error::already_captured;
    if (!f.buffer)
        return capture_frame_error::no_buffer;
    f.captured = true;
    return capture_frame_error::none;
}

// ── sessions ─────────────────────────────────────────────────────────────────

unsigned capture_session_table::open(unsigned client, capture_source_kind kind) {
    if (count_ >= k_capture_sessions || count_of(client) >= k_capture_sessions_per_client)
        return 0;
    for (unsigned i = 0; i < k_capture_sessions; ++i) {
        capture_session& s = sessions_[i];
        if (s.used)
            continue;
        const unsigned gen = s.generation + 1u;
        s = {};
        s.used = true;
        s.generation = gen == 0 ? 1u : gen;
        s.client = client;
        s.kind = kind;
        ++count_;
        return i + 1;
    }
    return 0;
}

void capture_session_table::close(unsigned handle) {
    capture_session* s = get(handle);
    if (!s)
        return;
    const unsigned gen = s->generation;
    *s = {};
    s->generation = gen;
    --count_;
}

capture_session* capture_session_table::get(unsigned handle, unsigned generation) {
    capture_session* s = get(handle);
    return s && s->generation == generation ? s : nullptr;
}

unsigned capture_session_table::count_of(unsigned client) const {
    unsigned n = 0;
    for (const auto& s : sessions_)
        if (s.used && s.client == client)
            ++n;
    return n;
}

// ── policy ───────────────────────────────────────────────────────────────────

capture_action capture_decide(const capture_session& s, const capture_env& env) {
    if (s.stopped || env.source_gone)
        return capture_action::stop;
    if (env.locked) {
        // The lock holder's own output sessions see what the outputs show — only the lock
        // surfaces — once a frame built locked exists; before that, and for everyone else,
        // the curtain, then nothing until unlock. A window's content is never captured
        // while locked, not even by the locker (its window is behind the lock).
        const bool locker = s.kind == capture_source_kind::output && env.locker_client != 0 &&
                            s.client == env.locker_client && env.lock_scene_shown;
        if (!locker)
            return s.curtained ? capture_action::wait : capture_action::curtain;
    }
    if (env.held)
        return capture_action::wait;
    return capture_action::copy;
}

// ── damage ring ──────────────────────────────────────────────────────────────

unsigned capture_damage_ring::record(const lx::gfx::damage_region& damage) {
    ++seq_;
    if (seq_ == 0) {
        // 2^32 composites later: everything older than now is "everything".
        seq_ = 1;
        floor_ = 0;
    }
    ring_[seq_ % k_depth] = damage;
    return seq_;
}

bool capture_damage_ring::since(unsigned after, lx::gfx::damage_region& out) const {
    out.clear();
    // Before a reset (the content changed in a way no damage describes), from the future
    // (another ring), or beyond what the ring keeps: everything.
    if (after < floor_ || after > seq_ || seq_ - after > k_depth)
        return false;
    if (after == seq_)
        return true;
    for (unsigned s = after + 1; s <= seq_; ++s)
        out.add_region(ring_[s % k_depth]);
    return true;
}

void capture_damage_ring::reset() { floor_ = seq_ + 1; }

// ── cursor ───────────────────────────────────────────────────────────────────

lx::rect2i capture_cursor_rect(double x, double y, lx::point2i origin, double scale,
                               lx::buffer_transform transform, lx::size2i mode, unsigned img_w,
                               unsigned img_h, int hot_x, int hot_y) {
    // The cursor plane's placement (compositor_impl::prepare_cursor_plane): the hotspot's
    // pixel, turned with the output, minus the (turned) hotspot.
    int px = static_cast<int>(std::floor((x - origin.x) * scale));
    int py = static_cast<int>(std::floor((y - origin.y) * scale));
    if (transform != lx::buffer_transform::normal) {
        const bool swap = (static_cast<unsigned>(transform) & 1u) != 0;
        const int cw = swap ? mode.height : mode.width;
        const int ch = swap ? mode.width : mode.height;
        const lx::rect2i d = lx::gfx::transform_rect({px, py, 1, 1}, transform, cw, ch);
        px = d.x;
        py = d.y;
    }
    return {px - hot_x, py - hot_y, static_cast<int>(img_w), static_cast<int>(img_h)};
}

void capture_blend_argb(unsigned char* dst, unsigned dst_w, unsigned dst_h, unsigned dst_stride,
                        const std::uint32_t* src, unsigned src_w, unsigned src_h,
                        unsigned src_stride_px, int x, int y) {
    if (!dst || !src)
        return;
    const int x0 = x < 0 ? 0 : x;
    const int y0 = y < 0 ? 0 : y;
    const long long x1l = static_cast<long long>(x) + src_w;
    const long long y1l = static_cast<long long>(y) + src_h;
    const int x1 = x1l > dst_w ? static_cast<int>(dst_w) : static_cast<int>(x1l);
    const int y1 = y1l > dst_h ? static_cast<int>(dst_h) : static_cast<int>(y1l);
    if (x1 <= x0 || y1 <= y0)
        return;
    for (int row = y0; row < y1; ++row) {
        const std::uint32_t* s =
            src + static_cast<std::size_t>(row - y) * src_stride_px + static_cast<unsigned>(x0 - x);
        unsigned char* d = dst + static_cast<std::size_t>(row) * dst_stride +
                           static_cast<std::size_t>(x0) * 4u;
        for (int col = x0; col < x1; ++col, ++s, d += 4) {
            const std::uint32_t p = *s;
            const unsigned a = p >> 24;
            if (a == 0)
                continue;
            const unsigned sr = (p >> 16) & 0xFFu;
            const unsigned sg = (p >> 8) & 0xFFu;
            const unsigned sb = p & 0xFFu;
            if (a == 255) {
                d[0] = static_cast<unsigned char>(sb);
                d[1] = static_cast<unsigned char>(sg);
                d[2] = static_cast<unsigned char>(sr);
                d[3] = 0xFF;
                continue;
            }
            // Premultiplied over: dst = src + dst × (1 − a), rounded (x/255 ≈ (x+128)·257>>16).
            const unsigned ia = 255u - a;
            const auto mul = [](unsigned c, unsigned f) {
                const unsigned t = c * f + 128u;
                return (t + (t >> 8)) >> 8;
            };
            d[0] = static_cast<unsigned char>(sb + mul(d[0], ia));
            d[1] = static_cast<unsigned char>(sg + mul(d[1], ia));
            d[2] = static_cast<unsigned char>(sr + mul(d[2], ia));
            d[3] = static_cast<unsigned char>(a + mul(d[3], ia));
        }
    }
}

// ── wlr-screencopy ───────────────────────────────────────────────────────────

bool screencopy_seq_table::get(unsigned client, lx::output_id output, unsigned& seq,
                               capture_cursor_memo& cursor) const {
    for (const auto& e : entries_)
        if (e.live && e.client == client && e.output == output) {
            seq = e.seq;
            cursor = e.cursor;
            return true;
        }
    return false;
}

void screencopy_seq_table::set(unsigned client, lx::output_id output, unsigned seq,
                               const capture_cursor_memo& cursor) {
    entry* slot = nullptr;
    for (auto& e : entries_)
        if (e.live && e.client == client && e.output == output)
            slot = &e;
    for (unsigned i = 0; !slot && i < k_entries; ++i)
        if (!entries_[i].live)
            slot = &entries_[i];
    if (!slot) {
        slot = &entries_[0];
        for (auto& e : entries_)
            if (e.used < slot->used)
                slot = &e;
    }
    slot->live = true;
    slot->client = client;
    slot->output = output;
    slot->seq = seq;
    slot->cursor = cursor;
    slot->used = ++clock_;
}

void screencopy_seq_table::forget_client(unsigned client) {
    for (auto& e : entries_)
        if (e.live && e.client == client)
            e = {};
}

} // namespace lx::compositor
