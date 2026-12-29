module;

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

// The render half of screen capture (design-app-compat-capture D.4, D.10): jobs UI → render,
// completions render → UI, and the render thread's execution of them on whichever backend
// composites. Wayland-free: client shm memory is reached through `capture_shm_guards` (the
// libwayland access calls are hooks, like `shm_direct_uploads`), client dma-bufs as dup'd
// plane fds.
//
// Where frames come from (CC1, CC2):
//   - an output session copies the frame the output just composited — on GL one
//     glBlitFramebuffer per damage rect into the client's dma-buf, or for shm a blit into
//     a LINEAR GBM buffer that a worker thread maps and copies once the blit's fence has
//     signalled (the map is where SVGA3D spends ~12 ms; render never waits; without a
//     worker or GBM, a pixel-pack buffer read copied out by a second render job); on the CPU path the frame's draws are composited straight
//     into the client's shm; Vulkan copies its target into the client's dma-buf on the GPU
//     (rows placed at the client's stride; a pointer it must paint is blended into the
//     mapped buffer by a worker) or reads it back into shm through the session's
//     persistent mapped buffer. A session that needs a frame with
//     nothing new composited (its first, a pointer move with paint_cursors) copies the
//     newest composited frame, which stays intact in its scanout slot until the next
//     composite of the output;
//   - a toplevel session composites its capture view (the window's tree, projected into
//     the buffer) into the client buffer, or an offscreen buffer read back for shm — on
//     Vulkan into the session's persistent capture target, then read back or copied as an
//     output's frame is.
// Damage (CC3): per output, a ring of the damage of its last composites; a session copies
// everything since the composite it last copied, plus the client's damage. A job waits until
// its output composites something new — a capture request starts no clock (CC10).
//
// Bounded: one job per session in flight (the protocol has one frame per session), fixed
// tables, no allocation per frame (a session's staging is sized once).

export module lx.compositor:capture_engine;

import std;

import lx.foundation;
import lx.gfx;
import lx.scene;
import :capture;

import lx.trace;

export namespace lx::compositor {

/// The software pointer's texture (cursor_manager's `k_cursor_texture_id`): left out of a
/// re-composite for a session that must not show the pointer.
inline constexpr unsigned k_capture_hidden_texture = 0x7FFF'FF00u;
/// The pointer image painted onto GL dma-buf copies (registered by the capture engine).
inline constexpr unsigned k_capture_cursor_texture = 0x7FFF'FF01u;

// ── client shm under a guard ─────────────────────────────────────────────────

/// Client shm buffers the render thread writes captured pixels into. The entry holds an
/// external wl_shm_pool reference (the mapping stays where it is), and its lock makes the
/// buffer's destruction wait for a copy in progress: once `cancel` returns, render will not
/// touch the memory again (the client may reuse it for another buffer). Handles are index +
/// 1; 0 is none. UI affinity except `write`.
class capture_shm_guards {
public:
    static constexpr unsigned k_max = 128;
    struct hooks {
        void (*begin_access)(void* shm_buffer) = nullptr;
        void (*end_access)(void* shm_buffer) = nullptr;
        void (*unref_pool)(void* shm_pool) = nullptr;
    };
    void bind(hooks h) { hooks_ = h; }
    /// 0 when full.
    [[nodiscard]] unsigned add(void* shm_buffer, void* shm_pool, unsigned char* pixels,
                               unsigned stride, unsigned width, unsigned height, bool opaque);
    /// The buffer is going (or its frame is): render will not write it after this returns.
    void cancel(unsigned handle);
    /// The job is over: the pool reference goes.
    void release(unsigned handle);
    /// Render. Calls `fn(pixels, stride, width, height, opaque)` with the memory guarded; false
    /// when the entry was cancelled (nothing was written).
    template <class Fn>
    bool write(unsigned handle, Fn&& fn) {
        if (handle == 0 || handle > k_max)
            return false;
        entry& e = entries_[handle - 1];
        std::lock_guard lock{e.mutex};
        if (!e.used || e.cancelled || !e.pixels)
            return false;
        if (hooks_.begin_access)
            hooks_.begin_access(e.shm);
        fn(e.pixels, e.stride, e.width, e.height, e.opaque);
        if (hooks_.end_access)
            hooks_.end_access(e.shm);
        return true;
    }
    [[nodiscard]] unsigned in_use() const { return used_; }

private:
    struct entry {
        std::mutex mutex{};
        void* shm = nullptr;
        void* pool = nullptr;
        unsigned char* pixels = nullptr;
        unsigned stride = 0;
        unsigned width = 0;
        unsigned height = 0;
        bool opaque = false;
        bool cancelled = false;
        bool used = false;
    };
    entry entries_[k_max]{};
    unsigned used_ = 0;
    hooks hooks_{};
};

// ── jobs and completions ─────────────────────────────────────────────────────

enum class capture_job_kind : unsigned char {
    /// Copy an output's composited frame.
    output,
    /// Composite a window's capture view.
    toplevel,
    /// The black lock curtain.
    curtain,
    /// The pixel-pack read of a shm frame has landed: copy it out and complete.
    finish,
    /// A dma-buf the render side imported is gone.
    forget_buffer,
    /// A session is gone: its render state (offscreen buffer, staging) goes.
    forget_session,
};

struct capture_target {
    bool dmabuf = false;
    unsigned width = 0;
    unsigned height = 0;
    /// dma-buf: never-reused key of the wl_buffer (its import is cached by it), plane 0 (the
    /// fd is the job's: render closes it), the fourcc and modifier.
    unsigned buffer_key = 0;
    int fd = -1;
    unsigned offset = 0;
    unsigned stride = 0;
    lx::fourcc format = 0;
    unsigned long long modifier = 0;
    /// shm: the guard entry.
    unsigned shm = 0;
};

struct capture_job {
    capture_job_kind kind = capture_job_kind::output;
    unsigned session = 0;
    unsigned generation = 0;
    /// The frame (per session, increasing): completions name it.
    unsigned serial = 0;
    unsigned output_slot = 0;
    /// toplevel: the scene view of the window's capture view, the frame it published, and
    /// its projection (where the pointer lands for paint_cursors).
    unsigned view = 0;
    unsigned view_frame = 0;
    lx::point2i view_origin{};
    double view_scale = 1.0;
    /// Copy everything, now (the session's first frame, new constraints, resume, unlock).
    bool full = false;
    /// output: the part of the source copied, to the buffer's origin (a wlr-screencopy
    /// region; source pixels). Empty: the whole source.
    lx::rect2i crop{};
    bool paint_cursors = false;
    /// The damage-ring seq the session last copied (0: never).
    unsigned since_seq = 0;
    /// The lock holder's session while locked: only frames from `min_frame` on.
    bool has_min_frame = false;
    unsigned min_frame = 0;
    /// `capture_channel::lock_epoch` when issued: a content job issued before a lock request
    /// is cancelled rather than run after it.
    unsigned lock_epoch = 0;
    capture_target target{};
    /// The client's damage_buffer (buffer pixels).
    lx::gfx::damage_region client_damage{};
    /// What the previous frame of this session painted of the pointer.
    capture_cursor_memo cursor{};
};

enum class capture_result : unsigned char {
    /// Copied: send the frame events and ready.
    ready,
    /// Copied by the GPU: ready once `fence_fd` signals.
    fence,
    /// A shm read is on its way: once `fence_fd` signals, post a `finish` job.
    readback,
    failed,
    /// Not run (the lock epoch moved on, or the session went): decide again.
    cancelled,
};

struct capture_completion {
    unsigned session = 0;
    unsigned generation = 0;
    unsigned serial = 0;
    capture_result result = capture_result::failed;
    capture_failure reason = capture_failure::unknown;
    /// Owned by the completion (the UI side closes it or hands it to the poller).
    int fence_fd = -1;
    /// What changed since the session's last ready (buffer pixels).
    lx::gfx::damage_region damage{};
    /// The damage-ring seq of the copied frame (output sessions).
    unsigned seq = 0;
    /// The scene frame copied, and when it was composited (CLOCK_MONOTONIC ns).
    unsigned frame = 0;
    unsigned long long time_ns = 0;
    /// The copy-out of a shm read (`finish`): the frame's facts came with its `readback`.
    bool finished_read = false;
    /// The job's lock epoch: UI decides again a content frame copied in an epoch the lock has
    /// moved past (it would show what the lock hides).
    unsigned lock_epoch = 0;
    /// The job's shm guard entry (0: none): released by UI once the completion is final —
    /// render no longer holds the handle then.
    unsigned shm = 0;
    /// What this frame painted of the pointer (the next job's `cursor`).
    capture_cursor_memo cursor{};
};

/// UI ↔ render. Fixed queues under one lock; a full queue keeps a job on the UI side until
/// the next tick (never dropped).
class capture_channel {
public:
    static constexpr unsigned k_jobs = 128;
    static constexpr unsigned k_completions = 128;

    /// UI. False when full (the caller retries later).
    [[nodiscard]] bool post(const capture_job& job);
    /// Render. Moves the posted jobs into `out` (up to `cap`); their count.
    unsigned take(capture_job* out, unsigned cap);
    /// Render. False when full: the completion is kept by the caller and pushed again.
    [[nodiscard]] bool complete(const capture_completion& c);
    /// UI. Moves the completions into `out` (up to `cap`); their count.
    unsigned drain(capture_completion* out, unsigned cap);
    [[nodiscard]] bool has_completions() const {
        return completions_ready_.load(std::memory_order_acquire);
    }
    /// UI writes at a lock request; render reads before running a content job.
    std::atomic<unsigned> lock_epoch{0};
    /// UI: sessions exist (render records composite damage only then).
    std::atomic<unsigned> sessions{0};

private:
    std::mutex mutex_{};
    capture_job jobs_[k_jobs]{};
    unsigned job_count_ = 0;
    capture_completion completions_[k_completions]{};
    unsigned completion_count_ = 0;
    std::atomic<bool> completions_ready_{false};
};

// ── what the compositor tells the wire ───────────────────────────────────────

enum class capture_backend : unsigned char { none, gl, cpu, vulkan };

/// One output as capture sees it (refreshed by the compositor before every capture tick and
/// whenever outputs change). UI affinity.
struct capture_output_info {
    bool live = false;
    lx::output_id id{};
    /// The scanout in pixels, and the projection (cursor placement, window scale).
    lx::size2i mode{};
    double scale = 1.0;
    lx::point2i origin{};
    lx::buffer_transform transform = lx::buffer_transform::normal;
    /// Its display is stopped: the VT is away, or it is powered off (CC8).
    bool held = false;
    /// The first frame built with the scene locked (valid while locked), and whether it has
    /// been published (CC7: the lock holder's sessions see frames from it on).
    unsigned lock_frame = 0;
    bool lock_shown = false;
};

/// The compositor's side of capture, owned by it and pointed at by the protocol context.
/// UI affinity (the channel and guards are shared with render by design).
struct capture_host {
    capture_backend backend = capture_backend::none;
    /// dma-buf targets (GL with ES 3.0), and the device clients allocate them on.
    bool dmabuf = false;
    unsigned long long dmabuf_device = 0;
    capture_output_info outputs[16]{};
    /// The VT is away: no content can change anywhere (window sessions hold).
    bool paused = false;
    capture_channel* channel = nullptr;
    capture_shm_guards* guards = nullptr;
    /// Toplevel sessions publish capture views of the scene.
    scene::scene_graph* scene = nullptr;
    /// The frame a capture tick builds (its capture views carry it).
    unsigned frame = 0;
    void* user = nullptr;
    /// Render has jobs.
    void (*wake_render)(void* user) = nullptr;
    /// Outputs whose clock must run (a capture view needs a tick).
    void (*request_frame)(void* user, std::uint32_t mask) = nullptr;
    /// When a frame of output `slot` composited at `composited_ns` reaches the screen (the
    /// frame clock's prediction); 0: unknown.
    unsigned long long (*predict)(void* user, unsigned slot, unsigned long long composited_ns) =
        nullptr;
};

// ── the render side ──────────────────────────────────────────────────────────

/// The pointer as one output (or capture view) shows it, for paint_cursors.
struct capture_cursor {
    /// Premultiplied ARGB, `stride_px` words per row; null: no pointer image.
    const std::uint32_t* pixels = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned stride_px = 0;
    /// Where it lands in the source's pixels.
    lx::rect2i rect{};
    bool visible = false;
    /// Drawn by the scene (the software cursor): it is in the composited frame already.
    bool in_frame = false;
    /// Changes with the image (re-uploaded for GL when it does).
    unsigned generation = 0;
};

/// Draws a frame's UI stream (ADR-010 §4.11: server-side frames' fills and title glyphs) in a
/// re-composite, in place of compositing its blits. Set by the render thread for a frame with
/// primitives on a path with a primitive renderer; `blits` are then the frame's draws in draw
/// order — what the stream's `surface` refs index — as the capture adjusted them (the pointer
/// hidden, moved by `-offset`, the crop, which the stream's primitives move by too).
struct capture_paint {
    void* user = nullptr;
    bool (*cpu)(void* user, const lx::gfx::pixel_surface& dst, lx::color clear,
                const lx::gfx::blit_command* blits, unsigned count, lx::point2i offset,
                const lx::gfx::damage_region& region) = nullptr;
    bool (*gl)(void* user, unsigned framebuffer, unsigned width, unsigned height,
               lx::color clear, const lx::gfx::blit_command* blits, unsigned count,
               lx::point2i offset, const lx::gfx::damage_region& region) = nullptr;
};

/// One composited frame of an output, as the render thread hands it to capture.
struct capture_frame_source {
    unsigned frame = 0;
    unsigned long long time_ns = 0;
    lx::size2i size{};
    /// GL: the scanout framebuffer holding the frame (0: none).
    unsigned gl_framebuffer = 0;
    /// The frame's draws (CPU always; GL when available — needed to leave the software
    /// pointer out). Null: not available.
    const lx::gfx::blit_command* blits = nullptr;
    unsigned blit_count = 0;
    lx::color clear = lx::color::rgb(0.f, 0.f, 0.f);
    /// Vulkan: the target holding the frame.
    lx::gfx::render_target* vk_target = nullptr;
    capture_cursor cursor{};
    /// The frame's stream, when it has primitives: what re-composites draw instead of `blits`.
    capture_paint paint{};
};

/// A window capture waiting for its view (`capture_renderer::toplevel_jobs`).
struct capture_toplevel_job {
    unsigned view = 0;
    unsigned frame = 0;
    bool paint_cursors = false;
    lx::point2i origin{};
    double scale = 1.0;
    lx::size2i size{};
};

/// Render affinity. Executes capture jobs on the active backend.
class capture_renderer {
public:
    capture_renderer() = default;
    capture_renderer(const capture_renderer&) = delete;
    capture_renderer& operator=(const capture_renderer&) = delete;

    /// Exactly one backend: GL (with its EGL device for the capture objects), CPU, or Vulkan.
    void bind_gl(lx::gfx::gl_compositor* gl, lx::gfx::egl_device* egl) {
        gl_ = gl;
        egl_ = egl;
    }
    void bind_cpu(lx::gfx::cpu_compositor* cpu) { cpu_ = cpu; }
    void bind_vulkan(lx::gfx::vulkan_compositor* vk) { vk_ = vk; }
    void bind_guards(capture_shm_guards* guards) { guards_ = guards; }
    /// GL: where shm read-backs run — a thread that may block (the compositor's worker): the
    /// render thread only blits into a mappable buffer and fences it. `post` queues
    /// `fn(arg)` there (false: it could not, and the read runs on render); `notify` tells UI
    /// that completions are waiting (thread-safe). Without it reads go through pixel-pack
    /// buffers on render.
    void bind_worker(bool (*post)(void (*fn)(void*), void* arg), void (*notify)(void* user),
                     void* user) {
        post_ = post;
        notify_ = notify;
        notify_user_ = user;
    }
    /// GL: brings up the capture objects (on the render thread, the context current). False
    /// when they cannot exist (no ES 3.0): GL sessions then fail.
    bool ensure_gl();

    /// Takes UI's jobs: forgets apply at once, finishes run now, the rest wait for their
    /// source. Completions go to `out`.
    void take(capture_channel& in);

    /// Output `slot` composited a frame with `damage` (output pixels): recorded, and every
    /// job of that output runs on it.
    void output_composited(unsigned slot, const lx::gfx::damage_region& damage,
                           const capture_frame_source& src, capture_channel& out);
    /// Output `slot` has jobs that run without a new composite (a first frame, a pointer
    /// moved for paint_cursors, a curtain): the caller then calls `output_front` with the
    /// newest composited frame. `cursor` is where the pointer is now on that output.
    [[nodiscard]] bool wants_front(unsigned slot, const capture_cursor& cursor) const;
    void output_front(unsigned slot, const capture_frame_source& src, capture_channel& out);
    /// The output's targets went (mode change, retire, resume): no newest frame until it
    /// composites again, and older damage means everything.
    void output_reset(unsigned slot);
    /// Curtains run now (no source needed).
    void run_curtains(capture_channel& out);
    /// Toplevel jobs waiting, for the caller to acquire their views.
    [[nodiscard]] unsigned toplevel_jobs(capture_toplevel_job* out, unsigned cap) const;
    /// The capture view `view` (acquired by the caller) as `src`: its jobs run on it with the
    /// view's own damage (`damage`, since its previous publish).
    void toplevel_composited(unsigned view, const lx::gfx::damage_region& damage,
                             const capture_frame_source& src, capture_channel& out);
    /// Completions the queue could not take yet, pushed again.
    void flush(capture_channel& out);
    [[nodiscard]] bool has_pending() const { return pending_count_ > 0 || overflow_count_ > 0; }
    /// GL: a fence (sync_file) after this tick's capture composites that sampled client
    /// textures, or -1 when none did, `wanted` is false, or the driver exports none;
    /// Vulkan: the newest capture composite's out fence (nothing was sampled when -1). The
    /// caller owns it; it is what explicit-sync release points must follow besides the
    /// output composites (the GPU completes work in order, so it covers both). Clears the
    /// mark either way.
    [[nodiscard]] int take_sample_fence(bool wanted);
    /// The newest capture-view frame composited (window captures; -1: none yet) — the
    /// buffer lifecycle's low-water mark may advance to it.
    [[nodiscard]] long long view_frame_done() const { return view_frame_done_; }

private:
    struct session_state {
        capture_renderer* owner = nullptr;
        unsigned generation = 0;
        /// A worker read of this session is in flight: its state and GL objects are the
        /// worker's until it clears this (render then neither runs a job of the session nor
        /// frees its objects). Forgotten while busy: freed once it is not (`doomed`).
        std::atomic<bool> busy{false};
        bool doomed = false;
        /// The worker read: the buffer object, its size, the completion it delivers and the
        /// channel it goes to, the fence it waits for first.
        void* read_bo = nullptr;
        unsigned read_bo_w = 0;
        unsigned read_bo_h = 0;
        int read_fence = -1;
        capture_completion read_done{};
        capture_channel* read_out = nullptr;
        /// shm read in flight: the region it covers (source pixels; the source's size, and the
        /// crop's origin it lands less), the cursor to blend once it lands.
        lx::gfx::damage_region read_region{};
        unsigned read_src_w = 0;
        unsigned read_src_h = 0;
        int read_dx = 0;
        int read_dy = 0;
        std::vector<std::uint32_t> cursor_copy{};
        lx::rect2i read_cursor_rect{};
        unsigned read_cursor_w = 0;
        unsigned read_cursor_h = 0;
        bool read_cursor = false;
        /// Vulkan: the read-back slot of `vulkan_compositor` the worker waits on.
        unsigned vk_slot = 0;
        /// Vulkan: this session's window-capture target (`capture_view_target`, kept while
        /// the buffer's size fits) — the window's view is composited into it, then read
        /// back (shm) or copied (dma-buf) as an output's frame is.
        lx::gfx::render_target vk_view{};
        /// A dma-buf copy whose pointer is blended once it lands: the client's fd (dup'd)
        /// to map, its plane offset and stride, with `read_region` as the copy's rects and
        /// `read_bo_w`/`read_bo_h` the buffer's size.
        int read_dmabuf_fd = -1;
        unsigned read_dmabuf_offset = 0;
        unsigned read_dmabuf_stride = 0;
    };
    void complete(capture_channel& out, const capture_completion& c);
    /// GL shm: hands a read of `owner`'s offscreen buffer object to the worker (or runs it
    /// here). `c` is the completion to deliver once the pixels are in the client's buffer.
    void read_on_worker(session_state& st, const capture_job& job, capture_completion c,
                        unsigned w, unsigned h, const lx::gfx::damage_region& rects,
                        const capture_cursor* cursor, lx::rect2i cursor_at, capture_channel& out);
    static void worker_read(void* arg);
    /// Vulkan shm: waits for the slot's copy and writes the client's rows (a worker, or
    /// render when there is none).
    static void worker_read_vk(void* arg);
    /// Vulkan dma-buf with a pointer to paint: waits for the slot's copy, then blends the
    /// pointer into the mapped buffer (the GPU copy cannot draw it).
    static void worker_read_vk_dmabuf(void* arg);
    /// The pointer as a blit to append to a Vulkan window composite (uploaded once per
    /// image, as `paint_cursor_gl`). False when there is nothing to draw.
    [[nodiscard]] bool cursor_blit_vk(const capture_cursor& cursor, lx::size2i size,
                                      lx::gfx::blit_command& out);
    /// Frees what forgotten sessions left while a worker read was in flight.
    void reap();
    /// Resets a session's state (not while busy).
    static void reset(session_state& st, unsigned generation);
    void fail(capture_channel& out, const capture_job& job, capture_failure reason);
    void close_job(capture_job& job);
    [[nodiscard]] session_state& state(const capture_job& job);
    /// Runs output job `job` on `src` with the damage of ring `slot` since its seq. False when
    /// it waits on (a crop nothing changed in).
    bool run_output(capture_job& job, const capture_frame_source& src, bool composited_now,
                    capture_channel& out);
    void run_finish(const capture_job& job, capture_channel& out);
    /// The pointer (if any) for job `job` onto a GL framebuffer / client rows.
    bool paint_cursor_gl(unsigned framebuffer, lx::size2i size, const capture_cursor& cursor);
    /// A re-composite of `src` (its draws as `blits`, moved by `-offset`): through its stream
    /// when it has one (`capture_paint`), else the draws composited as blits.
    bool recomposite_cpu(const capture_frame_source& src, const lx::gfx::pixel_surface& dst,
                         lx::color clear, const lx::gfx::blit_command* blits, lx::point2i offset,
                         const lx::gfx::damage_region& region);
    bool recomposite_gl(const capture_frame_source& src, unsigned framebuffer, unsigned width,
                        unsigned height, lx::color clear, const lx::gfx::blit_command* blits,
                        lx::point2i offset, const lx::gfx::damage_region& region);
    void remove_pending(unsigned index);
    /// Removes a job that will not run, telling UI (its guard is let go).
    void drop_pending(unsigned index, capture_channel& out);

    lx::gfx::gl_compositor* gl_ = nullptr;
    lx::gfx::egl_device* egl_ = nullptr;
    lx::gfx::cpu_compositor* cpu_ = nullptr;
    lx::gfx::vulkan_compositor* vk_ = nullptr;
    capture_shm_guards* guards_ = nullptr;
    bool (*post_)(void (*fn)(void*), void* arg) = nullptr;
    void (*notify_)(void* user) = nullptr;
    void* notify_user_ = nullptr;
    lx::gfx::gl_capture gl_capture_{};
    bool gl_tried_ = false;
    unsigned cursor_uploaded_gen_ = 0;
    /// Vulkan: the out fence of the newest capture composite that sampled client
    /// textures, to hand over as the release fence (`take_sample_fence`); -1: none.
    int sample_fence_vk_ = -1;

    capture_damage_ring rings_[16]{};
    capture_job pending_[capture_channel::k_jobs]{};
    unsigned pending_count_ = 0;
    capture_completion overflow_[capture_channel::k_completions]{};
    unsigned overflow_count_ = 0;
    session_state sessions_[k_capture_sessions]{};
    /// A capture composite sampled client textures since `take_sample_fence`.
    bool sampled_textures_ = false;
    long long view_frame_done_ = -1;
};

} // namespace lx::compositor

namespace {

constexpr lx::trace::category log_capture{"compositor.capture"};

} // namespace

namespace lx::compositor {

namespace {

void close_fd(int& fd) {
    if (fd >= 0)
        ::close(fd);
    fd = -1;
}

/// The rects of `r` (full: the whole `size`) clipped to `size`.
lx::gfx::damage_region clipped(const lx::gfx::damage_region& r, lx::size2i size) {
    lx::gfx::damage_region out = r;
    out.clip({0, 0, size.width, size.height});
    return out;
}

lx::rect2i intersect(lx::rect2i a, lx::rect2i b) {
    const int x0 = a.x > b.x ? a.x : b.x;
    const int y0 = a.y > b.y ? a.y : b.y;
    const long long ax1 = static_cast<long long>(a.x) + a.width;
    const long long bx1 = static_cast<long long>(b.x) + b.width;
    const long long ay1 = static_cast<long long>(a.y) + a.height;
    const long long by1 = static_cast<long long>(b.y) + b.height;
    const long long x1 = ax1 < bx1 ? ax1 : bx1;
    const long long y1 = ay1 < by1 ? ay1 : by1;
    if (x1 <= x0 || y1 <= y0)
        return {};
    return {x0, y0, static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
}

/// The job's buffer fits the source as it is now: its size, or its crop's inside it.
bool fits_source(const capture_job& job, lx::size2i size) {
    if (job.crop.width > 0 && job.crop.height > 0)
        return job.crop.x >= 0 && job.crop.y >= 0 &&
               job.crop.x + job.crop.width <= size.width &&
               job.crop.y + job.crop.height <= size.height &&
               job.target.width == static_cast<unsigned>(job.crop.width) &&
               job.target.height == static_cast<unsigned>(job.crop.height);
    return job.target.width == static_cast<unsigned>(size.width) &&
           job.target.height == static_cast<unsigned>(size.height);
}

bool same_rect(lx::rect2i a, lx::rect2i b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

/// The pointer as shown now differs from what the session's last frame painted.
bool cursor_moved(const capture_cursor_memo& memo, const capture_cursor& now) {
    const bool shown = now.visible && now.pixels;
    if (!memo.known)
        return shown;
    return shown != memo.painted ||
           (shown && (!same_rect(now.rect, memo.rect) || now.generation != memo.generation));
}

/// Fills BGRA rows with opaque black (the curtain).
void fill_black(unsigned char* pixels, unsigned stride, unsigned width, unsigned height) {
    for (unsigned y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<std::uint32_t*>(pixels + static_cast<std::size_t>(y) * stride);
        for (unsigned x = 0; x < width; ++x)
            row[x] = 0xFF000000u;
    }
}

} // namespace

// ── shm guards ───────────────────────────────────────────────────────────────

unsigned capture_shm_guards::add(void* shm_buffer, void* shm_pool, unsigned char* pixels,
                                 unsigned stride, unsigned width, unsigned height, bool opaque) {
    for (unsigned i = 0; i < k_max; ++i) {
        entry& e = entries_[i];
        if (e.used)
            continue;
        std::lock_guard lock{e.mutex};
        e.shm = shm_buffer;
        e.pool = shm_pool;
        e.pixels = pixels;
        e.stride = stride;
        e.width = width;
        e.height = height;
        e.opaque = opaque;
        e.cancelled = false;
        e.used = true;
        ++used_;
        return i + 1;
    }
    return 0;
}

void capture_shm_guards::cancel(unsigned handle) {
    if (handle == 0 || handle > k_max)
        return;
    entry& e = entries_[handle - 1];
    std::lock_guard lock{e.mutex};
    e.cancelled = true;
    e.shm = nullptr;
    e.pixels = nullptr;
}

void capture_shm_guards::release(unsigned handle) {
    if (handle == 0 || handle > k_max)
        return;
    entry& e = entries_[handle - 1];
    void* pool = nullptr;
    {
        std::lock_guard lock{e.mutex};
        if (!e.used)
            return;
        pool = e.pool;
        e.used = false;
        e.shm = e.pool = nullptr;
        e.pixels = nullptr;
        e.cancelled = false;
    }
    --used_;
    if (pool && hooks_.unref_pool)
        hooks_.unref_pool(pool);
}

// ── channel ──────────────────────────────────────────────────────────────────

bool capture_channel::post(const capture_job& job) {
    std::lock_guard lock{mutex_};
    if (job_count_ >= k_jobs)
        return false;
    jobs_[job_count_++] = job;
    return true;
}

unsigned capture_channel::take(capture_job* out, unsigned cap) {
    std::lock_guard lock{mutex_};
    const unsigned n = job_count_ < cap ? job_count_ : cap;
    for (unsigned i = 0; i < n; ++i)
        out[i] = jobs_[i];
    for (unsigned i = n; i < job_count_; ++i)
        jobs_[i - n] = jobs_[i];
    job_count_ -= n;
    return n;
}

bool capture_channel::complete(const capture_completion& c) {
    std::lock_guard lock{mutex_};
    if (completion_count_ >= k_completions)
        return false;
    completions_[completion_count_++] = c;
    completions_ready_.store(true, std::memory_order_release);
    return true;
}

unsigned capture_channel::drain(capture_completion* out, unsigned cap) {
    std::lock_guard lock{mutex_};
    const unsigned n = completion_count_ < cap ? completion_count_ : cap;
    for (unsigned i = 0; i < n; ++i)
        out[i] = completions_[i];
    for (unsigned i = n; i < completion_count_; ++i)
        completions_[i - n] = completions_[i];
    completion_count_ -= n;
    completions_ready_.store(completion_count_ > 0, std::memory_order_release);
    return n;
}

// ── renderer ─────────────────────────────────────────────────────────────────

bool capture_renderer::ensure_gl() {
    if (gl_capture_.ready())
        return true;
    if (gl_tried_ || !gl_ || !egl_)
        return false;
    gl_tried_ = true;
    if (auto ok = gl_capture_.initialize(*egl_); !ok) {
        log_capture.error(ok.get_error());
        return false;
    }
    return true;
}

void capture_renderer::reset(session_state& st, unsigned generation) {
    st.generation = generation;
    st.doomed = false;
    st.read_bo = nullptr;
    st.read_bo_w = st.read_bo_h = 0;
    st.read_fence = -1;
    st.read_done = {};
    st.read_out = nullptr;
    st.read_region.clear();
    st.read_src_w = st.read_src_h = 0;
    st.read_dx = st.read_dy = 0;
    st.read_cursor = false;
    st.vk_view = {};
    close_fd(st.read_dmabuf_fd);
    st.read_dmabuf_offset = st.read_dmabuf_stride = 0;
}

capture_renderer::session_state& capture_renderer::state(const capture_job& job) {
    session_state& s = sessions_[(job.session - 1) % k_capture_sessions];
    s.owner = this;
    // Never while a worker read of the slot is in flight (callers wait for it first).
    if (s.generation != job.generation && !s.busy.load(std::memory_order_acquire)) {
        if (vk_ && s.vk_view.valid())
            // Its last composite's copy (the two are always submitted in that order): the
            // target is GPU-idle once it has landed.
            vk_->read_back_free(static_cast<unsigned>(&s - sessions_));
        reset(s, job.generation);
    }
    return s;
}

void capture_renderer::reap() {
    for (unsigned i = 0; i < k_capture_sessions; ++i) {
        session_state& st = sessions_[i];
        if (st.doomed && !st.busy.load(std::memory_order_acquire)) {
            gl_capture_.forget_owner(i + 1);
            if (vk_)
                vk_->read_back_free(i);
            reset(st, st.generation);
        }
    }
}

void capture_renderer::worker_read(void* arg) {
    auto* st = static_cast<session_state*>(arg);
    capture_renderer* self = st->owner;
    if (st->read_fence >= 0) {
        // The blit's completion: waited for here, never on render.
        pollfd p{st->read_fence, POLLIN, 0};
        (void)::poll(&p, 1, 2000);
        close_fd(st->read_fence);
    }
    capture_completion c = st->read_done;
    bool ok = false;
    const bool written = self->guards_ && self->guards_->write(
        c.shm, [&](unsigned char* pixels, unsigned stride, unsigned w, unsigned h, bool opaque) {
            ok = lx::gfx::gl_capture::read_bo(st->read_bo, st->read_bo_w, st->read_bo_h,
                                              st->read_region, pixels, stride, 0, 0, w, h,
                                              opaque);
            if (ok && st->read_cursor)
                capture_blend_argb(pixels, w, h, stride, st->cursor_copy.data(),
                                   st->read_cursor_w, st->read_cursor_h, st->read_cursor_w,
                                   st->read_cursor_rect.x, st->read_cursor_rect.y);
        });
    if (!written || !ok) {
        c.result = capture_result::failed;
        c.reason = capture_failure::unknown;
    }
    // The queue holds a completion per job in flight; a full one (it cannot be) waits.
    for (int i = 0; i < 2000 && !st->read_out->complete(c); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    st->busy.store(false, std::memory_order_release);
    if (self->notify_)
        self->notify_(self->notify_user_);
}

void capture_renderer::worker_read_vk(void* arg) {
    auto* st = static_cast<session_state*>(arg);
    capture_renderer* self = st->owner;
    // The copy's completion: waited for here, never on render.
    const unsigned char* rows = self->vk_ ? self->vk_->read_back_wait(st->vk_slot, 2'000'000'000ull)
                                          : nullptr;
    capture_completion c = st->read_done;
    const bool written = rows && self->guards_ && self->guards_->write(
        c.shm, [&](unsigned char* pixels, unsigned stride, unsigned tw, unsigned th, bool) {
            const lx::gfx::damage_region& r = st->read_region;
            for (unsigned i = 0; i < r.count; ++i) {
                const lx::rect2i rc = intersect(
                    r.rects[i], {st->read_dx, st->read_dy, static_cast<int>(tw),
                                 static_cast<int>(th)});
                for (int y = rc.y; y < rc.y + rc.height; ++y) {
                    const unsigned char* sp =
                        rows + (static_cast<std::size_t>(y) * st->read_src_w +
                                static_cast<unsigned>(rc.x)) * 4u;
                    unsigned char* d = pixels + static_cast<std::size_t>(y - st->read_dy) * stride +
                                       static_cast<std::size_t>(rc.x - st->read_dx) * 4u;
                    // B, G, R as they are; the padding byte opaque (an output frame is).
                    for (int x = 0; x < rc.width; ++x) {
                        std::uint32_t px;
                        std::memcpy(&px, sp + static_cast<std::size_t>(x) * 4u, 4);
                        px |= 0xFF000000u;
                        std::memcpy(d + static_cast<std::size_t>(x) * 4u, &px, 4);
                    }
                }
            }
            if (st->read_cursor)
                capture_blend_argb(pixels, tw, th, stride, st->cursor_copy.data(),
                                   st->read_cursor_w, st->read_cursor_h, st->read_cursor_w,
                                   st->read_cursor_rect.x, st->read_cursor_rect.y);
        });
    if (!written) {
        c.result = capture_result::failed;
        c.reason = capture_failure::unknown;
    }
    for (int i = 0; i < 2000 && !st->read_out->complete(c); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    st->busy.store(false, std::memory_order_release);
    if (self->notify_)
        self->notify_(self->notify_user_);
}

void capture_renderer::worker_read_vk_dmabuf(void* arg) {
    auto* st = static_cast<session_state*>(arg);
    capture_renderer* self = st->owner;
    // The copy's completion: waited for here, never on render. The slot's fence, not
    // `read_back_wait`'s rows — the copy landed in the client's own dma-buf, a session
    // kind whose slot maps no host buffer (probing the rows reported every frame failed
    // after the copy had landed).
    const bool landed =
        self->vk_ && self->vk_->read_back_wait_fence(st->vk_slot, 2'000'000'000ull);
    capture_completion c = st->read_done;
    bool ok = landed;
    if (ok && st->read_dmabuf_fd >= 0 && st->read_cursor) {
        // The pointer the GPU copy cannot draw, blended into the client's own LINEAR
        // buffer — the one place capture writes a dma-buf from the CPU, and a small one.
        const off_t size = ::lseek(st->read_dmabuf_fd, 0, SEEK_END);
        void* map = size > 0 ? ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED,
                                      st->read_dmabuf_fd, 0)
                             : MAP_FAILED;
        if (map != MAP_FAILED) {
            auto* pixels = static_cast<unsigned char*>(map) + st->read_dmabuf_offset;
            capture_blend_argb(pixels, st->read_bo_w, st->read_bo_h, st->read_dmabuf_stride,
                               st->cursor_copy.data(), st->read_cursor_w, st->read_cursor_h,
                               st->read_cursor_w, st->read_cursor_rect.x, st->read_cursor_rect.y);
            ::munmap(map, size);
        } else {
            ok = false;
        }
    }
    close_fd(st->read_dmabuf_fd);
    if (!ok) {
        c.result = capture_result::failed;
        c.reason = capture_failure::unknown;
    }
    for (int i = 0; i < 2000 && !st->read_out->complete(c); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    st->busy.store(false, std::memory_order_release);
    if (self->notify_)
        self->notify_(self->notify_user_);
}

void capture_renderer::read_on_worker(session_state& st, const capture_job& job,
                                      capture_completion c, unsigned w, unsigned h,
                                      const lx::gfx::damage_region& rects,
                                      const capture_cursor* cursor, lx::rect2i cursor_at,
                                      capture_channel& out) {
    st.read_bo = gl_capture_.offscreen_bo(job.session);
    st.read_bo_w = w;
    st.read_bo_h = h;
    st.read_region = rects;
    st.read_cursor = cursor != nullptr;
    if (cursor) {
        const std::size_t px = static_cast<std::size_t>(cursor->width) * cursor->height;
        if (st.cursor_copy.size() < px)
            st.cursor_copy.resize(px);
        for (unsigned y = 0; y < cursor->height; ++y)
            std::memcpy(&st.cursor_copy[static_cast<std::size_t>(y) * cursor->width],
                        cursor->pixels + static_cast<std::size_t>(y) * cursor->stride_px,
                        cursor->width * 4u);
        st.read_cursor_rect = cursor_at;
        st.read_cursor_w = cursor->width;
        st.read_cursor_h = cursor->height;
    }
    c.result = capture_result::ready;
    c.fence_fd = -1;
    st.read_done = c;
    st.read_out = &out;
    st.read_fence = gl_capture_.fence();
    st.busy.store(true, std::memory_order_release);
    if (!post_ || !post_(&capture_renderer::worker_read, &st))
        worker_read(&st); // no worker: here (the map waits for the blit)
}

void capture_renderer::complete(capture_channel& out, const capture_completion& c) {
    if (overflow_count_ == 0 && out.complete(c))
        return;
    if (overflow_count_ < capture_channel::k_completions) {
        overflow_[overflow_count_++] = c;
        return;
    }
    // Cannot happen with one frame per session; never leak the fence.
    capture_completion lost = c;
    close_fd(lost.fence_fd);
    log_capture.warn("completion queue full: a capture frame is lost");
}

void capture_renderer::flush(capture_channel& out) {
    unsigned kept = 0;
    for (unsigned i = 0; i < overflow_count_; ++i)
        if (!out.complete(overflow_[i]))
            overflow_[kept++] = overflow_[i];
    overflow_count_ = kept;
}

int capture_renderer::take_sample_fence(bool wanted) {
    if (gl_) {
        if (!sampled_textures_)
            return -1;
        sampled_textures_ = false;
        return wanted ? gl_capture_.fence() : -1;
    }
    const int fd = sample_fence_vk_;
    sample_fence_vk_ = -1;
    if (!wanted) {
        // Nobody follows release points: the fence is consumed here. Returning the closed
        // number anyway handed a dead fd to the caller, which published it — the release
        // mailbox then held a number whose later close landed on whatever had reused it
        // (a fresh client's accepted socket: the Z7 portal flake's first domino).
        if (fd >= 0)
            ::close(fd);
        return -1;
    }
    return fd;
}

void capture_renderer::close_job(capture_job& job) {
    close_fd(job.target.fd);
}

void capture_renderer::fail(capture_channel& out, const capture_job& job, capture_failure reason) {
    capture_completion c{};
    c.session = job.session;
    c.generation = job.generation;
    c.serial = job.serial;
    c.shm = job.target.shm;
    c.lock_epoch = job.lock_epoch;
    c.result = capture_result::failed;
    c.reason = reason;
    complete(out, c);
}

void capture_renderer::drop_pending(unsigned index, capture_channel& out) {
    const capture_job& job = pending_[index];
    capture_completion c{};
    c.session = job.session;
    c.generation = job.generation;
    c.serial = job.serial;
    c.shm = job.target.shm;
    c.lock_epoch = job.lock_epoch;
    c.result = capture_result::cancelled;
    complete(out, c);
    remove_pending(index);
}

void capture_renderer::remove_pending(unsigned index) {
    close_job(pending_[index]);
    for (unsigned i = index + 1; i < pending_count_; ++i)
        pending_[i - 1] = pending_[i];
    --pending_count_;
}

void capture_renderer::take(capture_channel& in) {
    reap();
    capture_job jobs[capture_channel::k_jobs];
    const unsigned n = in.take(jobs, capture_channel::k_jobs);
    for (unsigned i = 0; i < n; ++i) {
        capture_job& job = jobs[i];
        switch (job.kind) {
        case capture_job_kind::forget_buffer:
            gl_capture_.forget_dmabuf(job.target.buffer_key);
            if (vk_) {
                // A Vulkan import's memory is the client's dma-buf kept alive by it: a job
                // still pending would copy into it after it is freed, so those go first
                // (their frames are gone on the UI side anyway).
                for (unsigned k = pending_count_; k-- > 0;)
                    if (pending_[k].target.dmabuf &&
                        pending_[k].target.buffer_key == job.target.buffer_key)
                        drop_pending(k, in);
                vk_->capture_dmabuf_forget(job.target.buffer_key);
            }
            break;
        case capture_job_kind::forget_session: {
            session_state& s = sessions_[(job.session - 1) % k_capture_sessions];
            if (s.busy.load(std::memory_order_acquire)) {
                s.doomed = true; // freed by `reap` once the worker let go
            } else {
                gl_capture_.forget_owner(job.session);
                if (vk_)
                    vk_->read_back_free((job.session - 1) % k_capture_sessions);
                reset(s, s.generation);
            }
            for (unsigned k = pending_count_; k-- > 0;)
                if (pending_[k].session == job.session)
                    drop_pending(k, in);
            break;
        }
        case capture_job_kind::finish:
            run_finish(job, in);
            break;
        default:
            // One frame per session: a newer job of the slot replaces whatever is left of an
            // older one (its frame is gone on the UI side).
            for (unsigned k = pending_count_; k-- > 0;)
                if (pending_[k].session == job.session)
                    drop_pending(k, in);
            if (pending_count_ < capture_channel::k_jobs) {
                pending_[pending_count_++] = job;
            } else {
                close_job(job);
                fail(in, job, capture_failure::unknown);
            }
            break;
        }
    }
}

bool capture_renderer::paint_cursor_gl(unsigned framebuffer, lx::size2i size,
                                       const capture_cursor& cursor) {
    if (!gl_ || !cursor.visible || cursor.in_frame || !cursor.pixels || cursor.width == 0)
        return false;
    if (cursor.generation != cursor_uploaded_gen_ || cursor_uploaded_gen_ == 0) {
        lx::result<void> up{};
        if (gl_->supports_client_upload()) {
            up = gl_->upload_client_region(k_capture_cursor_texture, cursor.width, cursor.height,
                                           {}, reinterpret_cast<const unsigned char*>(cursor.pixels),
                                           cursor.stride_px * 4u, false);
        } else {
            std::vector<unsigned char> rgba(static_cast<std::size_t>(cursor.width) * cursor.height * 4u);
            for (unsigned y = 0; y < cursor.height; ++y)
                for (unsigned x = 0; x < cursor.width; ++x) {
                    const std::uint32_t p = cursor.pixels[static_cast<std::size_t>(y) * cursor.stride_px + x];
                    unsigned char* d = &rgba[(static_cast<std::size_t>(y) * cursor.width + x) * 4u];
                    d[0] = static_cast<unsigned char>(p >> 16);
                    d[1] = static_cast<unsigned char>(p >> 8);
                    d[2] = static_cast<unsigned char>(p);
                    d[3] = static_cast<unsigned char>(p >> 24);
                }
            up = gl_->upload_rgba(k_capture_cursor_texture, cursor.width, cursor.height, rgba.data());
        }
        if (!up) {
            log_capture.error(up.get_error());
            return false;
        }
        cursor_uploaded_gen_ = cursor.generation;
    }
    lx::gfx::blit_command cmd{};
    cmd.texture_id = k_capture_cursor_texture;
    cmd.dst = cursor.rect;
    cmd.blend = lx::blend_mode::premultiplied;
    lx::gfx::damage_region where{};
    where.add(cursor.rect);
    where.clip({0, 0, size.width, size.height});
    if (where.empty())
        return false;
    auto drawn = gl_->composite_into(framebuffer, static_cast<unsigned>(size.width),
                                     static_cast<unsigned>(size.height),
                                     lx::color::rgb(0.f, 0.f, 0.f), &cmd, 1, where, false, false);
    return static_cast<bool>(drawn);
}

bool capture_renderer::cursor_blit_vk(const capture_cursor& cursor, lx::size2i size,
                                      lx::gfx::blit_command& out) {
    if (!vk_ || !cursor.visible || !cursor.pixels || cursor.width == 0)
        return false;
    if (cursor.generation != cursor_uploaded_gen_ || cursor_uploaded_gen_ == 0) {
        // The upload takes RGBA rows; the pointer image is premultiplied ARGB (BGRA bytes).
        std::vector<unsigned char> rgba(static_cast<std::size_t>(cursor.width) * cursor.height *
                                        4u);
        for (unsigned y = 0; y < cursor.height; ++y)
            for (unsigned x = 0; x < cursor.width; ++x) {
                const std::uint32_t p =
                    cursor.pixels[static_cast<std::size_t>(y) * cursor.stride_px + x];
                unsigned char* d = &rgba[(static_cast<std::size_t>(y) * cursor.width + x) * 4u];
                d[0] = static_cast<unsigned char>(p >> 16);
                d[1] = static_cast<unsigned char>(p >> 8);
                d[2] = static_cast<unsigned char>(p);
                d[3] = static_cast<unsigned char>(p >> 24);
            }
        auto up = vk_->upload_rgba(k_capture_cursor_texture, cursor.width, cursor.height,
                                   rgba.data());
        if (!up) {
            log_capture.error(up.get_error());
            return false;
        }
        cursor_uploaded_gen_ = cursor.generation;
    }
    out = {};
    out.texture_id = k_capture_cursor_texture;
    out.dst = cursor.rect;
    out.blend = lx::blend_mode::premultiplied;
    lx::gfx::damage_region where{};
    where.add(cursor.rect);
    where.clip({0, 0, size.width, size.height});
    return !where.empty();
}

bool capture_renderer::recomposite_cpu(const capture_frame_source& src,
                                       const lx::gfx::pixel_surface& dst, lx::color clear,
                                       const lx::gfx::blit_command* blits, lx::point2i offset,
                                       const lx::gfx::damage_region& region) {
    if (src.paint.cpu)
        return src.paint.cpu(src.paint.user, dst, clear, blits, src.blit_count, offset, region);
    return static_cast<bool>(cpu_->composite_region(dst, clear, blits, src.blit_count, region));
}

bool capture_renderer::recomposite_gl(const capture_frame_source& src, unsigned framebuffer,
                                      unsigned width, unsigned height, lx::color clear,
                                      const lx::gfx::blit_command* blits, lx::point2i offset,
                                      const lx::gfx::damage_region& region) {
    if (src.paint.gl)
        return src.paint.gl(src.paint.user, framebuffer, width, height, clear, blits,
                            src.blit_count, offset, region);
    return static_cast<bool>(
        gl_->composite_into(framebuffer, width, height, clear, blits, src.blit_count, region, true,
                            false));
}

bool capture_renderer::run_output(capture_job& job, const capture_frame_source& src,
                                  bool composited_now, capture_channel& out) {
    (void)composited_now;
    session_state& st = state(job);
    if (st.busy.load(std::memory_order_acquire))
        return false; // its previous read is still on the worker
    capture_damage_ring& ring = rings_[job.output_slot % 16];
    const lx::size2i size = src.size;
    // The part of the source copied, to the buffer's origin (wlr-screencopy regions); the whole
    // source otherwise.
    const lx::rect2i crop = job.crop.width > 0 && job.crop.height > 0
                                ? job.crop
                                : lx::rect2i{0, 0, size.width, size.height};
    const lx::size2i out_size{crop.width, crop.height};
    const bool hw_cursor = job.paint_cursors && src.cursor.visible && !src.cursor.in_frame &&
                           src.cursor.pixels;
    lx::rect2i cursor_at = src.cursor.rect; // in the buffer
    cursor_at.x -= crop.x;
    cursor_at.y -= crop.y;

    // What changed for this session (source pixels): the composites since its last copy
    // (everything when the ring no longer reaches back), and the pointer's old and new place
    // when it paints it.
    lx::gfx::damage_region changed{};
    if (job.full || !ring.since(job.since_seq, changed))
        changed.set_full();
    if (job.paint_cursors && !changed.full) {
        if (job.cursor.painted)
            changed.add(job.cursor.rect);
        if (hw_cursor)
            changed.add(src.cursor.rect);
    }
    if (changed.full) {
        changed.clear();
        changed.add(crop);
    } else {
        changed.clip(crop);
        // A crop (a screencopy region) waits for a change inside it; what changed outside it
        // until now is of no interest to it.
        if (changed.empty()) {
            job.since_seq = ring.seq();
            return false;
        }
    }
    // The copy: that plus the client's damage (buffer pixels, so moved by the crop).
    lx::gfx::damage_region region = changed;
    {
        lx::gfx::damage_region client = job.client_damage;
        if (client.full) {
            region.clear();
            region.add(crop);
        } else {
            for (unsigned k = 0; k < client.count; ++k)
                region.add({client.rects[k].x + crop.x, client.rects[k].y + crop.y,
                            client.rects[k].width, client.rects[k].height});
            region.clip(crop);
        }
    }

    capture_completion c{};
    c.session = job.session;
    c.generation = job.generation;
    c.serial = job.serial;
    c.shm = job.target.shm;
    c.lock_epoch = job.lock_epoch;
    // Reported in buffer pixels.
    for (unsigned k = 0; k < changed.count; ++k)
        c.damage.add({changed.rects[k].x - crop.x, changed.rects[k].y - crop.y,
                      changed.rects[k].width, changed.rects[k].height});
    c.seq = ring.seq();
    c.frame = src.frame;
    c.time_ns = src.time_ns;
    c.result = capture_result::ready;

    // The software pointer is in the frame: a session without paint_cursors gets the frame
    // composited again without it (its draws are at hand on every path that has them).
    const bool hide_pointer = src.cursor.in_frame && !job.paint_cursors && src.blits != nullptr;
    static thread_local std::vector<lx::gfx::blit_command> scratch;
    // The frame's draws as the buffer sees them: the pointer left out when it must be, moved
    // by the crop.
    const auto draws = [&]() -> const lx::gfx::blit_command* {
        if (!hide_pointer && crop.x == 0 && crop.y == 0)
            return src.blits;
        scratch.assign(src.blits, src.blits + src.blit_count);
        for (auto& b : scratch) {
            if (hide_pointer && b.texture_id == k_capture_hidden_texture)
                b.occluded = true;
            b.dst.x -= crop.x;
            b.dst.y -= crop.y;
            if (b.clip.width > 0 && b.clip.height > 0) {
                b.clip.x -= crop.x;
                b.clip.y -= crop.y;
            }
            for (unsigned k = 0; k < b.visible_count; ++k) {
                b.visible[k].x -= crop.x;
                b.visible[k].y -= crop.y;
            }
            b.blur_box.x -= crop.x;
            b.blur_box.y -= crop.y;
        }
        return scratch.data();
    };
    // `region` in the buffer's pixels.
    lx::gfx::damage_region out_region{};
    for (unsigned k = 0; k < region.count; ++k)
        out_region.add({region.rects[k].x - crop.x, region.rects[k].y - crop.y,
                        region.rects[k].width, region.rects[k].height});

    const unsigned w = static_cast<unsigned>(out_size.width);
    const unsigned h = static_cast<unsigned>(out_size.height);
    if (gl_ && src.gl_framebuffer != 0) {
        if (!ensure_gl()) {
            fail(out, job, capture_failure::unknown);
            return true;
        }
        const unsigned sw = static_cast<unsigned>(size.width);
        const unsigned sh = static_cast<unsigned>(size.height);
        if (job.target.dmabuf) {
            auto dst = gl_capture_.dmabuf_framebuffer(job.target.buffer_key, job.target.fd,
                                                      job.target.offset, job.target.stride, w, h,
                                                      job.target.format, job.target.modifier);
            if (!dst) {
                log_capture.error(dst.get_error());
                fail(out, job, capture_failure::buffer_constraints);
                return true;
            }
            bool ok = true;
            if (hide_pointer) {
                sampled_textures_ = true;
                ok = recomposite_gl(src, dst.value(), w, h, src.clear, draws(), {crop.x, crop.y},
                                    out_region);
            } else if (!region.empty()) {
                ok = static_cast<bool>(gl_capture_.blit(src.gl_framebuffer, dst.value(), sw, sh,
                                                        region, crop.x, crop.y));
            }
            if (ok && hw_cursor) {
                capture_cursor moved = src.cursor;
                moved.rect = cursor_at;
                (void)paint_cursor_gl(dst.value(), out_size, moved);
            }
            if (!ok) {
                fail(out, job, capture_failure::unknown);
                return true;
            }
            c.fence_fd = gl_capture_.fence();
            c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
        } else {
            if (post_) {
                // The frame's rects into this session's mappable buffer — one blit (or the
                // re-composite without the pointer), fenced — and the read off render.
                auto off = gl_capture_.offscreen_framebuffer(job.session, w, h);
                void* bo = off ? gl_capture_.offscreen_bo(job.session) : nullptr;
                if (bo) {
                    sampled_textures_ = sampled_textures_ || hide_pointer;
                    const bool drew =
                        hide_pointer
                            ? recomposite_gl(src, off.value(), w, h, src.clear, draws(),
                                             {crop.x, crop.y}, out_region)
                            : region.empty() || static_cast<bool>(gl_capture_.blit(
                                                    src.gl_framebuffer, off.value(), sw, sh,
                                                    region, crop.x, crop.y));
                    if (!drew) {
                        fail(out, job, capture_failure::unknown);
                        return true;
                    }
                    c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                                src.cursor.generation};
                    read_on_worker(st, job, c, w, h, out_region, hw_cursor ? &src.cursor : nullptr,
                                   cursor_at, out);
                    return true;
                }
            }
            unsigned from = src.gl_framebuffer;
            unsigned from_w = sw;
            unsigned from_h = sh;
            lx::gfx::damage_region read = region;
            int dx = crop.x;
            int dy = crop.y;
            if (hide_pointer) {
                // Composited at the buffer's size: read with no crop.
                auto off = gl_capture_.offscreen_framebuffer(job.session, w, h);
                sampled_textures_ = true;
                if (!off || !recomposite_gl(src, off.value(), w, h, src.clear, draws(),
                                            {crop.x, crop.y}, out_region)) {
                    fail(out, job, capture_failure::unknown);
                    return true;
                }
                from = off.value();
                from_w = w;
                from_h = h;
                read = out_region;
                dx = dy = 0;
            }
            if (auto r = gl_capture_.read_async(job.session, from, from_w, from_h, read); !r) {
                log_capture.error(r.get_error());
                fail(out, job, capture_failure::unknown);
                return true;
            }
            st.read_region = read;
            st.read_src_w = from_w;
            st.read_src_h = from_h;
            st.read_dx = dx;
            st.read_dy = dy;
            st.read_cursor = hw_cursor;
            if (hw_cursor) {
                // The pointer as it is now, blended once the read lands.
                const std::size_t px = static_cast<std::size_t>(src.cursor.width) * src.cursor.height;
                if (st.cursor_copy.size() < px)
                    st.cursor_copy.resize(px);
                for (unsigned y = 0; y < src.cursor.height; ++y)
                    std::memcpy(&st.cursor_copy[static_cast<std::size_t>(y) * src.cursor.width],
                                src.cursor.pixels + static_cast<std::size_t>(y) * src.cursor.stride_px,
                                src.cursor.width * 4u);
                st.read_cursor_rect = cursor_at;
                st.read_cursor_w = src.cursor.width;
                st.read_cursor_h = src.cursor.height;
            }
            c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                        src.cursor.generation};
            c.fence_fd = gl_capture_.fence();
            c.result = capture_result::readback;
            complete(out, c);
            if (c.fence_fd < 0) {
                // No fence to wait on: the copy-out runs now (the map waits for the read).
                capture_job fin = job;
                fin.kind = capture_job_kind::finish;
                run_finish(fin, out);
            }
            return true;
        }
    } else if (cpu_) {
        const bool written = guards_ && guards_->write(
            job.target.shm, [&](unsigned char* pixels, unsigned stride, unsigned tw, unsigned th,
                                bool opaque) {
                lx::gfx::pixel_surface dst{};
                dst.pixels = pixels;
                dst.width = tw;
                dst.height = th;
                dst.stride = stride;
                dst.format = static_cast<lx::fourcc>(opaque ? lx::pixel_format::xrgb8888
                                                            : lx::pixel_format::argb8888);
                if (src.blits && !out_region.empty())
                    (void)recomposite_cpu(src, dst, src.clear, draws(), {crop.x, crop.y},
                                          out_region);
                if (hw_cursor)
                    capture_blend_argb(pixels, tw, th, stride, src.cursor.pixels, src.cursor.width,
                                       src.cursor.height, src.cursor.stride_px, cursor_at.x,
                                       cursor_at.y);
            });
        if (!written) {
            fail(out, job, capture_failure::unknown);
            return true;
        }
    } else if (vk_ && src.vk_target) {
        const unsigned slot = static_cast<unsigned>(&st - sessions_);
        if (job.target.dmabuf) {
            // The client's dma-buf as the copy's destination, imported once and kept while
            // the buffer lives: the GPU places each rect's rows at its stride, the CPU
            // never touches one. Render neither allocates nor stalls.
            auto imported = vk_->capture_dmabuf_import(
                job.target.buffer_key, job.target.fd, job.target.offset, job.target.stride,
                job.target.width, job.target.height, job.target.format, job.target.modifier);
            if (!imported) {
                log_capture.error(imported.get_error());
                fail(out, job, capture_failure::buffer_constraints);
                return true;
            }
            c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                        src.cursor.generation};
            if (hw_cursor) {
                // The GPU copy cannot draw the pointer: it is blended into the client's
                // mapped buffer once the copy lands (a worker; render here without one).
                // The blend's own dma-buf reference, dup'd before the copy is submitted: a
                // frame whose pointer cannot be painted fails whole (like the worker's
                // mmap failure does) instead of shipping ready with the cursor missing.
                const int blend_fd = ::fcntl(job.target.fd, F_DUPFD_CLOEXEC, 0);
                if (blend_fd < 0) {
                    log_capture.error("capture: cannot dup the target dma-buf for the pointer blend");
                    fail(out, job, capture_failure::unknown);
                    return true;
                }
                auto copy = vk_->capture_dmabuf_copy(slot, job.target.buffer_key, *src.vk_target,
                                                     region.rects, region.count, crop.x, crop.y);
                if (!copy) {
                    ::close(blend_fd);
                    log_capture.error(copy.get_error());
                    fail(out, job, capture_failure::unknown);
                    return true;
                }
                if (copy.value() >= 0)
                    ::close(copy.value()); // the worker's wait is the slot's fence
                st.read_region = region;
                st.read_bo_w = w; // the buffer's size, for the blend's clipping
                st.read_bo_h = h;
                st.read_dmabuf_fd = blend_fd;
                st.read_dmabuf_offset = job.target.offset;
                st.read_dmabuf_stride = job.target.stride;
                st.read_cursor = true;
                const std::size_t px =
                    static_cast<std::size_t>(src.cursor.width) * src.cursor.height;
                if (st.cursor_copy.size() < px)
                    st.cursor_copy.resize(px);
                for (unsigned y = 0; y < src.cursor.height; ++y)
                    std::memcpy(&st.cursor_copy[static_cast<std::size_t>(y) * src.cursor.width],
                                src.cursor.pixels +
                                    static_cast<std::size_t>(y) * src.cursor.stride_px,
                                src.cursor.width * 4u);
                st.read_cursor_rect = cursor_at;
                st.read_cursor_w = src.cursor.width;
                st.read_cursor_h = src.cursor.height;
                st.vk_slot = slot;
                st.read_done = c;
                st.read_out = &out;
                st.busy.store(true, std::memory_order_release);
                if (!post_ || !post_(&capture_renderer::worker_read_vk_dmabuf, &st))
                    worker_read_vk_dmabuf(&st); // no worker: here (the wait blocks render)
                return true;
            }
            auto copy = vk_->capture_dmabuf_copy(slot, job.target.buffer_key, *src.vk_target,
                                                 region.rects, region.count, crop.x, crop.y);
            if (!copy) {
                log_capture.error(copy.get_error());
                fail(out, job, capture_failure::unknown);
                return true;
            }
            c.fence_fd = copy.value();
            c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
            complete(out, c);
            return true;
        }
        // One copy of the changed rects into the session's persistent mapped buffer, submitted
        // without waiting; the worker waits for it and writes the client's rows (BGRA is
        // already wl_shm's byte order) — render neither allocates nor stalls per frame.
        if (auto read = vk_->read_back_async(slot, *src.vk_target, region.rects, region.count);
            !read) {
            log_capture.error(read.get_error());
            fail(out, job, capture_failure::unknown);
            return true;
        }
        st.read_region = region;
        st.read_src_w = static_cast<unsigned>(size.width);
        st.read_src_h = static_cast<unsigned>(size.height);
        st.read_dx = crop.x;
        st.read_dy = crop.y;
        st.read_cursor = hw_cursor;
        if (hw_cursor) {
            const std::size_t px = static_cast<std::size_t>(src.cursor.width) * src.cursor.height;
            if (st.cursor_copy.size() < px)
                st.cursor_copy.resize(px);
            for (unsigned y = 0; y < src.cursor.height; ++y)
                std::memcpy(&st.cursor_copy[static_cast<std::size_t>(y) * src.cursor.width],
                            src.cursor.pixels + static_cast<std::size_t>(y) * src.cursor.stride_px,
                            src.cursor.width * 4u);
            st.read_cursor_rect = cursor_at;
            st.read_cursor_w = src.cursor.width;
            st.read_cursor_h = src.cursor.height;
        }
        c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                    src.cursor.generation};
        st.vk_slot = slot;
        st.read_done = c;
        st.read_out = &out;
        st.busy.store(true, std::memory_order_release);
        if (!post_ || !post_(&capture_renderer::worker_read_vk, &st))
            worker_read_vk(&st); // no worker: here (the wait blocks render)
        return true;
    } else {
        fail(out, job, capture_failure::unknown);
        return true;
    }
    c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                src.cursor.generation};
    complete(out, c);
    return true;
}

void capture_renderer::run_finish(const capture_job& job, capture_channel& out) {
    session_state& st = state(job);
    capture_completion c{};
    c.session = job.session;
    c.generation = job.generation;
    c.serial = job.serial;
    c.shm = job.target.shm;
    c.lock_epoch = job.lock_epoch;
    c.result = capture_result::ready;
    c.finished_read = true;
    bool ok = false;
    const bool written = guards_ && guards_->write(
        job.target.shm, [&](unsigned char* pixels, unsigned stride, unsigned w, unsigned h,
                            bool opaque) {
            ok = static_cast<bool>(gl_capture_.finish_read(job.session, pixels, stride,
                                                           st.read_src_w, st.read_src_h,
                                                           st.read_region, st.read_dx,
                                                           st.read_dy, w, h));
            if (ok && st.read_cursor)
                capture_blend_argb(pixels, w, h, stride, st.cursor_copy.data(), st.read_cursor_w,
                                   st.read_cursor_h, st.read_cursor_w, st.read_cursor_rect.x,
                                   st.read_cursor_rect.y);
            if (ok && opaque) {
                // XRGB: the padding byte is the client's to ignore, but a reader that takes it
                // as alpha must see an opaque frame (the offscreen target of a window has
                // alpha).
                const lx::gfx::damage_region& r = st.read_region;
                for (unsigned i = 0; i < r.count; ++i) {
                    const lx::rect2i rc = intersect(
                        {r.rects[i].x - st.read_dx, r.rects[i].y - st.read_dy, r.rects[i].width,
                         r.rects[i].height},
                        {0, 0, static_cast<int>(w), static_cast<int>(h)});
                    for (int y = rc.y; y < rc.y + rc.height; ++y) {
                        unsigned char* d = pixels + static_cast<std::size_t>(y) * stride +
                                           static_cast<std::size_t>(rc.x) * 4u + 3u;
                        for (int x = 0; x < rc.width; ++x, d += 4)
                            *d = 0xFF;
                    }
                }
            }
        });
    if (!written || !ok) {
        c.result = capture_result::failed;
        c.reason = capture_failure::unknown;
    }
    complete(out, c);
}

void capture_renderer::output_composited(unsigned slot, const lx::gfx::damage_region& damage,
                                         const capture_frame_source& src, capture_channel& out) {
    if (slot >= 16)
        return;
    (void)rings_[slot].record(damage);
    const unsigned epoch = out.lock_epoch.load(std::memory_order_acquire);
    for (unsigned i = 0; i < pending_count_;) {
        capture_job& job = pending_[i];
        if (job.kind != capture_job_kind::output || job.output_slot != slot) {
            ++i;
            continue;
        }
        if (job.lock_epoch != epoch) {
            drop_pending(i, out);
            continue;
        }
        if (job.has_min_frame && static_cast<int>(src.frame - job.min_frame) < 0) {
            ++i;
            continue;
        }
        if (!fits_source(job, src.size)) {
            fail(out, job, capture_failure::buffer_constraints);
            remove_pending(i);
            continue;
        }
        if (run_output(job, src, true, out))
            remove_pending(i);
        else
            ++i;
    }
}

bool capture_renderer::wants_front(unsigned slot, const capture_cursor& cursor) const {
    if (slot >= 16)
        return false;
    for (unsigned i = 0; i < pending_count_; ++i) {
        const capture_job& job = pending_[i];
        if (job.kind != capture_job_kind::output || job.output_slot != slot)
            continue;
        if (job.full || rings_[slot].seq() != job.since_seq)
            return true;
        if (job.paint_cursors && !cursor.in_frame && cursor_moved(job.cursor, cursor))
            return true;
    }
    return false;
}

void capture_renderer::output_front(unsigned slot, const capture_frame_source& src,
                                    capture_channel& out) {
    if (slot >= 16)
        return;
    const unsigned epoch = out.lock_epoch.load(std::memory_order_acquire);
    for (unsigned i = 0; i < pending_count_;) {
        capture_job& job = pending_[i];
        if (job.kind != capture_job_kind::output || job.output_slot != slot) {
            ++i;
            continue;
        }
        if (job.lock_epoch != epoch) {
            drop_pending(i, out);
            continue;
        }
        bool due = job.full || rings_[slot].seq() != job.since_seq;
        if (!due && job.paint_cursors && !src.cursor.in_frame)
            due = cursor_moved(job.cursor, src.cursor);
        if (!due || (job.has_min_frame && static_cast<int>(src.frame - job.min_frame) < 0)) {
            ++i;
            continue;
        }
        if (!fits_source(job, src.size)) {
            fail(out, job, capture_failure::buffer_constraints);
            remove_pending(i);
            continue;
        }
        if (run_output(job, src, false, out))
            remove_pending(i);
        else
            ++i;
    }
}

void capture_renderer::output_reset(unsigned slot) {
    if (slot < 16)
        rings_[slot].reset();
}

void capture_renderer::run_curtains(capture_channel& out) {
    for (unsigned i = 0; i < pending_count_;) {
        capture_job& job = pending_[i];
        if (job.kind != capture_job_kind::curtain) {
            ++i;
            continue;
        }
        capture_completion c{};
        c.session = job.session;
        c.generation = job.generation;
        c.serial = job.serial;
        c.shm = job.target.shm;
        c.lock_epoch = job.lock_epoch;
        c.result = capture_result::ready;
        c.damage.set_full();
        bool ok = false;
        if (job.target.dmabuf) {
            if (gl_ && ensure_gl()) {
                auto dst = gl_capture_.dmabuf_framebuffer(
                    job.target.buffer_key, job.target.fd, job.target.offset, job.target.stride,
                    job.target.width, job.target.height, job.target.format, job.target.modifier);
                if (dst && gl_capture_.clear(dst.value(), job.target.width, job.target.height,
                                             lx::color::rgb(0.f, 0.f, 0.f, 1.f))) {
                    ok = true;
                    c.fence_fd = gl_capture_.fence();
                    c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
                }
            } else if (vk_) {
                auto imported = vk_->capture_dmabuf_import(
                    job.target.buffer_key, job.target.fd, job.target.offset, job.target.stride,
                    job.target.width, job.target.height, job.target.format, job.target.modifier);
                if (!imported) {
                    log_capture.error(imported.get_error());
                } else {
                    auto filled = vk_->capture_dmabuf_fill(
                        (job.session - 1) % k_capture_sessions, job.target.buffer_key);
                    if (!filled) {
                        log_capture.error(filled.get_error());
                    } else {
                        ok = true;
                        c.fence_fd = filled.value();
                        c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
                    }
                }
            }
        } else {
            ok = guards_ && guards_->write(job.target.shm, [](unsigned char* pixels, unsigned stride,
                                                              unsigned w, unsigned h, bool) {
                fill_black(pixels, stride, w, h);
            });
        }
        if (!ok) {
            c.result = capture_result::failed;
            c.reason = capture_failure::unknown;
        }
        // The pointer is not on a curtain: the next real frame repaints where it was.
        c.cursor = {true, false, {}, 0};
        complete(out, c);
        remove_pending(i);
    }
}

unsigned capture_renderer::toplevel_jobs(capture_toplevel_job* out, unsigned cap) const {
    unsigned n = 0;
    for (unsigned i = 0; i < pending_count_ && n < cap; ++i) {
        const capture_job& j = pending_[i];
        if (j.kind != capture_job_kind::toplevel)
            continue;
        out[n].view = j.view;
        out[n].frame = j.view_frame;
        out[n].paint_cursors = j.paint_cursors;
        out[n].origin = j.view_origin;
        out[n].scale = j.view_scale;
        out[n].size = {static_cast<int>(j.target.width), static_cast<int>(j.target.height)};
        ++n;
    }
    return n;
}

void capture_renderer::toplevel_composited(unsigned view, const lx::gfx::damage_region& damage,
                                           const capture_frame_source& src, capture_channel& out) {
    const unsigned epoch = out.lock_epoch.load(std::memory_order_acquire);
    // Every job of this view up to its frame runs (or is dropped) now.
    if (static_cast<long long>(src.frame) > view_frame_done_)
        view_frame_done_ = src.frame;
    for (unsigned i = 0; i < pending_count_;) {
        capture_job& job = pending_[i];
        if (job.kind != capture_job_kind::toplevel || job.view != view) {
            ++i;
            continue;
        }
        if (job.lock_epoch != epoch) {
            drop_pending(i, out);
            continue;
        }
        if (static_cast<int>(src.frame - job.view_frame) < 0) {
            ++i; // the view's publish of this job has not been seen yet
            continue;
        }
        // The view was configured at the buffer's size when the job was posted (UI checked
        // the buffer against the constraints the view was built for).
        const lx::size2i size{static_cast<int>(job.target.width),
                              static_cast<int>(job.target.height)};
        session_state& st = state(job);
        if (st.busy.load(std::memory_order_acquire)) {
            ++i; // its previous read is still on the worker
            continue;
        }
        const bool hw_cursor = job.paint_cursors && src.cursor.visible && src.cursor.pixels;
        lx::gfx::damage_region changed{};
        if (job.full)
            changed.set_full();
        else
            changed = damage;
        if (job.paint_cursors && !changed.full) {
            if (job.cursor.painted)
                changed.add(job.cursor.rect);
            if (hw_cursor)
                changed.add(src.cursor.rect);
        }
        changed = clipped(changed, size);
        lx::gfx::damage_region region = changed;
        region.add_region(clipped(job.client_damage, size));

        capture_completion c{};
        c.session = job.session;
        c.generation = job.generation;
        c.serial = job.serial;
        c.shm = job.target.shm;
        c.lock_epoch = job.lock_epoch;
        c.damage = changed;
        c.frame = src.frame;
        c.time_ns = src.time_ns;
        c.result = capture_result::ready;
        // A window has no backdrop: what it does not cover is transparent.
        const lx::color clear = lx::color::rgb(0.f, 0.f, 0.f, 0.f);
        bool ok = true;
        const unsigned w = static_cast<unsigned>(size.width);
        const unsigned h = static_cast<unsigned>(size.height);
        if (gl_) {
            sampled_textures_ = sampled_textures_ || !region.empty();
            if (!ensure_gl()) {
                ok = false;
            } else if (job.target.dmabuf) {
                auto dst = gl_capture_.dmabuf_framebuffer(job.target.buffer_key, job.target.fd,
                                                          job.target.offset, job.target.stride, w,
                                                          h, job.target.format, job.target.modifier);
                ok = dst && (region.empty() ||
                             recomposite_gl(src, dst.value(), w, h, clear, src.blits, {}, region));
                if (ok && hw_cursor)
                    (void)paint_cursor_gl(dst.value(), size, src.cursor);
                if (ok) {
                    c.fence_fd = gl_capture_.fence();
                    c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
                }
            } else {
                auto off = gl_capture_.offscreen_framebuffer(job.session, w, h);
                ok = off && (region.empty() ||
                             recomposite_gl(src, off.value(), w, h, clear, src.blits, {}, region));
                if (ok && post_ && gl_capture_.offscreen_bo(job.session)) {
                    // Read off render (see run_output).
                    c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                                src.cursor.generation};
                    read_on_worker(st, job, c, w, h, region, hw_cursor ? &src.cursor : nullptr,
                                   src.cursor.rect, out);
                    remove_pending(i);
                    continue;
                }
                if (ok)
                    ok = static_cast<bool>(
                        gl_capture_.read_async(job.session, off.value(), w, h, region));
                if (ok) {
                    st.read_region = region;
                    st.read_src_w = w;
                    st.read_src_h = h;
                    st.read_dx = 0;
                    st.read_dy = 0;
                    st.read_cursor = hw_cursor;
                    if (hw_cursor) {
                        const std::size_t px =
                            static_cast<std::size_t>(src.cursor.width) * src.cursor.height;
                        if (st.cursor_copy.size() < px)
                            st.cursor_copy.resize(px);
                        for (unsigned y = 0; y < src.cursor.height; ++y)
                            std::memcpy(&st.cursor_copy[static_cast<std::size_t>(y) * src.cursor.width],
                                        src.cursor.pixels +
                                            static_cast<std::size_t>(y) * src.cursor.stride_px,
                                        src.cursor.width * 4u);
                        st.read_cursor_rect = src.cursor.rect;
                        st.read_cursor_w = src.cursor.width;
                        st.read_cursor_h = src.cursor.height;
                    }
                    c.fence_fd = gl_capture_.fence();
                    c.result = capture_result::readback;
                }
            }
        } else if (cpu_) {
            ok = guards_ && guards_->write(
                job.target.shm, [&](unsigned char* pixels, unsigned stride, unsigned tw,
                                    unsigned th, bool opaque) {
                    lx::gfx::pixel_surface dst{};
                    dst.pixels = pixels;
                    dst.width = tw;
                    dst.height = th;
                    dst.stride = stride;
                    dst.format = static_cast<lx::fourcc>(opaque ? lx::pixel_format::xrgb8888
                                                                : lx::pixel_format::argb8888);
                    if (!region.empty())
                        (void)recomposite_cpu(src, dst, clear, src.blits, {}, region);
                    if (hw_cursor)
                        capture_blend_argb(pixels, tw, th, stride, src.cursor.pixels,
                                           src.cursor.width, src.cursor.height,
                                           src.cursor.stride_px, src.cursor.rect.x,
                                           src.cursor.rect.y);
                });
        } else if (vk_) {
            // The window's view composited into this session's persistent capture target
            // (made at the buffer's size, kept while it fits): only `region` redrawn, the
            // rest intact from its last frame — the pointer, when it paints it, a blit like
            // any other, so what follows (read-back or copy) carries it with no second
            // pass.
            auto target = vk_->capture_view_target(st.vk_view, w, h);
            if (!target) {
                log_capture.error(target.get_error());
                ok = false;
            } else if (!region.empty()) {
                static thread_local std::vector<lx::gfx::blit_command> scratch;
                const lx::gfx::blit_command* draws = src.blits;
                unsigned draw_count = src.blit_count;
                lx::gfx::blit_command pointer{};
                if (hw_cursor && cursor_blit_vk(src.cursor, size, pointer)) {
                    scratch.assign(src.blits, src.blits + src.blit_count);
                    scratch.push_back(pointer);
                    draws = scratch.data();
                    draw_count = static_cast<unsigned>(scratch.size());
                }
                auto drew = vk_->composite_region(st.vk_view, clear, draws, draw_count, region,
                                                  region, &st.vk_view);
                if (!drew) {
                    log_capture.error(drew.get_error());
                    ok = false;
                } else {
                    // The composite sampled client textures: what its buffers'
                    // explicit-sync release points must follow (`take_sample_fence`). The
                    // composite's own out fence cannot serve — its slot semaphore is
                    // re-signalled by the next frame — so a dedicated one covers
                    // everything submitted so far, this composite included.
                    if (drew.value().out_fence_fd >= 0)
                        ::close(drew.value().out_fence_fd);
                    auto fence = vk_->capture_sample_fence();
                    if (!fence) {
                        log_capture.error(fence.get_error());
                    } else if (fence.value() >= 0) {
                        if (sample_fence_vk_ >= 0)
                            ::close(sample_fence_vk_);
                        sample_fence_vk_ = fence.value();
                    }
                }
            }
            const unsigned slot = static_cast<unsigned>(&st - sessions_);
            if (ok && job.target.dmabuf) {
                auto imported = vk_->capture_dmabuf_import(
                    job.target.buffer_key, job.target.fd, job.target.offset, job.target.stride,
                    w, h, job.target.format, job.target.modifier);
                if (!imported) {
                    log_capture.error(imported.get_error());
                    fail(out, job, capture_failure::buffer_constraints);
                    remove_pending(i);
                    continue;
                }
                auto copy = vk_->capture_dmabuf_copy(slot, job.target.buffer_key, st.vk_view,
                                                     region.rects, region.count, 0, 0);
                if (!copy) {
                    log_capture.error(copy.get_error());
                    fail(out, job, capture_failure::unknown);
                    remove_pending(i);
                    continue;
                }
                c.fence_fd = copy.value();
                c.result = c.fence_fd >= 0 ? capture_result::fence : capture_result::ready;
            } else if (ok && !region.empty()) {
                if (auto read = vk_->read_back_async(slot, st.vk_view, region.rects,
                                                     region.count);
                    !read) {
                    log_capture.error(read.get_error());
                    fail(out, job, capture_failure::unknown);
                    remove_pending(i);
                    continue;
                }
                st.read_region = region;
                st.read_src_w = w;
                st.read_src_h = h;
                st.read_dx = st.read_dy = 0;
                st.read_cursor = false; // the pointer is in the composite
                st.vk_slot = slot;
                c.result = capture_result::ready;
                st.read_done = c;
                st.read_out = &out;
                st.busy.store(true, std::memory_order_release);
                if (!post_ || !post_(&capture_renderer::worker_read_vk, &st)) {
                    worker_read_vk(&st); // no worker: here (the wait blocks render)
                    remove_pending(i);
                    continue;
                }
                remove_pending(i);
                continue;
            }
        } else {
            ok = false;
        }
        if (!ok) {
            fail(out, job, capture_failure::unknown);
            remove_pending(i);
            continue;
        }
        c.cursor = {true, hw_cursor, hw_cursor ? src.cursor.rect : lx::rect2i{},
                    src.cursor.generation};
        complete(out, c);
        if (c.result == capture_result::readback && c.fence_fd < 0) {
            capture_job fin = job;
            fin.kind = capture_job_kind::finish;
            run_finish(fin, out);
        }
        remove_pending(i);
    }
}

} // namespace lx::compositor
