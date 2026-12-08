module;

#ifdef LUMEN_HAS_VULKAN
#include <vulkan/vulkan.h>
#endif
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h> // lseek: a capture dma-buf's size

import lx.foundation;

export module lx.gfx:vk_renderer;

import std;
import lx.trace;

import :damage;
import :dmabuf;
import :renderer;
import :color;
import :atlas;
import :primitives;

namespace {

[[maybe_unused]] constexpr lx::trace::category log_vk{"gfx"};

} // namespace

export namespace lx::gfx {

/// Opaque Vulkan handles handed from `lx::gfx::device` to the renderer. Kept as `void*`
/// so this partition's interface stays free of Vulkan types, and so the partition does
/// not have to import the primary module interface that owns `device`.
struct vk_context {
    void* device = nullptr;
    void* physical_device = nullptr;
    void* queue = nullptr;
    void* command_pool = nullptr;
    unsigned queue_family = 0;
    bool supports_queue_family_foreign = false;
    /// VK_KHR_external_semaphore_fd. Lets a frame's completion be exported as a sync_file
    /// the atomic commit waits on, instead of the render thread blocking on the GPU.
    bool supports_external_semaphore_fd = false;
    /// VK_EXT_host_image_copy enabled (`host_image_copier`).
    bool supports_host_image_copy = false;
    /// VK_EXT_memory_priority enabled: what is shown is allocated at the highest priority.
    bool supports_memory_priority = false;

    [[nodiscard]] bool valid() const {
        return device && physical_device && queue && command_pool;
    }
};

/// Uploads written by the host straight into an image (VK_EXT_host_image_copy): no staging
/// buffer, no queue copy, no submit. Only for an image no submitted frame may be sampling —
/// the caller has waited for those frames, or the image is new. Used when the device enables
/// the extension, `vk_format` (optimal tiling, sampled) supports host transfer, a copy can
/// target SHADER_READ_ONLY_OPTIMAL, and the driver reports that host-transfer usage keeps
/// the GPU's own access optimal (`optimalDeviceAccess`: no lost compression); otherwise the
/// caller stages as before.
class host_image_copier {
public:
    /// Decides for `vk_format` (a VkFormat). False: not usable, stage instead.
    bool init(const vk_context& ctx, unsigned vk_format);
    [[nodiscard]] bool usable() const { return copy_ != nullptr; }
    /// The image usage to add at creation (VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT); 0 when not
    /// usable.
    [[nodiscard]] unsigned usage() const;
    /// A new image (UNDEFINED) into SHADER_READ_ONLY_OPTIMAL, on the host.
    [[nodiscard]] lx::result<void> prepare(void* image) const;
    /// Writes `region` of an image in SHADER_READ_ONLY_OPTIMAL from `pixels` — rows
    /// `row_texels` texels apart (0: tightly packed), the region's first texel first.
    [[nodiscard]] lx::result<void> copy(void* image, const void* pixels, unsigned row_texels,
                                        lx::rect2i region) const;

private:
    void* device_ = nullptr;
    void* copy_ = nullptr;       ///< PFN_vkCopyMemoryToImageEXT
    void* transition_ = nullptr; ///< PFN_vkTransitionImageLayoutEXT
};

/// GPU composite target whose memory is exportable as a dmabuf, so the same image the
/// compositor renders into can be handed to KMS as a scanout framebuffer.
class render_target {
public:
    render_target() = default;
    ~render_target();

    render_target(const render_target&) = delete;
    render_target& operator=(const render_target&) = delete;
    render_target(render_target&& other) noexcept;
    render_target& operator=(render_target&& other) noexcept;

    /// `format` is the scanout encoding. `xrgb8888`/`argb8888` are the 8-bit SDR path;
    /// `xrgb2101010`/`argb2101010` give ten bits per channel, which is what a wide-gamut or
    /// HDR output needs — the composite always blends in 16-bit float linear regardless,
    /// and the encode pass converts into whichever of these the display wants.
    [[nodiscard]] static lx::result<render_target> create(
        const vk_context& ctx, unsigned width, unsigned height,
        lx::pixel_format format = lx::pixel_format::xrgb8888);

    [[nodiscard]] lx::pixel_format format() const { return format_; }

    [[nodiscard]] unsigned width() const { return width_; }
    [[nodiscard]] unsigned height() const { return height_; }
    [[nodiscard]] bool valid() const { return image_ != nullptr; }

    /// Fresh dmabuf FD for `drmModeAddFB2WithModifiers`. The caller owns the FD.
    [[nodiscard]] lx::result<exported_dmabuf> export_dmabuf() const;

    [[nodiscard]] void* vk_image() const { return image_; }
    [[nodiscard]] void* vk_image_view() const { return view_; }
    [[nodiscard]] void* vk_memory() const { return memory_; }

private:
    void destroy();

    vk_context ctx_{};
    void* image_ = nullptr;
    void* memory_ = nullptr;
    void* view_ = nullptr;
    unsigned width_ = 0;
    unsigned height_ = 0;
    lx::pixel_format format_ = lx::pixel_format::xrgb8888;
};

struct composite_stats {
    unsigned draws_submitted = 0;
    /// Draws whose texture id was never registered. Non-zero means the commit path and
    /// the render path disagree — it must not be papered over with a placeholder.
    unsigned draws_skipped = 0;
    /// Clipped away entirely, so never submitted. Expected, not an error.
    unsigned draws_culled = 0;
    /// sync_file signalled when this frame's GPU work completes, or -1 when the device
    /// cannot export one — in which case `composite` already blocked instead.
    ///
    /// **Owned by the caller**, which must either hand it to an atomic commit as
    /// `in_fence_fd` or close it. Leaking it leaks a file descriptor per frame. Mirrors
    /// `gl_composite_stats::out_fence_fd` so the present path treats both backends alike.
    int out_fence_fd = -1;
    /// Non-zero when the frame was timed (`vulkan_compositor::set_gpu_timing`): its GPU time
    /// comes out of `vulkan_compositor::take_gpu_times` under this serial once its fence
    /// has signalled.
    std::uint64_t gpu_serial = 0;
};

/// One timed frame's GPU time (`vulkan_compositor::set_gpu_timing`), from timestamps written
/// at the top of its command buffer, after its composite pass and after its encode pass.
struct composite_gpu_time {
    /// `composite_stats::gpu_serial` of the frame.
    std::uint64_t serial = 0;
    /// Top of the command buffer to the end of the composite pass: the acquires of fresh
    /// imports, a UI stream's atlas copies (`begin_linear_frame`), the composite pass.
    std::uint64_t composite_ns = 0;
    /// The encode pass into the scanout target.
    std::uint64_t encode_ns = 0;
};

/// Records and submits the compositor's textured-quad pass.
class vulkan_compositor {
public:
    vulkan_compositor() = default;
    ~vulkan_compositor();

    vulkan_compositor(const vulkan_compositor&) = delete;
    vulkan_compositor& operator=(const vulkan_compositor&) = delete;

    /// `pipeline_cache`: a VkPipelineCache the composite and encode pipelines are made
    /// through (`ui_vk_renderer::pipeline_cache`, persisted on disk), or null. Borrowed: it
    /// must outlive this compositor's pipeline creation (`initialize`, the first frame of
    /// each scanout format).
    [[nodiscard]] lx::result<void> initialize(const vk_context& ctx,
                                              void* pipeline_cache = nullptr);
    void shutdown();
    [[nodiscard]] bool ready() const { return pipeline_ != nullptr; }

    /// Make a dmabuf-imported client image samplable under `image.image_id`.
    [[nodiscard]] lx::result<void> bind_imported(const imported_image& image);

    /// Upload shared-memory pixels (RGBA8) under `texture_id`. With `host_image_copier`
    /// usable the host writes the image (after the frames in flight, which this waits for
    /// either way); otherwise a staging ring and a queue copy, in as many submissions as
    /// the ring needs, so no image is too large for it.
    ///
    /// `rgba` carries `region` of the `width` x `height` image, packed at the region's
    /// width; an empty region is the whole image. Only `rects` (inside `region`; empty: the
    /// region as one) are copied, so a typing terminal rewrites a line, not the window. A
    /// partial region keeps the rest of the image, which an earlier upload wrote.
    [[nodiscard]] lx::result<void> upload_rgba(unsigned texture_id, unsigned width,
                                               unsigned height, const unsigned char* rgba,
                                               lx::rect2i region = {},
                                               std::span<const lx::rect2i> rects = {});

    void forget_texture(unsigned texture_id);

    /// The R8 pages of `a` as textures `atlas_page_texture(p)` (R8_UNORM), for the coverage
    /// blits `lower_to_blits` makes of mono sprites when no `:ui_vk` renders the stream: a
    /// page not seen at its size goes up whole, otherwise its dirty rects in one copy; the
    /// dirty lists are cleared. Waits for the frames in flight before it writes (an upload
    /// happens when a title's glyphs are new, never on a steady frame). The caller holds
    /// whatever lock guards `a`'s pages.
    [[nodiscard]] lx::result<void> sync_atlas(atlas& a);

    /// The whole of `target`: every pixel composited and encoded. Starts no chain: the
    /// intermediate it leaves is not continued from (`composite_region`).
    [[nodiscard]] lx::result<composite_stats> composite(render_target& target, lx::color clear,
                                                         const blit_command* cmds,
                                                         unsigned count);
    /// `gl_compositor::composite_region` for Vulkan: only `region` of `target` is written —
    /// this frame's damage plus what `target` missed since it was last drawn (its buffer
    /// age). The linear intermediate is persistent and holds the newest complete frame of a
    /// chain: when `previous` is the target the chain's last frame went into, the composite
    /// pass redraws only `changed` (what changed since that frame) into it, each rect
    /// cleared and then drawn through, scissored to the rect, draws meeting no rect skipped.
    /// Otherwise (the first frame, `previous` null, a new or resized intermediate, another
    /// chain drew into it since, a failed frame) the composite pass covers the whole
    /// target. A target this compositor has not written yet is encoded whole. Pixels are
    /// those of a full repaint: each pixel sees the same clear and draws in the same order.
    [[nodiscard]] lx::result<composite_stats>
    composite_region(render_target& target, lx::color clear, const blit_command* cmds,
                     unsigned count, const damage_region& region, const damage_region& changed,
                     const render_target* previous);

    /// Transfer function the encode pass writes the scanout buffer in. sRGB for an ordinary
    /// display; PQ or HLG for an HDR one.
    void set_output_transfer(lx::transfer_function tf) { output_transfer_ = tf; }
    [[nodiscard]] lx::transfer_function output_transfer() const { return output_transfer_; }

    /// ADR-010 §4.4: `surface` primitives in a UI stream (`:ui_vk`) are this compositor's
    /// draws, recorded into the UI renderer's own pass. `prepare_blits` records, on
    /// `command_buffer` and outside any pass, what `composite` records before its own:
    /// the acquire of freshly imported client images; and it makes the 1×1 texture a solid
    /// draw binds when `cmds` has one (an upload submitted on its own, once). Call it before
    /// beginning the pass `record_blits` draws in.
    [[nodiscard]] lx::result<void> prepare_blits(void* command_buffer, const blit_command* cmds,
                                                 unsigned count);
    /// Records `cmds` into the rendering the caller has begun on `command_buffer` (dynamic
    /// rendering) — one colour attachment of `vk_format` (a VkFormat), `width` × `height` —
    /// with the composite shaders in a pipeline made for that format (one per format, cached;
    /// `pipeline_cache` is a VkPipelineCache or null), scissored to `scissor` and each draw's
    /// clip. `encoded`: the attachment holds encoded values (a UI target, ADR-010
    /// §4.5), so texels are not decoded to linear light — tint and opacity scale the encoded
    /// values, as `gl_compositor` and `cpu_compositor::blend` do. Leaves its pipeline and
    /// descriptor set bound: the caller binds its own again.
    ///
    /// Lifetime: on a command buffer that is not this compositor's own frame (a UI renderer's),
    /// the textures' images, views and descriptor sets outlive what this compositor's fences
    /// cover, so each texture recorded there is marked as externally used, and
    /// `forget_texture`, `upload_rgba` over it and `bind_imported` of another image under its
    /// id first call every registered external user's `wait` (`add_external_user`). On this
    /// compositor's own frame (`begin_linear_frame`) its fences cover them, as for
    /// `composite`. The linear format (this compositor's own pass) draws with its own
    /// composite pipeline.
    [[nodiscard]] lx::result<composite_stats> record_blits(void* command_buffer,
                                                           unsigned vk_format, void* pipeline_cache,
                                                           unsigned width, unsigned height,
                                                           const blit_command* cmds, unsigned count,
                                                           lx::rect2i scissor, bool encoded);

    // ── External users and the UI pass (ADR-010 §4.4, §4.11) ──────────────────────

    /// Someone that records this compositor's textures into command buffers of its own (a
    /// `ui_vk_renderer` drawing a stream's `surface` refs through `record_blits`). `wait(user)`
    /// returns once every frame the user submitted is complete — called before a texture such
    /// a frame recorded is destroyed, re-uploaded or re-pointed. `detach(user)`: this
    /// compositor is shutting down (the device is idle; drop the pointer to it).
    struct external_user {
        void* user = nullptr;
        void (*wait)(void* user) = nullptr;
        void (*detach)(void* user) = nullptr;
    };
    static constexpr unsigned k_external_users = 4;
    /// False when `k_external_users` are registered already (the user must then not record
    /// this compositor's textures) or `u` has no `wait`. Registering a user twice is a no-op.
    [[nodiscard]] bool add_external_user(external_user u);
    void remove_external_user(void* user);

    /// The acquires of freshly imported images that the last `prepare_blits` (or
    /// `begin_linear_frame`) recorded did not run: the command buffer holding them was never
    /// submitted (its vkEndCommandBuffer or vkQueueSubmit failed). Marks those images
    /// unacquired again, so the next frame records their acquire.
    void abandon_prepared_blits();

    /// A frame whose UI stream `:ui_vk` records inside this compositor's linear F16 pass
    /// (`ui_vk_renderer::composite`): what `composite` does, split where the UI renderer
    /// records its own work.
    struct linear_frame {
        void* command_buffer = nullptr;
        /// The linear pass `begin_linear_pass` begins: one attachment of this format
        /// (R16G16B16A16_SFLOAT, linear light).
        unsigned vk_format = 0;
        unsigned width = 0;
        unsigned height = 0;
        /// Where the pass draws: the whole target, else `rects[0..rect_count)` — each one
        /// begun with `begin_linear_rect`, then drawn through scissored to it.
        bool full = true;
        const lx::rect2i* rects = nullptr;
        unsigned rect_count = 0;
    };
    /// `composite`'s set-up for `target` — the linear intermediate, the encode pipeline, the
    /// solid texture when `cmds` has a solid draw — then waits for the frame
    /// slot, begins its command buffer and records the acquires of fresh imports. The caller
    /// records its work outside the pass (atlas copies), then `begin_linear_pass`, its draws
    /// (`record_blits` with `vk_format` for surfaces), then `end_linear_frame`; on an
    /// error in between, `abandon_linear_frame`. `region`, `changed`, `previous`: as
    /// `composite_region` (null `region`: the whole target, as `composite`).
    [[nodiscard]] lx::result<linear_frame>
    begin_linear_frame(render_target& target, const blit_command* cmds, unsigned count,
                       const damage_region* region = nullptr,
                       const damage_region* changed = nullptr,
                       const render_target* previous = nullptr);
    /// Begins the linear pass, with the full-target viewport and scissor set. A whole-target
    /// pass is cleared to `clear` (encoded, decoded here as `composite` does); a damage pass
    /// clears each rect as `begin_linear_rect` begins it.
    void begin_linear_pass(lx::color clear);
    /// A damage pass (`linear_frame::full` false): scissors to `rect` and clears it to the
    /// pass's clear colour. Draws for the rect follow. Nothing for a whole-target pass.
    void begin_linear_rect(lx::rect2i rect);
    /// Ends the pass, records the encode pass into the target, ends and submits the command
    /// buffer as `composite` does (the out fence exported when the device can). On failure
    /// the frame is abandoned (its acquires un-marked) and nothing was submitted.
    [[nodiscard]] lx::result<composite_stats> end_linear_frame();
    /// Ends the command buffer unsubmitted and un-marks its acquires.
    void abandon_linear_frame();

    // ── GPU timing ──────────────────────────────────────────────────────────────────

    /// Timestamp queries around each frame's composite and encode passes (`composite`,
    /// `composite_region`, a linear frame). Off by default; off, nothing is recorded or read.
    /// No effect where the queue family has no valid timestamp bits or the device reports no
    /// timestamp period (`gpu_timing_supported`). Render affinity, as every frame call.
    void set_gpu_timing(bool on) { timing_ = on; }
    [[nodiscard]] bool gpu_timing_supported() const { return query_pool_ != nullptr; }
    /// Timed frames read and not yet taken; a newer one past this drops the oldest.
    static constexpr unsigned k_gpu_times = 4;
    /// Never waits: the timed frames whose fences have signalled and that were not taken yet,
    /// oldest first, at most `capacity` (the rest stay for the next call). A frame slot's
    /// times are also read when the slot is reused, which waited for its fence anyway.
    [[nodiscard]] unsigned take_gpu_times(composite_gpu_time* out, unsigned capacity);

    /// Linear intermediates allocated so far. One per target size in use, kept across frames:
    /// a test asserts that outputs of different sizes do not reallocate each other's.
    [[nodiscard]] unsigned linear_allocations() const { return linear_allocations_; }

    /// Copy the target back into tightly packed RGBA8 for golden-image verification.
    /// Synchronous (it waits for the GPU): tests and one-off reads only, never per frame.
    [[nodiscard]] lx::result<void> read_back(const render_target& target, unsigned char* rgba,
                                             unsigned capacity);

    /// Screen capture's read-back slots (one per capture session). Each keeps a persistent,
    /// mapped host-visible buffer of the target's size (B8G8R8A8 rows `width * 4` bytes
    /// apart: wl_shm's ARGB8888/XRGB8888 byte order), a command buffer and a fence — made on
    /// first use, kept while the size fits, so a screencast allocates nothing per frame.
    static constexpr unsigned k_readback_slots = 64;
    /// Render thread: records a copy of `rects` (target pixels; all of it when `count` is
    /// 0) into `slot`'s buffer, at their own place, and submits it without waiting. The
    /// slot's previous read must have been waited for (`read_back_wait`).
    [[nodiscard]] lx::result<void> read_back_async(unsigned slot, const render_target& target,
                                                   const lx::rect2i* rects, unsigned count);
    /// Any thread (the one the caller handed the slot to): waits up to `timeout_ns` for
    /// `slot`'s read to land; its rows, or null when it failed or timed out.
    [[nodiscard]] const unsigned char* read_back_wait(unsigned slot,
                                                      unsigned long long timeout_ns) const;
    /// As `read_back_wait`, for a copy that lands in the client's own dma-buf — no rows
    /// come back (the client owns the buffer), so this waits the slot's fence alone: false
    /// when it failed or timed out.
    [[nodiscard]] bool read_back_wait_fence(unsigned slot, unsigned long long timeout_ns) const;
    /// Render thread: frees `slot` (its capture session ended). Waits for its read first.
    void read_back_free(unsigned slot);

    // ── Screen capture into client dma-bufs ───────────────────────────────────────

    /// A capture client's LINEAR XR24/AR24 dma-buf (what a screencast cycles through),
    /// imported once and kept while the buffer lives (`key`: its wl_buffer's never-reused
    /// id) — its memory bound to a persistent TRANSFER_DST buffer, the LRU table bounded
    /// like `gl_capture`'s.
    static constexpr unsigned k_capture_dmabufs = 32;
    /// Whether the device imports dma-buf memory as buffer memory
    /// (VK_EXT_external_memory_dma_buf): capture offers dma-buf buffers only then.
    [[nodiscard]] bool capture_dmabuf_supported() const { return capture_dmabuf_importable_; }
    /// Imports (or finds) `key`'s buffer; `fd` is borrowed (the caller closes it). The
    /// fourcc must be XR24/AR24 — the formats the capture constraints offer, and this
    /// compositor's scanout byte order, so the copy needs no swizzle.
    [[nodiscard]] lx::result<void> capture_dmabuf_import(unsigned key, int fd, unsigned offset,
                                                         unsigned stride, unsigned width,
                                                         unsigned height, lx::fourcc format,
                                                         unsigned long long modifier);
    /// The wl_buffer behind `key` is gone: its import goes.
    void capture_dmabuf_forget(unsigned key);
    /// Copies `rects` of `src` — at their place less (`dx`, `dy`) — into `key`'s buffer,
    /// each row at the client's stride and the plane's offset, on `slot`'s persistent
    /// command buffer and fence (the slot an shm read of the same session would use; a
    /// session never mixes kinds). The GPU places the rows: no CPU copy, no render-thread
    /// wait. A sync_file signalled once the copy completes — hand it to the client's
    /// readiness — or -1 when the copy already completed (the device exports none: the
    /// submit waited).
    [[nodiscard]] lx::result<int> capture_dmabuf_copy(unsigned slot, unsigned key,
                                                      const render_target& src,
                                                      const lx::rect2i* rects, unsigned count,
                                                      int dx, int dy);
    /// `key`'s buffer filled with opaque black (the lock curtain). As `capture_dmabuf_copy`.
    [[nodiscard]] lx::result<int> capture_dmabuf_fill(unsigned slot, unsigned key);
    /// A window capture's render target (`slot`, the session's, recreated only on a size
    /// change): the window's capture view is composited into it, then read back or copied
    /// like an output's frame. ARGB8888 — a window has alpha where it covers nothing.
    [[nodiscard]] lx::result<void> capture_view_target(render_target& slot, unsigned width,
                                                       unsigned height);
    /// A sync_file signalled once everything the GPU has been submitted so far has
    /// completed — the capture composite of this tick included (a global memory barrier in
    /// a submit of its own orders against all prior submissions on the queue). What the
    /// release fence of the captured window's client buffers follows: the composite's own
    /// out fence cannot serve (its slot semaphore is re-signalled by the next frame, which
    /// invalidates the export), so this runs on a dedicated pair — signalled and exported
    /// here, nowhere else. One at a time (one capture tick's composites); the previous
    /// export is a snapshot that stays valid. -1 when the device exports none.
    [[nodiscard]] lx::result<int> capture_sample_fence();
    /// Read-back and capture buffers created so far: same-size read-backs and an unchanged
    /// window target allocate nothing — tests assert capture stays off the allocation path.
    [[nodiscard]] unsigned readback_allocations() const { return readback_allocations_; }
    /// dma-bufs imported so far (a re-import happens only for an evicted buffer).
    [[nodiscard]] unsigned capture_dmabuf_imports() const { return capture_dmabuf_imports_; }

    // ── Backdrop blur (ext-background-effect-v1) ──────────────────────────────────

    /// Outputs with their own blur cache (the compositor's output slots).
    static constexpr unsigned k_blur_outputs = 16;
    [[nodiscard]] bool supports_blur() const;

    // ── Colour management (wp_color_manager_v1) ───────────────────────────────────

    /// Draws with an active `blit_command::color` are drawn through their transform
    /// (composite_cm.frag, a pipeline of its own made on the first such draw): the device
    /// takes the 160 bytes of push constants it needs. False: such draws are drawn as sRGB.
    [[nodiscard]] bool supports_color_management() const;
    /// As `gl_compositor::begin_blur_frame`: opens output `output`'s blur frame (the next
    /// `composite_region`, or linear frame, of its target), planning it — `damage` may grow,
    /// and the return says whether a region is blurred again, in which case the composite's
    /// region and `changed` go through `isolate_blur` (`damage` already has). A stale region
    /// is blurred inside the frame's own linear pass (the pass is ended, the levels drawn,
    /// the pass resumed), in a pass rect holding its whole footprint; a draw into any other
    /// command buffer skips blur draws. Levels (half the footprint, 16-bit float, a few
    /// images per region) are made on first use.
    [[nodiscard]] bool begin_blur_frame(unsigned output, std::span<const blur_source> sources,
                                        damage_region& damage, int width, int height);
    void end_blur_frame() { blur_current_ = -1; }
    /// As `gl_compositor::isolate_blur`.
    void isolate_blur(damage_region& region) const {
        if (blur_current_ >= 0)
            blur_outputs_[static_cast<unsigned>(blur_current_)].plan.isolate(region);
    }
    /// Frees output `output`'s blur levels (waits for the frames in flight first).
    void release_blur(unsigned output);
    [[nodiscard]] bool blur_in_use(unsigned output) const {
        return output < k_blur_outputs && blur_outputs_[output].used;
    }
    /// Regions blurred so far (each a level 0 and its passes); a cached one drawn again is
    /// not counted. For tests and benchmarks.
    [[nodiscard]] unsigned long long blur_runs() const { return blur_runs_; }

private:
    static constexpr unsigned k_max_textures = 256;

    struct texture_slot {
        unsigned id = 0;
        void* image = nullptr;
        void* view = nullptr;
        void* memory = nullptr;
        void* descriptor_set = nullptr;
        unsigned width = 0;
        unsigned height = 0;
        bool owns_image = false;
        bool layout_ready = false;
        bool used = false;
        /// Recorded by an external user since the last wait for them (`record_blits`).
        bool external_use = false;
    };

    /// Makes `linear_` the linear-light intermediate of this size the composite pass renders
    /// into: the one holding the frame encoded into `previous` (a VkImage) when there is one,
    /// else one kept for this size that no chain continues from, else — for a `chained`
    /// frame, while a slot is free — a new one (a second output of the same size), else
    /// the least recently used of this size, else a new one (`linear_targets_`).
    [[nodiscard]] lx::result<void> ensure_linear_target(unsigned width, unsigned height,
                                                        const void* previous, bool chained);
    /// After the ensure_* calls: where this frame's composite and encode passes draw
    /// (`pass_*`, `encode_*`, see `composite_region`). The intermediate holds no complete
    /// frame until the frame is submitted (`finish_frame`).
    void plan_frame(const render_target& target, const damage_region* region,
                    const damage_region* changed, const render_target* previous, bool chained);
    /// After a successful submit: the target is written, and a chained frame's
    /// intermediate holds it complete. `single_pass` (the frame composited straight into
    /// the target) leaves the intermediate invalidated instead: it holds nothing of the
    /// frame, so nothing continues from it.
    void finish_frame(const render_target& target, bool single_pass = false);
    /// Begins the composite pass on `command_buffer` per the plan: cleared whole, or loaded.
    void begin_composite_pass(void* command_buffer, unsigned width, unsigned height,
                              lx::color clear);
    /// Ends it, and hands the intermediate to the encode pass (SHADER_READ_ONLY_OPTIMAL).
    void end_composite_pass(void* command_buffer);
    /// Records the encode pass into the current target per the plan.
    void record_encode_pass(void* command_buffer, const render_target& target);
    /// Inside a loaded composite pass: clears `rect` to the pass's clear colour and
    /// scissors to it.
    void clear_pass_rect(void* command_buffer, lx::rect2i rect);
    /// `composite` (`chained` false: starts no chain) and `composite_region`.
    [[nodiscard]] lx::result<composite_stats>
    composite_frame(render_target& target, lx::color clear, const blit_command* cmds,
                    unsigned count, const damage_region& region, const damage_region& changed,
                    const render_target* previous, bool chained);
    /// Creates the encode pass and pipeline for a scanout format, reusing them while the
    /// format is unchanged. Recreated on a format change — switching an output between 8
    /// and 10 bits is rare, and caching one of each is not worth the bookkeeping.
    [[nodiscard]] lx::result<void> ensure_encode_pipeline(lx::pixel_format format);
    /// Creates composite_single.frag's pipeline for a scanout format (blending off), on the
    /// same discipline as the encode pipeline's. A failure marks `single_failed_`: eligible
    /// frames keep the intermediate rather than failing.
    [[nodiscard]] lx::result<void> ensure_single_pipeline(lx::pixel_format format);
    struct linear_target;
    void destroy_linear_target(linear_target& t);
    void destroy_encode_pipeline();
    void destroy_single_pipeline();
    /// Whether `composite_frame` may skip the linear intermediate and the encode pass for
    /// this frame: the plan must repaint the whole target (`pass_full_ && encode_full_`),
    /// the clear must survive the two-pass path's decode → F16 store → encode round trip
    /// bit for bit (black, and its alpha F16-exact), and every draw must replace its pixels
    /// untinted from an sRGB source — no destination read, no blur, no colour transform, no
    /// lowered draw. The single pass would otherwise blend against encoded values where the
    /// intermediate path blends in linear light (see composite_single.frag).
    [[nodiscard]] bool single_pass_eligible(lx::color clear, const blit_command* cmds,
                                            unsigned count) const;
    /// Opens the single-pass composite on `target` itself: the whole target, cleared with
    /// the raw (encoded) clear colour — the shader writes what the encode pass would have.
    void begin_single_pass(void* command_buffer, const render_target& target, lx::color clear);
    /// Ends it, leaving the target as the encode pass would (GENERAL, its writes visible).
    void end_single_pass(void* command_buffer, const render_target& target);

    [[nodiscard]] int find_texture(unsigned id) const;
    /// The pipeline layout's sampler set must be bound for every draw, a solid one too (it
    /// never samples it): a 1x1 texture under this reserved id provides one when the frame
    /// has bound no other set yet. Created on the first solid draw.
    static constexpr unsigned k_solid_texture_id = 0xFFFF'FFFEu;
    [[nodiscard]] int alloc_texture(unsigned id);
    void destroy_texture(texture_slot& slot);
    /// Makes `target` the current one (`targets_`).
    void track_target(const render_target& target);
    [[nodiscard]] lx::result<void> create_descriptor(texture_slot& slot);
    /// Made on the first staged upload: never when every upload is a host copy.
    [[nodiscard]] lx::result<void> ensure_staging_ring(unsigned need_bytes);
    /// Submits the recorded slot. When `out_fence_fd` is non-null and the device can
    /// export sync_files, the submit signals a semaphore exported into `*out_fence_fd` and
    /// this returns without waiting — the display controller holds the flip back instead of
    /// the render thread holding the frame back. Falls back to blocking when it cannot.
    [[nodiscard]] lx::result<void> submit_current_slot(bool wait_for_completion,
                                                       int* out_fence_fd = nullptr);
    /// Blocks until every submitted frame slot has completed. Required before destroying
    /// any resource a queued command buffer might reference.
    void wait_all_slots_idle();
    /// Right after the current slot's command buffer was begun: whether this frame is timed
    /// (`set_gpu_timing`), and if so its timestamps reset and the first one written.
    void begin_timing(void* command_buffer);
    /// Timestamp `which` (1: after the composite pass, 2: after the encode pass) of a timed
    /// frame; nothing for an untimed one.
    void write_timestamp(void* command_buffer, unsigned which);
    /// Reads `slot`'s timestamps (its fence has signalled) into `gpu_done_`.
    void read_timing(unsigned slot);

    /// `record_blits`' pipelines, one per attachment format (dynamic rendering: a pipeline
    /// is made for one colour attachment of a format). Fixed: a fifth format evicts the first.
    static constexpr unsigned k_pass_pipelines = 4;
    struct pass_pipeline {
        unsigned format = 0;
        void* pipeline = nullptr;
        /// The same without blending, for `blend_mode::opaque` draws (`opaque_pipeline_`).
        void* opaque_pipeline = nullptr;
        /// The colour-managed pair (`cm_pipeline_`), made on the format's first such draw.
        void* cm_pipeline = nullptr;
        void* cm_opaque_pipeline = nullptr;
    };
    pass_pipeline pass_pipelines_[k_pass_pipelines]{};

    struct blur_level {
        void* image = nullptr;
        void* memory = nullptr;
        void* view = nullptr;
        /// Sampled through the composite layout (the next pass, and level 0 by its draws).
        void* set = nullptr;
        /// Allocated texels (≥ the level's size, rounded up: a resizing region does not
        /// reallocate — and wait for the GPU — every frame).
        int width = 0;
        int height = 0;
    };
    struct blur_entry {
        blur_level levels[k_blur_levels]{};
    };
    struct blur_output {
        blur_planner plan{};
        blur_entry entries[k_max_blur_sources]{};
        bool used = false;
    };
    /// Descriptor sets the pool holds for blur levels, beyond the textures'.
    static constexpr unsigned k_blur_sets = 64;
    /// Records blur draw `cmd` inside the open linear pass on `command_buffer`, scissored to
    /// `area` (∩ clip, visible): its region's level 0, blurred first when it is stale (only
    /// when `own_pass`: this compositor's frame with its pass open, and `area` holds the whole
    /// footprint — culled otherwise, `blur_planner::isolate`). The binding trackers are
    /// reset when the blur ran (the pass was ended and resumed).
    void record_blur(void* command_buffer, const blit_command& cmd, lx::rect2i area,
                     unsigned target_w, unsigned target_h, bool own_pass, void*& bound_pipeline,
                     void*& bound_set, composite_stats& stats);
    [[nodiscard]] bool ensure_blur_pipeline();
    [[nodiscard]] bool ensure_blur_levels(blur_entry& e, lx::rect2i footprint);
    void destroy_blur_entry(blur_entry& e);
    void run_blur(void* command_buffer, const blur_entry& e, lx::rect2i footprint);
    blur_output blur_outputs_[k_blur_outputs]{};
    int blur_current_ = -1;
    unsigned long long blur_runs_ = 0;
    void* blur_pipeline_ = nullptr;
    void* blur_layout_ = nullptr;
    bool blur_failed_ = false;
    unsigned blur_sets_used_ = 0;
    /// The open composite pass's render area: where a pass ended for a blur resumes.
    lx::rect2i pass_area_{};
    /// Records the acquire of every imported image not yet acquired (outside a pass).
    void record_acquires(void* command_buffer);
    /// `sync_atlas`'s upload of one page: `rects` (empty: the whole page) of `view` into
    /// texture `texture_id`, made (or remade at a new size) as an R8 image first.
    [[nodiscard]] lx::result<void> upload_coverage(unsigned texture_id, const atlas_page_view& view,
                                                   std::span<const lx::rect2i> rects);
    /// The atlas `sync_atlas` last uploaded from (compared, never dereferenced).
    const void* atlas_seen_ = nullptr;
    /// Shared by `composite` and `prepare_blits`: the 1×1 texture solid draws bind.
    [[nodiscard]] lx::result<void> ensure_solid_texture(const blit_command* cmds, unsigned count);
    /// Before destroying or rewriting texture `slot`: when an external user recorded it, waits
    /// for every external user (and clears every slot's mark — they are all done).
    void wait_external(const texture_slot& slot);

    external_user external_[k_external_users]{};
    /// Texture slots `record_acquires` marked acquired in the command buffer being recorded.
    std::uint16_t acquired_[k_max_textures]{};
    unsigned acquired_count_ = 0;
    /// The command buffer of a `begin_linear_frame` not yet ended (null: none), its target
    /// and whether its pass is open.
    void* linear_cb_ = nullptr;
    render_target* linear_target_ = nullptr;
    bool linear_pass_open_ = false;

    static constexpr unsigned k_frame_slots = 2;
    static constexpr unsigned k_staging_ring_bytes = 16u * 1024u * 1024u;

    vk_context ctx_{};
    void* pipeline_cache_ = nullptr;
    host_image_copier host_copy_{};
    void* pipeline_ = nullptr;
    /// `pipeline_` with blending off, for `blend_mode::opaque` draws, as GL and CPU draw them:
    /// a source of alpha 1 replaces the destination either way (src·1 + dst·0 is exact), so
    /// the pixels are the same and the destination is not read.
    void* opaque_pipeline_ = nullptr;
    /// composite_cm.frag's pipelines for the linear format (blending, opaque): made on the
    /// first colour-managed draw, never for a desktop without one. `cm_push_` says the
    /// layout's push range holds `quad_push_cm`; `cm_failed_` that making them failed.
    void* cm_pipeline_ = nullptr;
    void* cm_opaque_pipeline_ = nullptr;
    /// composite.frag with `k_lowered` (blending; lowered draws never are opaque), for the
    /// linear format: made on the first coverage or rounded draw, never on a host where
    /// `:ui_vk` draws the stream. `lowered_failed_`: making it failed (such draws skipped).
    void* lowered_pipeline_ = nullptr;
    bool lowered_failed_ = false;
    bool cm_push_ = false;
    bool cm_failed_ = false;
    /// The colour-managed pipeline pair for `format` (the linear format's own, or a pass
    /// pipeline's), made when missing. False when they cannot be made.
    [[nodiscard]] bool ensure_cm_pipelines(unsigned vk_format, void*& blend, void*& opaque);
    void* pipeline_layout_ = nullptr;
    void* descriptor_layout_ = nullptr;
    void* descriptor_pool_ = nullptr;
    void* sampler_ = nullptr;
    void* command_buffers_[k_frame_slots]{};
    void* fences_[k_frame_slots]{};
    /// One binary semaphore per slot, signalled by that slot's submit and exported as a
    /// sync_file for KMS. Per slot rather than one shared: an exported semaphore must not
    /// be re-signalled until the export has been consumed.
    void* slot_semaphores_[k_frame_slots]{};
    bool can_export_fence_ = false;
    unsigned submit_slot_ = 0;

    /// GPU timing: `k_timestamps` per frame slot in one pool, made at `initialize` when the
    /// queue family has valid timestamp bits.
    static constexpr unsigned k_timestamps = 3;
    void* query_pool_ = nullptr;
    unsigned timestamp_bits_ = 0;
    double timestamp_period_ns_ = 0.0;
    bool timing_ = false;
    /// The command buffer recorded for the slot wrote timestamps: set by every frame's
    /// `begin_timing`, cleared by the other recordings of a slot (an upload, a read-back).
    bool slot_timed_[k_frame_slots]{};
    /// Serial of the timed frame submitted in the slot whose times are not read yet; 0: none.
    std::uint64_t slot_serial_[k_frame_slots]{};
    /// Whether the slot's submitted frame was a single-pass composite: its second timestamp
    /// sits at the composite's end (no encode pass recorded), and `read_timing` reports its
    /// encode time as 0 rather than the two writes' one-tick spacing.
    bool slot_single_pass_[k_frame_slots]{};
    std::uint64_t gpu_serial_ = 0;
    composite_gpu_time gpu_done_[k_gpu_times]{};
    unsigned gpu_done_count_ = 0;
    void* staging_buffer_ = nullptr;
    void* staging_memory_ = nullptr;
    unsigned char* staging_mapped_ = nullptr;
    unsigned staging_capacity_ = 0;
    unsigned staging_offset_ = 0;

    /// The render targets drawn into lately (VkImage), and whether each was written: a
    /// double-buffered scanout alternates two per output. A fifth evicts the first, which
    /// is then encoded whole again.
    static constexpr unsigned k_max_targets = 4;
    struct target_slot {
        const void* image = nullptr;
        /// A frame was submitted into it: what it holds outside a region is kept.
        bool written = false;
    };
    target_slot targets_[k_max_targets]{};

    /// Linear-light intermediates. The composite pass blends into one; the encode pass reads
    /// it and writes the scanout buffer. One per target size, so outputs of different sizes
    /// sharing this compositor do not reallocate (and drain the GPU) every time they alternate;
    /// an output's targets share one, which keeps its newest frame (`content`), and a second
    /// output of the same size gets its own while a slot is free. Freed once unused for
    /// `k_linear_idle_frames` frames (an output gone or resized); a fifth size evicts the least
    /// recently used.
    static constexpr unsigned k_linear_targets = 4;
    static constexpr std::uint64_t k_linear_idle_frames = 600;
    struct linear_target {
        void* image = nullptr;
        void* memory = nullptr;
        void* view = nullptr;
        /// The encode pass's set, pointed at `view`. Its own, allocated with the pool: a frame
        /// in flight for one size must not see it re-pointed at another's.
        void* encode_set = nullptr;
        unsigned width = 0;
        unsigned height = 0;
        /// `linear_frame_` of the last frame drawn into it.
        std::uint64_t last_used = 0;
        /// The target (VkImage) the complete frame it holds was encoded into, by a chained
        /// frame; null: nothing continues from it. Unique among the intermediates.
        const void* content = nullptr;
    };
    linear_target linear_targets_[k_linear_targets]{};
    /// The current frame's (`ensure_linear_target`).
    linear_target* linear_ = nullptr;
    std::uint64_t linear_frame_ = 0;
    unsigned linear_allocations_ = 0;

    /// The frame being recorded (`plan_frame`): the composite pass covers the whole target
    /// or `pass_rects_`, the encode pass the whole target or `encode_rects_`. A chained
    /// frame leaves its intermediate continuable (`linear_target::content`).
    bool pass_full_ = true;
    lx::rect2i pass_rects_[k_damage_rects]{};
    unsigned pass_count_ = 0;
    bool encode_full_ = true;
    lx::rect2i encode_rects_[k_damage_rects]{};
    unsigned encode_count_ = 0;
    bool frame_chained_ = false;
    /// The composite pass's clear value (linear light) for `begin_linear_rect`.
    float pass_clear_[4]{};
    /// The current target's `targets_` entry.
    unsigned target_index_ = 0;
    void* encode_pipeline_ = nullptr;
    void* encode_pipeline_layout_ = nullptr;
    void* encode_set_layout_ = nullptr;
    lx::pixel_format encode_format_ = lx::pixel_format::xrgb8888;
    bool encode_ready_ = false;

    /// composite_single.frag's pipeline for `single_format_` (the scanout format, blending
    /// off): made on the first eligible frame, never on a host whose frames all keep the
    /// intermediate. `single_failed_`: making it failed.
    void* single_pipeline_ = nullptr;
    lx::pixel_format single_format_ = lx::pixel_format::xrgb8888;
    bool single_ready_ = false;
    bool single_failed_ = false;

    lx::transfer_function output_transfer_ = lx::transfer_function::srgb;

    texture_slot textures_[k_max_textures]{};

    /// Direct-mapped accelerator over the `textures_` scan, which `composite_frame` runs
    /// per draw: `texture_cache_slot(id)` indexes one (id, slot) pair. A hit — the same id,
    /// still held by that slot — answers without the scan; anything else falls back to the
    /// scan, which re-seeds the entry, so a collision or a stale entry costs a scan, never
    /// a wrong answer. Maintained where the slots are (`alloc_texture`, `destroy_texture`).
    struct texture_cache_entry {
        unsigned id = 0;
        std::uint16_t slot = 0;
    };
    static constexpr unsigned k_texture_cache = 512; // power of two, ≥ 2 × k_max_textures
    [[nodiscard]] static unsigned texture_cache_slot(unsigned id) {
        return (id * 2654435761u) >> 23u & (k_texture_cache - 1u);
    }
    mutable texture_cache_entry texture_cache_[k_texture_cache]{};

    struct readback_slot {
        void* buffer = nullptr;
        void* memory = nullptr;
        unsigned char* mapped = nullptr;
        void* command_buffer = nullptr;
        void* fence = nullptr;
        /// Exportable (SYNC_FD), signalled by a `capture_dmabuf_copy` submit: the exported
        /// sync file is the copy's fence for the client. Null where the device cannot.
        void* semaphore = nullptr;
        unsigned capacity = 0;
        /// A copy was submitted with `fence` and not waited for by render yet.
        bool submitted = false;
    };
    readback_slot readbacks_[k_readback_slots]{};
    /// The synchronous `read_back`'s own slot (debug screenshots, one-off reads): pooled
    /// like the sessions', and apart from them, so a one-off read leaves the frame slots
    /// alone and creates nothing after its first.
    readback_slot sync_read_{};
    /// Whether a TRANSFER_DST buffer's memory may be imported from a dma-buf on this
    /// device (VK_EXT_external_memory_dma_buf): the capability behind capture's dma-buf
    /// buffers.
    bool capture_dmabuf_importable_ = false;
    struct capture_dmabuf {
        unsigned key = 0;
        void* buffer = nullptr;
        void* memory = nullptr;
        unsigned offset = 0;
        unsigned stride = 0;
        unsigned width = 0;
        unsigned height = 0;
        unsigned long long used = 0;
    };
    capture_dmabuf capture_dmabufs_[k_capture_dmabufs]{};
    unsigned long long capture_dmabuf_clock_ = 0;
    unsigned readback_allocations_ = 0;
    unsigned capture_dmabuf_imports_ = 0;
    /// `capture_sample_fence`'s dedicated sync: its own semaphore (exported there and
    /// nowhere else), fence and command buffer (freed once the fence signalled), made on
    /// first use.
    void* sample_semaphore_ = nullptr;
    void* sample_fence_ = nullptr;
    void* sample_command_buffer_ = nullptr;

    /// Makes `rb`'s persistent mapped buffer (`needed` bytes, cached memory where the device
    /// has it), command buffer, fence and — where sync files can be exported — semaphore.
    /// Nothing is created after the first use while the size fits.
    [[nodiscard]] lx::result<void> ensure_readback_buffer(readback_slot& rb, unsigned needed);
    [[nodiscard]] lx::result<void> ensure_readback_sync(readback_slot& rb);
    /// Frees `rb`'s objects (waits for its read first).
    void free_readback_slot(readback_slot& rb);
    /// `key`'s import, or null (the LRU clock not touched).
    [[nodiscard]] capture_dmabuf* find_capture_dmabuf(unsigned key);
    /// Waits out every still-executing capture copy before an import's memory goes: the
    /// import is what keeps the client's dma-buf alive, and a copy still executing would
    /// write into freed memory once it goes. Copies are short and few (one per capture
    /// session), and a buffer is destroyed long after its frame reached the client — these
    /// waits are instants, not stalls.
    void wait_capture_copies();
};

} // namespace lx::gfx

#ifdef LUMEN_HAS_VULKAN

namespace {

/// Mirrors the `quad_push` block in composite.vert/.frag. Field order matters: each vec4
/// sits at a 16-byte-aligned offset, which the layout below satisfies naturally (dst at 0,
/// src_uv at 32, tint at 48, src_bounds at 64, transfer at 80, downsample at 84, uv_dy at
/// 88, solid at 96, radius at 112) for 128 bytes total — inside the 128 every driver
/// guarantees for push constants.
struct quad_push {
    float dst[4]{};
    float target[2]{};
    float opacity = 1.f;
    /// 1: a solid draw — `solid` replaces the sample (`blit_command::solid`); 2: a coverage
    /// draw — `solid` × the sample's red (`blit_command::coverage`).
    float use_solid = 0.f;
    /// The source box as an affine basis in normalized texture coordinates: where the
    /// destination's top-left lands (u, v) and its +x direction (du, dv); `uv_dy` is the +y
    /// direction. Crop, scale and the buffer transform in one (`source_basis_for`).
    float src_uv[4]{0.f, 0.f, 1.f, 0.f};
    float tint[4]{1.f, 1.f, 1.f, 1.f};
    /// Half-texel-inset sampling bounds for `src_uv`: u_lo, v_lo, u_hi, v_hi. The fragment
    /// shader clamps to these so a magnified crop cannot bleed texels from outside the
    /// source rectangle — which is precisely what viewporter must not do.
    float src_bounds[4]{0.f, 0.f, 1.f, 1.f};
    /// Transfer function to decode the sampled texel with. Matches `transfer_slot`.
    int transfer = 1;
    /// 1: the draw shrinks its source, and samples it through the area filter
    /// (`downsample_footprint_for`, downsample.glsl); 0: one bilinear tap.
    int downsample = 0;
    float uv_dy[2]{0.f, 1.f};
    /// Premultiplied, encoded colour of a solid draw.
    float solid[4]{0.f, 0.f, 0.f, 0.f};
    /// A rounded solid's corner radius (`blit_command::corner_radius`); 0: square. After
    /// `solid` so `uv_dy`/`solid` keep the std430 offsets the shaders declare (a lowered
    /// rounded solid is never a shrunken surface draw, so the two never both apply).
    float radius = 0.f;
    /// The output encode (encode.frag's `encode_push.transfer`): only composite_single.frag
    /// reads it, in the pad slot the plain composite leaves undeclared. 1 (sRGB) by default.
    int out_transfer = 1;
    /// Trailing pads: 16-byte total so `quad_push_cm`'s matrix rows stay 16-byte aligned.
    float pad3 = 0.f;
    float pad4 = 0.f;
};
static_assert(sizeof(quad_push) == 128, "quad_push must match composite.vert/.frag");

/// composite_cm.frag's block: `quad_push`, then the colour transform's matrix rows with the
/// power exponent (m0.w), the content peak (m1.w) and the encoded-target flag (m2.w).
struct quad_push_cm {
    quad_push base{};
    float m0[4]{1.f, 0.f, 0.f, 2.2f};
    float m1[4]{0.f, 1.f, 0.f, 1.f};
    float m2[4]{0.f, 0.f, 1.f, 0.f};
};
static_assert(sizeof(quad_push_cm) == 176, "quad_push_cm must match composite_cm.frag");

/// composite_cm.frag's decode selector: 0 ext_linear, 1 sRGB, 2 power, 3 PQ.
[[nodiscard]] inline int color_slot(lx::gfx::color_tf tf) {
    switch (tf) {
    case lx::gfx::color_tf::ext_linear: return 0;
    case lx::gfx::color_tf::power: return 2;
    case lx::gfx::color_tf::st2084_pq: return 3;
    case lx::gfx::color_tf::srgb:
    default: return 1;
    }
}

/// A colour-managed draw's push constants: `base` with the transform of `cmd.color`.
[[nodiscard]] quad_push_cm make_quad_push_cm(const quad_push& base,
                                             const lx::gfx::color_transform& t, bool encoded) {
    quad_push_cm push{};
    push.base = base;
    push.base.transfer = color_slot(t.tf);
    for (unsigned c = 0; c < 3; ++c) {
        push.m0[c] = t.matrix[c];
        push.m1[c] = t.matrix[3 + c];
        push.m2[c] = t.matrix[6 + c];
    }
    push.m0[3] = t.power;
    push.m1[3] = t.peak;
    push.m2[3] = encoded ? 1.f : 0.f;
    return push;
}

/// Mirrors the `encode_push` block in encode.frag.
struct encode_push {
    int transfer = 1;
    float pad0 = 0.f;
    float pad1 = 0.f;
    float pad2 = 0.f;
};

/// Shader-side selector for a transfer function. Must match the `decode` branch order in
/// composite.frag; `lx::transfer_function`'s own values are an independent enum.
[[nodiscard]] inline int transfer_slot(lx::transfer_function tf) {
    switch (tf) {
    case lx::transfer_function::linear: return 0;
    case lx::transfer_function::gamma22: return 2;
    case lx::transfer_function::pq: return 3;
    case lx::transfer_function::hlg: return 4;
    case lx::transfer_function::srgb:
    default: return 1;
    }
}

// sRGB, not UNORM. The shader writes linear light, and an sRGB attachment makes the
// fixed-function blender decode the destination to linear, blend, and re-encode on write —
// which is what makes alpha compositing correct. The DRM fourcc for scanout is unchanged:
// DRM formats carry no transfer function, so KMS still sees ARGB8888.
//
// This is the SDR half of the color pipeline. Wider storage (A2B10G10R10 or RGBA16F, with
// PQ output for HDR) needs a linear intermediate plus an explicit encode pass, because no
// 10-bit format has an sRGB variant for the hardware to encode into.
// The composite always renders here: 16-bit float, linear light. Blending is a weighted
// average of light, so the attachment it blends into has to hold linear values, and 16-bit
// float holds them without banding in the darks the way 8- or 10-bit linear would.
constexpr VkFormat k_linear_format = VK_FORMAT_R16G16B16A16_SFLOAT;

/// Scanout format for a `pixel_format`. UNORM, not sRGB: the encode pass applies the
/// transfer function explicitly, which is the only option at 10 bits and keeps the two
/// depths on one code path.
[[nodiscard]] inline VkFormat vk_scanout_format(lx::pixel_format f) {
    switch (f) {
    case lx::pixel_format::argb2101010:
    case lx::pixel_format::xrgb2101010:
        return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case lx::pixel_format::rgba8888:
        return VK_FORMAT_R8G8B8A8_UNORM;
    default:
        return VK_FORMAT_B8G8R8A8_UNORM;
    }
}

/// The scissors a draw is recorded with: `scissor` (non-empty), or for a draw the
/// visibility pass found partly covered (`blit_command::visible`) each visible rect ∩
/// `scissor` that is not empty. Written to `out`; returns their count (0: nothing to draw).
[[nodiscard]] unsigned visible_scissors(const lx::gfx::blit_command& cmd, lx::rect2i scissor,
                                        VkRect2D out[lx::gfx::k_max_visible_rects]) {
    const auto put = [](VkRect2D& r, int x0, int y0, int x1, int y1) {
        r.offset = {x0, y0};
        r.extent = {static_cast<unsigned>(x1 - x0), static_cast<unsigned>(y1 - y0)};
    };
    if (cmd.visible_count == 0) {
        put(out[0], scissor.x, scissor.y, scissor.x + scissor.width, scissor.y + scissor.height);
        return 1;
    }
    unsigned n = 0;
    for (unsigned k = 0; k < cmd.visible_count && k < lx::gfx::k_max_visible_rects; ++k) {
        const lx::rect2i& v = cmd.visible[k];
        const int x0 = std::max(scissor.x, v.x);
        const int y0 = std::max(scissor.y, v.y);
        const int x1 = std::min(scissor.x + scissor.width, v.x + v.width);
        const int y1 = std::min(scissor.y + scissor.height, v.y + v.height);
        if (x1 > x0 && y1 > y0)
            put(out[n++], x0, y0, x1, y1);
    }
    return n;
}

/// One blit's push constants: destination, the source box as a basis with its half-texel
/// sampling bounds (`tex_w` × `tex_h`: the sampled texture; 0 for a solid draw), tint,
/// opacity and the transfer slot to decode with.
[[nodiscard]] quad_push make_quad_push(const lx::gfx::blit_command& cmd, unsigned tex_w,
                                       unsigned tex_h, unsigned target_w, unsigned target_h,
                                       int transfer) {
    quad_push push{};
    push.dst[0] = static_cast<float>(cmd.dst.x);
    push.dst[1] = static_cast<float>(cmd.dst.y);
    push.dst[2] = static_cast<float>(cmd.dst.width);
    push.dst[3] = static_cast<float>(cmd.dst.height);
    push.target[0] = static_cast<float>(target_w);
    push.target[1] = static_cast<float>(target_h);
    push.opacity = cmd.opacity;
    if (cmd.solid || cmd.coverage) {
        push.use_solid = cmd.coverage ? 2.f : 1.f;
        push.solid[0] = cmd.solid_color.r;
        push.solid[1] = cmd.solid_color.g;
        push.solid[2] = cmd.solid_color.b;
        push.solid[3] = cmd.solid_color.a;
        if (cmd.solid)
            push.radius = cmd.corner_radius_px();
    }

    // Source box in normalized coordinates (empty src: the whole texture), turned by
    // the buffer transform — the same basis the GL backend uses.
    {
        float u0 = 0.f, v0 = 0.f, du = 1.f, dv = 1.f;
        if (tex_w > 0 && tex_h > 0) {
            const float tw = static_cast<float>(tex_w);
            const float th = static_cast<float>(tex_h);
            const lx::rect2f box = lx::gfx::effective_source(cmd.src, tex_w, tex_h);
            u0 = box.x / tw;
            v0 = box.y / th;
            du = box.width / tw;
            dv = box.height / th;
            // Inset by half a texel on each side: linear filtering samples between
            // texel centers, so without this a magnified crop reads its neighbours
            // across the crop edge. Degenerate rects collapse to the center rather than
            // inverting.
            const float half_u = 0.5f / tw;
            const float half_v = 0.5f / th;
            float u_lo = u0 + half_u;
            float v_lo = v0 + half_v;
            float u_hi = u0 + du - half_u;
            float v_hi = v0 + dv - half_v;
            if (u_lo > u_hi) u_lo = u_hi = 0.5f * (u_lo + u_hi);
            if (v_lo > v_hi) v_lo = v_hi = 0.5f * (v_lo + v_hi);
            push.src_bounds[0] = u_lo;
            push.src_bounds[1] = v_lo;
            push.src_bounds[2] = u_hi;
            push.src_bounds[3] = v_hi;
            if (!cmd.solid)
                push.downsample =
                    lx::gfx::downsample_footprint_for(box, cmd.dst, cmd.buffer_xform).active()
                        ? 1
                        : 0;
        }
        const lx::gfx::source_basis b = lx::gfx::source_basis_for(cmd.buffer_xform);
        push.src_uv[0] = u0 + b.origin[0] * du;
        push.src_uv[1] = v0 + b.origin[1] * dv;
        push.src_uv[2] = b.dx[0] * du;
        push.src_uv[3] = b.dx[1] * dv;
        push.uv_dy[0] = b.dy[0] * du;
        push.uv_dy[1] = b.dy[1] * dv;
    }

    push.tint[0] = cmd.tint.r;
    push.tint[1] = cmd.tint.g;
    push.tint[2] = cmd.tint.b;
    push.tint[3] = cmd.tint.a;
    push.transfer = transfer;
        return push;
}

lx::error vk_error(const char* message) {
    return lx::make_error(lx::vulkan_err::device_lost, message);
}

int find_memory_type(VkPhysicalDevice phys, uint32_t type_bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(phys, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
            return static_cast<int>(i);
    }
    return -1;
}

} // namespace

#endif

#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)

namespace {

// glslc -mfmt=c emits a bare C initializer list, so the SPIR-V lives in the binary and
// the compositor never depends on shader files at runtime.
constexpr uint32_t k_composite_vert_spv[] =
#include "shaders/composite.vert.spv.h"
    ;
constexpr uint32_t k_composite_frag_spv[] =
#include "shaders/composite.frag.spv.h"
    ;
constexpr uint32_t k_composite_single_frag_spv[] =
#include "shaders/composite_single.frag.spv.h"
    ;
constexpr uint32_t k_encode_vert_spv[] =
#include "shaders/encode.vert.spv.h"
    ;
constexpr uint32_t k_encode_frag_spv[] =
#include "shaders/encode.frag.spv.h"
    ;
constexpr uint32_t k_blur_frag_spv[] =
#include "shaders/blur.frag.spv.h"
    ;
constexpr uint32_t k_composite_cm_frag_spv[] =
#include "shaders/composite_cm.frag.spv.h"
    ;
    ;

VkShaderModule create_shader(VkDevice dev, const uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule module_handle = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &info, nullptr, &module_handle) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return module_handle;
}

/// One image barrier (synchronization2): a layout transition, or with `from == to` an
/// ordering of the image's accesses alone.
void image_barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to,
                   VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                   VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &dep);
}

/// Begins dynamic rendering into `view` (COLOR_ATTACHMENT_OPTIMAL) over `area`: cleared to
/// `clear` when given, else loaded (`load`) or left undefined.
void begin_rendering(VkCommandBuffer cb, VkImageView view, VkRect2D area,
                     const VkClearValue* clear, bool load) {
    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                   : load ? VK_ATTACHMENT_LOAD_OP_LOAD
                          : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    if (clear)
        color.clearValue = *clear;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = area;
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    vkCmdBeginRendering(cb, &ri);
}

/// The composite pipeline (composite.vert/.frag, premultiplied source-over — or no blending
/// when `blend` is false, for opaque draws — viewport and scissor dynamic) for one colour
/// attachment of `format` (dynamic rendering). Null on failure. `blur` makes the blur passes'
/// pipeline instead (encode.vert's fullscreen triangle, blur.frag; pass `blend` false);
/// `color` the colour-managed one (composite_cm.frag, `quad_push_cm`); `lowered` composite.frag
/// with `k_lowered` set (coverage and rounded solid blits); `single` the single-pass identity
/// composite (composite_single.frag, blending off: eligible frames' draws are all opaque).
VkPipeline create_composite_pipeline(VkDevice dev, VkPipelineLayout pipeline_layout,
                                     VkFormat format, VkPipelineCache cache, bool blend = true,
                                     bool blur = false, bool color = false, bool lowered = false,
                                     bool single = false) {
    VkShaderModule vert =
        blur ? create_shader(dev, k_encode_vert_spv, sizeof(k_encode_vert_spv))
             : create_shader(dev, k_composite_vert_spv, sizeof(k_composite_vert_spv));
    VkShaderModule frag =
        blur    ? create_shader(dev, k_blur_frag_spv, sizeof(k_blur_frag_spv))
        : color ? create_shader(dev, k_composite_cm_frag_spv, sizeof(k_composite_cm_frag_spv))
        : single
            ? create_shader(dev, k_composite_single_frag_spv, sizeof(k_composite_single_frag_spv))
            : create_shader(dev, k_composite_frag_spv, sizeof(k_composite_frag_spv));
    if (!vert || !frag) {
        if (vert)
            vkDestroyShaderModule(dev, vert, nullptr);
        if (frag)
            vkDestroyShaderModule(dev, frag, nullptr);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    const VkBool32 lowered_value = VK_TRUE;
    const VkSpecializationMapEntry lowered_entry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo lowered_info{};
    lowered_info.mapEntryCount = 1;
    lowered_info.pMapEntries = &lowered_entry;
    lowered_info.dataSize = sizeof(VkBool32);
    lowered_info.pData = &lowered_value;
    if (lowered && !blur && !color)
        stages[1].pSpecializationInfo = &lowered_info;

    // Quad corners come from gl_VertexIndex, so there is no vertex input state.
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState attachment_blend{};
    attachment_blend.blendEnable = blend ? VK_TRUE : VK_FALSE;
    attachment_blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment_blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment_blend.colorBlendOp = VK_BLEND_OP_ADD;
    attachment_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment_blend.alphaBlendOp = VK_BLEND_OP_ADD;
    attachment_blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo blend_state{};
    blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend_state.attachmentCount = 1;
    blend_state.pAttachments = &attachment_blend;

    const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                              VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.pNext = &rendering;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vertex_input;
    gpci.pInputAssemblyState = &input_assembly;
    gpci.pViewportState = &viewport_state;
    gpci.pRasterizationState = &raster;
    gpci.pMultisampleState = &multisample;
    gpci.pColorBlendState = &blend_state;
    gpci.pDynamicState = &dynamic;
    gpci.layout = pipeline_layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult pipeline_result =
        vkCreateGraphicsPipelines(dev, cache, 1, &gpci, nullptr, &pipeline);
    vkDestroyShaderModule(dev, vert, nullptr);
    vkDestroyShaderModule(dev, frag, nullptr);
    if (pipeline_result != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return pipeline;
}

} // namespace

#endif

bool lx::gfx::host_image_copier::init(const vk_context& ctx, unsigned vk_format) {
    *this = {};
#ifdef LUMEN_HAS_VULKAN
    if (!ctx.valid() || !ctx.supports_host_image_copy)
        return false;
    auto dev = static_cast<VkDevice>(ctx.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx.physical_device);
    const auto format = static_cast<VkFormat>(vk_format);

    VkFormatProperties3 props3{};
    props3.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3;
    VkFormatProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
    props.pNext = &props3;
    vkGetPhysicalDeviceFormatProperties2(phys, format, &props);
    if (!(props3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT))
        return false;

    // The image as uploads make it, with host transfer added: still supported, and still as
    // fast for the GPU to sample.
    VkPhysicalDeviceImageFormatInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    info.format = format;
    info.type = VK_IMAGE_TYPE_2D;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT;
    VkHostImageCopyDevicePerformanceQueryEXT perf{};
    perf.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_COPY_DEVICE_PERFORMANCE_QUERY_EXT;
    VkImageFormatProperties2 image_props{};
    image_props.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    image_props.pNext = &perf;
    if (vkGetPhysicalDeviceImageFormatProperties2(phys, &info, &image_props) != VK_SUCCESS ||
        perf.optimalDeviceAccess != VK_TRUE)
        return false;

    // The copy writes the image in the layout it is sampled in, so no transition per upload.
    VkImageLayout layouts[64]{};
    VkPhysicalDeviceHostImageCopyPropertiesEXT copy_props{};
    copy_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES_EXT;
    copy_props.copyDstLayoutCount = 64;
    copy_props.pCopyDstLayouts = layouts;
    VkPhysicalDeviceProperties2 dev_props{};
    dev_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    dev_props.pNext = &copy_props;
    vkGetPhysicalDeviceProperties2(phys, &dev_props);
    const std::span dst{layouts, std::min<std::size_t>(copy_props.copyDstLayoutCount, 64)};
    if (std::ranges::find(dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) == dst.end())
        return false;

    auto copy = vkGetDeviceProcAddr(dev, "vkCopyMemoryToImageEXT");
    auto transition = vkGetDeviceProcAddr(dev, "vkTransitionImageLayoutEXT");
    if (!copy || !transition)
        return false;
    device_ = dev;
    copy_ = reinterpret_cast<void*>(copy);
    transition_ = reinterpret_cast<void*>(transition);
    return true;
#else
    (void)ctx;
    (void)vk_format;
    return false;
#endif
}

unsigned lx::gfx::host_image_copier::usage() const {
#ifdef LUMEN_HAS_VULKAN
    return usable() ? static_cast<unsigned>(VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT) : 0u;
#else
    return 0u;
#endif
}

lx::result<void> lx::gfx::host_image_copier::prepare(void* image) const {
#ifdef LUMEN_HAS_VULKAN
    if (!usable() || !image)
        return lx::not_implemented("lx::gfx::host_image_copier::prepare");
    VkHostImageLayoutTransitionInfoEXT t{};
    t.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO_EXT;
    t.image = static_cast<VkImage>(image);
    t.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    t.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    t.subresourceRange.levelCount = 1;
    t.subresourceRange.layerCount = 1;
    const auto fn = reinterpret_cast<PFN_vkTransitionImageLayoutEXT>(transition_);
    if (fn(static_cast<VkDevice>(device_), 1, &t) != VK_SUCCESS)
        return vk_error("vkTransitionImageLayoutEXT failed");
    return {};
#else
    (void)image;
    return lx::not_implemented("lx::gfx::host_image_copier::prepare");
#endif
}

lx::result<void> lx::gfx::host_image_copier::copy(void* image, const void* pixels,
                                                  unsigned row_texels,
                                                  lx::rect2i region) const {
#ifdef LUMEN_HAS_VULKAN
    if (!usable() || !image || !pixels)
        return lx::not_implemented("lx::gfx::host_image_copier::copy");
    if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0)
        return lx::invalid_argument("host_image_copier::copy: empty region");
    VkMemoryToImageCopyEXT r{};
    r.sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY_EXT;
    r.pHostPointer = pixels;
    r.memoryRowLength = row_texels;
    r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    r.imageSubresource.layerCount = 1;
    r.imageOffset = {region.x, region.y, 0};
    r.imageExtent = {static_cast<uint32_t>(region.width), static_cast<uint32_t>(region.height),
                     1};
    VkCopyMemoryToImageInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO_EXT;
    info.dstImage = static_cast<VkImage>(image);
    info.dstImageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    info.regionCount = 1;
    info.pRegions = &r;
    const auto fn = reinterpret_cast<PFN_vkCopyMemoryToImageEXT>(copy_);
    if (fn(static_cast<VkDevice>(device_), &info) != VK_SUCCESS)
        return vk_error("vkCopyMemoryToImageEXT failed");
    return {};
#else
    (void)image;
    (void)pixels;
    (void)row_texels;
    (void)region;
    return lx::not_implemented("lx::gfx::host_image_copier::copy");
#endif
}

lx::gfx::render_target::~render_target() { destroy(); }

lx::gfx::render_target::render_target(render_target&& other) noexcept
    : ctx_{other.ctx_}, image_{other.image_}, memory_{other.memory_}, view_{other.view_},
      width_{other.width_}, height_{other.height_}, format_{other.format_} {
    other.image_ = nullptr;
    other.memory_ = nullptr;
    other.view_ = nullptr;
    other.width_ = 0;
    other.height_ = 0;
}

lx::gfx::render_target& lx::gfx::render_target::operator=(render_target&& other) noexcept {
    if (this == &other)
        return *this;
    destroy();
    ctx_ = other.ctx_;
    image_ = other.image_;
    memory_ = other.memory_;
    view_ = other.view_;
    width_ = other.width_;
    height_ = other.height_;
    format_ = other.format_;
    other.image_ = nullptr;
    other.memory_ = nullptr;
    other.view_ = nullptr;
    other.width_ = 0;
    other.height_ = 0;
    return *this;
}

void lx::gfx::render_target::destroy() {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (dev) {
        if (view_)
            vkDestroyImageView(dev, static_cast<VkImageView>(view_), nullptr);
        if (image_)
            vkDestroyImage(dev, static_cast<VkImage>(image_), nullptr);
        if (memory_)
            vkFreeMemory(dev, static_cast<VkDeviceMemory>(memory_), nullptr);
    }
#endif
    image_ = nullptr;
    memory_ = nullptr;
    view_ = nullptr;
    width_ = 0;
    height_ = 0;
}

lx::result<lx::gfx::render_target> lx::gfx::render_target::create(const vk_context& ctx,
                                                                  unsigned width,
                                                                  unsigned height,
                                                                  lx::pixel_format format) {
#ifdef LUMEN_HAS_VULKAN
    if (!ctx.valid() || width == 0 || height == 0)
        return lx::not_implemented("lx::gfx::render_target::create");

    auto dev = static_cast<VkDevice>(ctx.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx.physical_device);

    // Linear tiling with an exportable allocation: KMS consumes the same memory as a
    // DRM_FORMAT_MOD_LINEAR framebuffer, so no blit or copy sits between the two.
    VkExternalMemoryImageCreateInfo external{};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.pNext = &external;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = vk_scanout_format(format);
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_LINEAR;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    render_target target;
    target.ctx_ = ctx;
    target.width_ = width;
    target.height_ = height;
    target.format_ = format;

    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(dev, &ici, nullptr, &image) != VK_SUCCESS)
        return vk_error("render target vkCreateImage failed");
    target.image_ = image;

    VkMemoryRequirements reqs{};
    vkGetImageMemoryRequirements(dev, image, &reqs);

    const int type_index =
        find_memory_type(phys, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type_index < 0)
        return vk_error("no device-local memory type for render target");

    VkExportMemoryAllocateInfo export_info{};
    export_info.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    export_info.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

    VkMemoryDedicatedAllocateInfo dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = image;
    dedicated.pNext = &export_info;
    // What is scanned out is the last thing an oversubscribed GPU should evict.
    VkMemoryPriorityAllocateInfoEXT priority{};
    priority.sType = VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT;
    priority.priority = 1.f;
    if (ctx.supports_memory_priority)
        export_info.pNext = &priority;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &dedicated;
    mai.allocationSize = reqs.size;
    mai.memoryTypeIndex = static_cast<uint32_t>(type_index);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS)
        return vk_error("render target vkAllocateMemory failed");
    target.memory_ = memory;

    if (vkBindImageMemory(dev, image, memory, 0) != VK_SUCCESS)
        return vk_error("render target vkBindImageMemory failed");

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = vk_scanout_format(target.format_);
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1;
    vci.subresourceRange.layerCount = 1;

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(dev, &vci, nullptr, &view) != VK_SUCCESS)
        return vk_error("render target vkCreateImageView failed");
    target.view_ = view;

    return target;
#else
    (void)ctx;
    (void)width;
    (void)height;
    return lx::not_implemented("lx::gfx::render_target::create");
#endif
}

lx::result<lx::gfx::exported_dmabuf> lx::gfx::render_target::export_dmabuf() const {
#ifdef LUMEN_HAS_VULKAN
    if (!image_ || !memory_)
        return lx::not_implemented("lx::gfx::render_target::export_dmabuf");

    imported_image shim{};
    shim.width = width_;
    shim.height = height_;
    shim.format = static_cast<lx::fourcc>(lx::pixel_format::argb8888);
    shim.vk_image = image_;
    shim.vk_memory = memory_;

    dmabuf_exporter exporter{ctx_.device, ctx_.physical_device};
    return exporter.export_image(shim);
#else
    return lx::not_implemented("lx::gfx::render_target::export_dmabuf");
#endif
}

lx::gfx::vulkan_compositor::~vulkan_compositor() { shutdown(); }

int lx::gfx::vulkan_compositor::find_texture(unsigned id) const {
    if (id == 0)
        return -1;
    const texture_cache_entry& entry = texture_cache_[texture_cache_slot(id)];
    if (entry.id == id && entry.slot < k_max_textures && textures_[entry.slot].used &&
        textures_[entry.slot].id == id)
        return static_cast<int>(entry.slot);
    for (unsigned i = 0; i < k_max_textures; ++i) {
        if (textures_[i].used && textures_[i].id == id) {
            texture_cache_[texture_cache_slot(id)] = {id, static_cast<std::uint16_t>(i)};
            return static_cast<int>(i);
        }
    }
    return -1;
}

int lx::gfx::vulkan_compositor::alloc_texture(unsigned id) {
    if (const int existing = find_texture(id); existing >= 0)
        return existing;
    for (unsigned i = 0; i < k_max_textures; ++i) {
        if (textures_[i].used)
            continue;
        textures_[i] = {};
        textures_[i].id = id;
        textures_[i].used = true;
        texture_cache_[texture_cache_slot(id)] = {id, static_cast<std::uint16_t>(i)};
        return static_cast<int>(i);
    }
    return -1;
}

void lx::gfx::vulkan_compositor::destroy_texture(texture_slot& slot) {
    const unsigned id = slot.id;
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (dev) {
        // Uploads are submitted without waiting, so a queued command buffer may still
        // reference this image. Destroying it first is a use-after-free inside the driver.
        // A UI renderer's frames that recorded it are not covered by those fences.
        wait_external(slot);
        wait_all_slots_idle();
        if (slot.view)
            vkDestroyImageView(dev, static_cast<VkImageView>(slot.view), nullptr);
        if (slot.owns_image && slot.image)
            vkDestroyImage(dev, static_cast<VkImage>(slot.image), nullptr);
        if (slot.owns_image && slot.memory)
            vkFreeMemory(dev, static_cast<VkDeviceMemory>(slot.memory), nullptr);
        if (slot.descriptor_set && descriptor_pool_) {
            auto set = static_cast<VkDescriptorSet>(slot.descriptor_set);
            vkFreeDescriptorSets(dev, static_cast<VkDescriptorPool>(descriptor_pool_), 1, &set);
        }
    }
#endif
    slot = {};
    // Ids are unique among used slots (`alloc_texture` refuses duplicates): a cache entry
    // naming this id pointed at this slot and is gone with it.
    if (id != 0) {
        texture_cache_entry& entry = texture_cache_[texture_cache_slot(id)];
        if (entry.id == id)
            entry = {};
    }
}

void lx::gfx::vulkan_compositor::wait_all_slots_idle() {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return;
    VkFence fences[k_frame_slots]{};
    unsigned count = 0;
    for (unsigned i = 0; i < k_frame_slots; ++i) {
        if (fences_[i])
            fences[count++] = static_cast<VkFence>(fences_[i]);
    }
    if (count > 0)
        (void)vkWaitForFences(dev, count, fences, VK_TRUE, 1'000'000'000ull);
#endif
}

void lx::gfx::vulkan_compositor::begin_timing(void* command_buffer) {
    const unsigned slot = submit_slot_;
    // The slot's next frame decides again what its second timestamp means.
    slot_single_pass_[slot] = false;
    slot_timed_[slot] = timing_ && query_pool_ != nullptr;
#ifdef LUMEN_HAS_VULKAN
    if (!slot_timed_[slot])
        return;
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    auto qp = static_cast<VkQueryPool>(query_pool_);
    vkCmdResetQueryPool(cb, qp, k_timestamps * slot, k_timestamps);
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, k_timestamps * slot);
#else
    (void)command_buffer;
#endif
}

void lx::gfx::vulkan_compositor::write_timestamp(void* command_buffer, unsigned which) {
#ifdef LUMEN_HAS_VULKAN
    const unsigned slot = submit_slot_;
    if (!slot_timed_[slot])
        return;
    // Bottom of pipe: written once everything recorded before it has finished.
    vkCmdWriteTimestamp(static_cast<VkCommandBuffer>(command_buffer),
                        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        static_cast<VkQueryPool>(query_pool_), k_timestamps * slot + which);
#else
    (void)command_buffer;
    (void)which;
#endif
}

void lx::gfx::vulkan_compositor::read_timing(unsigned slot) {
    const std::uint64_t serial = slot_serial_[slot];
    slot_serial_[slot] = 0;
#ifdef LUMEN_HAS_VULKAN
    std::uint64_t ticks[k_timestamps]{};
    // No WAIT bit: the slot's fence has signalled, so the results are available; anything
    // else (VK_NOT_READY, a lost device) drops this frame's time rather than blocking.
    if (!query_pool_ ||
        vkGetQueryPoolResults(static_cast<VkDevice>(ctx_.device),
                              static_cast<VkQueryPool>(query_pool_), k_timestamps * slot,
                              k_timestamps, sizeof ticks, ticks, sizeof ticks[0],
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    const std::uint64_t mask = timestamp_bits_ >= 64 ? ~0ull : ((1ull << timestamp_bits_) - 1ull);
    const auto ns = [&](std::uint64_t from, std::uint64_t to) {
        return static_cast<std::uint64_t>(static_cast<double>((to - from) & mask) *
                                          timestamp_period_ns_);
    };
    if (gpu_done_count_ == k_gpu_times) {
        // Not taken in time: the oldest goes.
        for (unsigned i = 1; i < k_gpu_times; ++i)
            gpu_done_[i - 1] = gpu_done_[i];
        --gpu_done_count_;
    }
    // A single-pass frame recorded no encode pass: its second timestamp sits at the
    // composite's end, and the one-tick spacing between the two writes is not encode work.
    const bool single = slot_single_pass_[slot];
    slot_single_pass_[slot] = false;
    gpu_done_[gpu_done_count_++] = {serial, ns(ticks[0], ticks[1]),
                                    single ? 0 : ns(ticks[1], ticks[2])};
#else
    (void)serial;
#endif
}

unsigned lx::gfx::vulkan_compositor::take_gpu_times(composite_gpu_time* out, unsigned capacity) {
#ifdef LUMEN_HAS_VULKAN
    // Slots whose frame has finished, oldest first. A fence still unsignalled is left for a
    // later call: nothing here waits.
    auto dev = static_cast<VkDevice>(ctx_.device);
    for (unsigned pass = 0; pass < k_frame_slots; ++pass) {
        int oldest = -1;
        for (unsigned i = 0; i < k_frame_slots; ++i)
            if (slot_serial_[i] != 0 &&
                (oldest < 0 || slot_serial_[i] < slot_serial_[static_cast<unsigned>(oldest)]))
                oldest = static_cast<int>(i);
        if (oldest < 0)
            break;
        const auto i = static_cast<unsigned>(oldest);
        if (vkGetFenceStatus(dev, static_cast<VkFence>(fences_[i])) != VK_SUCCESS)
            break; // the queue completes in order: a newer frame is not done either
        read_timing(i);
    }
#endif
    const unsigned n = capacity < gpu_done_count_ ? capacity : gpu_done_count_;
    for (unsigned i = 0; i < n; ++i)
        out[i] = gpu_done_[i];
    for (unsigned i = n; i < gpu_done_count_; ++i)
        gpu_done_[i - n] = gpu_done_[i];
    gpu_done_count_ -= n;
    return n;
}

void lx::gfx::vulkan_compositor::wait_external(const texture_slot& slot) {
    if (!slot.external_use)
        return;
    for (const external_user& u : external_)
        if (u.wait)
            u.wait(u.user);
    for (texture_slot& t : textures_)
        t.external_use = false;
}

bool lx::gfx::vulkan_compositor::add_external_user(external_user u) {
    if (!u.user || !u.wait)
        return false;
    for (const external_user& e : external_)
        if (e.user == u.user)
            return true;
    for (external_user& e : external_)
        if (!e.user) {
            e = u;
            return true;
        }
    return false;
}

void lx::gfx::vulkan_compositor::remove_external_user(void* user) {
    for (external_user& e : external_)
        if (e.user == user && user) {
            // Whatever it recorded is waited for before it goes: it can no longer be asked.
            if (e.wait)
                e.wait(e.user);
            e = {};
        }
}

void lx::gfx::vulkan_compositor::abandon_prepared_blits() {
    for (unsigned i = 0; i < acquired_count_; ++i) {
        texture_slot& t = textures_[acquired_[i]];
        if (t.used && !t.owns_image)
            t.layout_ready = false;
    }
    acquired_count_ = 0;
}

void lx::gfx::vulkan_compositor::forget_texture(unsigned id) {
    if (const int slot = find_texture(id); slot >= 0)
        destroy_texture(textures_[static_cast<unsigned>(slot)]);
}

lx::result<void> lx::gfx::vulkan_compositor::initialize(const vk_context& ctx,
                                                        void* pipeline_cache) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!ctx.valid())
        return lx::not_implemented("lx::gfx::vulkan_compositor::initialize");
    shutdown();
    ctx_ = ctx;
    pipeline_cache_ = pipeline_cache;

    auto dev = static_cast<VkDevice>(ctx_.device);

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;

    VkSampler sampler = VK_NULL_HANDLE;
    if (vkCreateSampler(dev, &sci, nullptr, &sampler) != VK_SUCCESS)
        return vk_error("vkCreateSampler failed");
    sampler_ = sampler;

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dlci{};
    dlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dlci.bindingCount = 1;
    dlci.pBindings = &binding;

    VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(dev, &dlci, nullptr, &descriptor_layout) != VK_SUCCESS)
        return vk_error("vkCreateDescriptorSetLayout failed");
    descriptor_layout_ = descriptor_layout;

    // One set per texture, allocated on registration and reused: the frame path must not
    // create or destroy descriptor objects.
    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_size.descriptorCount = k_max_textures + k_linear_targets + k_blur_sets;

    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    // + the encode pass's sets, + blur levels' (made on first use).
    dpci.maxSets = k_max_textures + k_linear_targets + k_blur_sets;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &pool_size;

    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(dev, &dpci, nullptr, &descriptor_pool) != VK_SUCCESS)
        return vk_error("vkCreateDescriptorPool failed");
    descriptor_pool_ = descriptor_pool;

    // The encode pass samples one image — a linear intermediate — so it needs its own
    // layout and one set per intermediate, allocated once here and pointed at it when the
    // intermediate is made.
    VkDescriptorSetLayout encode_layout = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(dev, &dlci, nullptr, &encode_layout) != VK_SUCCESS)
        return vk_error("encode vkCreateDescriptorSetLayout failed");
    encode_set_layout_ = encode_layout;

    VkDescriptorSetLayout encode_layouts[k_linear_targets]{};
    for (VkDescriptorSetLayout& l : encode_layouts)
        l = encode_layout;
    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = descriptor_pool;
    dsai.descriptorSetCount = k_linear_targets;
    dsai.pSetLayouts = encode_layouts;

    VkDescriptorSet encode_sets[k_linear_targets]{};
    if (vkAllocateDescriptorSets(dev, &dsai, encode_sets) != VK_SUCCESS)
        return vk_error("encode vkAllocateDescriptorSets failed");
    for (unsigned i = 0; i < k_linear_targets; ++i)
        linear_targets_[i].encode_set = encode_sets[i];

    // Room for a colour-managed draw's block (`quad_push_cm`) where the device has it: one
    // layout for both, so switching between the pipelines keeps sets and push state bound.
    // An ordinary draw still pushes its 112 bytes.
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(static_cast<VkPhysicalDevice>(ctx_.physical_device), &props);
        cm_push_ = props.limits.maxPushConstantsSize >= sizeof(quad_push_cm);
    }
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push_range.offset = 0;
    push_range.size = cm_push_ ? sizeof(quad_push_cm) : sizeof(quad_push);

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &descriptor_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &push_range;

    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(dev, &plci, nullptr, &pipeline_layout) != VK_SUCCESS)
        return vk_error("vkCreatePipelineLayout failed");
    pipeline_layout_ = pipeline_layout;

    const auto cache = static_cast<VkPipelineCache>(pipeline_cache_);
    VkPipeline pipeline =
        create_composite_pipeline(dev, pipeline_layout, k_linear_format, cache);
    if (!pipeline)
        return vk_error("composite pipeline creation failed");
    pipeline_ = pipeline;
    VkPipeline opaque_pipeline =
        create_composite_pipeline(dev, pipeline_layout, k_linear_format, cache, false);
    if (!opaque_pipeline)
        return vk_error("composite pipeline creation failed");
    opaque_pipeline_ = opaque_pipeline;

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = static_cast<VkCommandPool>(ctx_.command_pool);
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = k_frame_slots;

    VkCommandBuffer command_buffers[k_frame_slots]{};
    if (vkAllocateCommandBuffers(dev, &cbai, command_buffers) != VK_SUCCESS)
        return vk_error("vkAllocateCommandBuffers failed");
    for (unsigned i = 0; i < k_frame_slots; ++i)
        command_buffers_[i] = command_buffers[i];

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (unsigned i = 0; i < k_frame_slots; ++i) {
        VkFence fence = VK_NULL_HANDLE;
        if (vkCreateFence(dev, &fci, nullptr, &fence) != VK_SUCCESS)
            return vk_error("vkCreateFence failed");
        fences_[i] = fence;
    }

    // Exportable semaphores turn the frame's completion into a sync_file KMS can wait on,
    // which is what lets the render thread stop blocking on the GPU. Optional: a device
    // without the extension falls back to waiting, which is correct but serialises the CPU
    // against the GPU every frame.
    can_export_fence_ = ctx_.supports_external_semaphore_fd;
    if (can_export_fence_) {
        VkExportSemaphoreCreateInfo export_info{};
        export_info.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        export_info.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;

        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        sem_ci.pNext = &export_info;

        for (unsigned i = 0; i < k_frame_slots; ++i) {
            VkSemaphore sem = VK_NULL_HANDLE;
            if (vkCreateSemaphore(dev, &sem_ci, nullptr, &sem) != VK_SUCCESS) {
                // Not fatal — drop back to the blocking path rather than failing startup.
                can_export_fence_ = false;
                break;
            }
            slot_semaphores_[i] = sem;
        }
    }

    // GPU timing (`set_gpu_timing`): one pool for every slot's timestamps, made once here.
    // Optional: without timestamp bits on the queue family, frames are simply not timed.
    {
        auto phys = static_cast<VkPhysicalDevice>(ctx_.physical_device);
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(phys, &props);
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(phys, &families, nullptr);
        VkQueueFamilyProperties family_props[16]{};
        families = families > 16 ? 16 : families;
        vkGetPhysicalDeviceQueueFamilyProperties(phys, &families, family_props);
        timestamp_bits_ =
            ctx_.queue_family < families ? family_props[ctx_.queue_family].timestampValidBits : 0u;
        timestamp_period_ns_ = static_cast<double>(props.limits.timestampPeriod);
        if (timestamp_bits_ > 0 && timestamp_period_ns_ > 0.0) {
            VkQueryPoolCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qci.queryCount = k_timestamps * k_frame_slots;
            VkQueryPool qp = VK_NULL_HANDLE;
            if (vkCreateQueryPool(dev, &qci, nullptr, &qp) == VK_SUCCESS)
                query_pool_ = qp;
        }
    }

    // Uploads write shm textures from the host when the device can; the staging ring then
    // never exists.
    host_copy_.init(ctx_, static_cast<unsigned>(VK_FORMAT_R8G8B8A8_UNORM));

    // Screen capture's dma-buf copies: whether a TRANSFER_DST buffer's memory may be
    // imported from a dma-buf on this device. Without it the capability stays off and
    // capture offers shm buffers only.
    {
        VkPhysicalDeviceExternalBufferInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
        VkExternalBufferProperties props{};
        props.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES;
        vkGetPhysicalDeviceExternalBufferProperties(
            static_cast<VkPhysicalDevice>(ctx_.physical_device), &info, &props);
        capture_dmabuf_importable_ = (props.externalMemoryProperties.externalMemoryFeatures &
                                      VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0;
    }

    return {};
#else
    (void)ctx;
    return lx::not_implemented("lx::gfx::vulkan_compositor::initialize");
#endif
}

void lx::gfx::vulkan_compositor::shutdown() {
    // External users drop their pointer to this compositor (whatever they submitted is waited
    // for below, with the device).
    for (external_user& e : external_) {
        if (e.detach)
            e.detach(e.user);
        e = {};
    }
    acquired_count_ = 0;
    linear_cb_ = nullptr;
    linear_target_ = nullptr;
    linear_pass_open_ = false;
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (dev) {
        vkDeviceWaitIdle(dev);
        for (unsigned i = 0; i < k_max_textures; ++i) {
            if (textures_[i].used)
                destroy_texture(textures_[i]);
        }
        for (unsigned i = 0; i < k_frame_slots; ++i) {
            if (fences_[i])
                vkDestroyFence(dev, static_cast<VkFence>(fences_[i]), nullptr);
            if (command_buffers_[i]) {
                auto cb = static_cast<VkCommandBuffer>(command_buffers_[i]);
                vkFreeCommandBuffers(dev, static_cast<VkCommandPool>(ctx_.command_pool), 1, &cb);
            }
        }
        if (staging_memory_) {
            if (staging_mapped_)
                vkUnmapMemory(dev, static_cast<VkDeviceMemory>(staging_memory_));
            vkFreeMemory(dev, static_cast<VkDeviceMemory>(staging_memory_), nullptr);
        }
        if (staging_buffer_)
            vkDestroyBuffer(dev, static_cast<VkBuffer>(staging_buffer_), nullptr);
        for (unsigned i = 0; i < k_frame_slots; ++i) {
            if (slot_semaphores_[i])
                vkDestroySemaphore(dev, static_cast<VkSemaphore>(slot_semaphores_[i]), nullptr);
            slot_semaphores_[i] = nullptr;
        }
        can_export_fence_ = false;
        if (query_pool_)
            vkDestroyQueryPool(dev, static_cast<VkQueryPool>(query_pool_), nullptr);
        query_pool_ = nullptr;
        for (unsigned i = 0; i < k_frame_slots; ++i) {
            slot_timed_[i] = false;
            slot_serial_[i] = 0;
        }
        gpu_done_count_ = 0;
        for (unsigned i = 0; i < k_readback_slots; ++i)
            read_back_free(i);
        free_readback_slot(sync_read_);
        if (sample_fence_) {
            auto fence = static_cast<VkFence>(sample_fence_);
            (void)vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull);
            vkDestroyFence(dev, fence, nullptr);
            sample_fence_ = nullptr;
        }
        if (sample_command_buffer_) {
            auto cb = static_cast<VkCommandBuffer>(sample_command_buffer_);
            vkFreeCommandBuffers(dev, static_cast<VkCommandPool>(ctx_.command_pool), 1, &cb);
            sample_command_buffer_ = nullptr;
        }
        if (sample_semaphore_) {
            vkDestroySemaphore(dev, static_cast<VkSemaphore>(sample_semaphore_), nullptr);
            sample_semaphore_ = nullptr;
        }
        for (capture_dmabuf& d : capture_dmabufs_) {
            if (d.memory)
                vkFreeMemory(dev, static_cast<VkDeviceMemory>(d.memory), nullptr);
            if (d.buffer)
                vkDestroyBuffer(dev, static_cast<VkBuffer>(d.buffer), nullptr);
            d = {};
        }
        capture_dmabuf_importable_ = false;
        capture_dmabuf_clock_ = 0;

        for (unsigned o = 0; o < k_blur_outputs; ++o)
            release_blur(o);
        blur_current_ = -1;
        if (blur_pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(blur_pipeline_), nullptr);
        blur_pipeline_ = nullptr;
        if (blur_layout_)
            vkDestroyPipelineLayout(dev, static_cast<VkPipelineLayout>(blur_layout_), nullptr);
        blur_layout_ = nullptr;
        blur_failed_ = false;

        destroy_encode_pipeline();
        destroy_single_pipeline();
        single_failed_ = false;
        for (linear_target& t : linear_targets_) {
            destroy_linear_target(t);
            t.encode_set = nullptr; // freed with the pool below
        }
        linear_ = nullptr;
        if (encode_set_layout_)
            vkDestroyDescriptorSetLayout(dev, static_cast<VkDescriptorSetLayout>(encode_set_layout_),
                                         nullptr);
        encode_set_layout_ = nullptr;

        for (pass_pipeline& p : pass_pipelines_) {
            if (p.pipeline)
                vkDestroyPipeline(dev, static_cast<VkPipeline>(p.pipeline), nullptr);
            if (p.opaque_pipeline)
                vkDestroyPipeline(dev, static_cast<VkPipeline>(p.opaque_pipeline), nullptr);
            if (p.cm_pipeline)
                vkDestroyPipeline(dev, static_cast<VkPipeline>(p.cm_pipeline), nullptr);
            if (p.cm_opaque_pipeline)
                vkDestroyPipeline(dev, static_cast<VkPipeline>(p.cm_opaque_pipeline), nullptr);
        }
        if (pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(pipeline_), nullptr);
        if (opaque_pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(opaque_pipeline_), nullptr);
        if (lowered_pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(lowered_pipeline_), nullptr);
        if (cm_pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(cm_pipeline_), nullptr);
        if (cm_opaque_pipeline_)
            vkDestroyPipeline(dev, static_cast<VkPipeline>(cm_opaque_pipeline_), nullptr);
        if (pipeline_layout_)
            vkDestroyPipelineLayout(dev, static_cast<VkPipelineLayout>(pipeline_layout_),
                                    nullptr);
        if (descriptor_pool_)
            vkDestroyDescriptorPool(dev, static_cast<VkDescriptorPool>(descriptor_pool_),
                                    nullptr);
        if (descriptor_layout_)
            vkDestroyDescriptorSetLayout(
                dev, static_cast<VkDescriptorSetLayout>(descriptor_layout_), nullptr);
        if (sampler_)
            vkDestroySampler(dev, static_cast<VkSampler>(sampler_), nullptr);
    }
#endif
    for (target_slot& t : targets_)
        t = {};
    for (unsigned i = 0; i < k_frame_slots; ++i) {
        fences_[i] = nullptr;
        command_buffers_[i] = nullptr;
    }
    staging_buffer_ = nullptr;
    staging_memory_ = nullptr;
    staging_mapped_ = nullptr;
    staging_capacity_ = 0;
    staging_offset_ = 0;
    submit_slot_ = 0;
    pipeline_ = nullptr;
    opaque_pipeline_ = nullptr;
    lowered_pipeline_ = nullptr;
    lowered_failed_ = false;
    cm_pipeline_ = nullptr;
    cm_opaque_pipeline_ = nullptr;
    cm_push_ = false;
    cm_failed_ = false;
    for (pass_pipeline& p : pass_pipelines_)
        p = {};
    pipeline_layout_ = nullptr;
    descriptor_pool_ = nullptr;
    descriptor_layout_ = nullptr;
    sampler_ = nullptr;
    pipeline_cache_ = nullptr;
    host_copy_ = {};
    ctx_ = {};
}

lx::result<void> lx::gfx::vulkan_compositor::create_descriptor(texture_slot& slot) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto layout = static_cast<VkDescriptorSetLayout>(descriptor_layout_);
    if (!dev || !layout || !descriptor_pool_ || !slot.view)
        return lx::not_implemented("lx::gfx::vulkan_compositor::create_descriptor");

    if (!slot.descriptor_set) {
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = static_cast<VkDescriptorPool>(descriptor_pool_);
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(dev, &dsai, &set) != VK_SUCCESS)
            return vk_error("vkAllocateDescriptorSets failed");
        slot.descriptor_set = set;
    }

    VkDescriptorImageInfo image_info{};
    image_info.sampler = static_cast<VkSampler>(sampler_);
    image_info.imageView = static_cast<VkImageView>(slot.view);
    image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = static_cast<VkDescriptorSet>(slot.descriptor_set);
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    return {};
#else
    (void)slot;
    return lx::not_implemented("lx::gfx::vulkan_compositor::create_descriptor");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::bind_imported(const imported_image& image) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::bind_imported");
    if (!image.vk_image || image.image_id == 0) {
        return lx::make_error(lx::vulkan_err::import_failed,
                              "bind_imported without a Vulkan image");
    }

    const int index = alloc_texture(image.image_id);
    if (index < 0) {
        return lx::make_error(lx::vulkan_err::import_failed, "texture table full");
    }
    auto& slot = textures_[static_cast<unsigned>(index)];
    if (slot.image == image.vk_image && slot.view)
        return {};

    auto dev = static_cast<VkDevice>(ctx_.device);
    if (slot.view) {
        // The view and the descriptor set are re-pointed: a UI renderer's frame that recorded
        // them must be done first.
        wait_external(slot);
        vkDestroyImageView(dev, static_cast<VkImageView>(slot.view), nullptr);
        slot.view = nullptr;
    }

    slot.image = image.vk_image;
    slot.memory = image.vk_memory;
    slot.width = image.width;
    slot.height = image.height;
    slot.owns_image = false;
    slot.layout_ready = false;

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = static_cast<VkImage>(slot.image);
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = image.format == static_cast<lx::fourcc>(lx::pixel_format::rgba8888)
                     ? VK_FORMAT_R8G8B8A8_UNORM
                     : VK_FORMAT_B8G8R8A8_UNORM;
    // XRGB's fourth byte is undefined, not transparency: sample it as one, as GL does.
    if (image.format == static_cast<lx::fourcc>(lx::pixel_format::xrgb8888))
        vci.components.a = VK_COMPONENT_SWIZZLE_ONE;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1;
    vci.subresourceRange.layerCount = 1;

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(dev, &vci, nullptr, &view) != VK_SUCCESS)
        return vk_error("imported image vkCreateImageView failed");
    slot.view = view;

    return create_descriptor(slot);
#else
    (void)image;
    return lx::not_implemented("lx::gfx::vulkan_compositor::bind_imported");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::upload_rgba(unsigned texture_id, unsigned width,
                                                          unsigned height,
                                                          const unsigned char* rgba,
                                                          lx::rect2i region,
                                                          std::span<const lx::rect2i> rects) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::upload_rgba");
    if (texture_id == 0 || width == 0 || height == 0 || !rgba) {
        return lx::invalid_argument("upload_rgba with empty source");
    }
    const lx::rect2i full{0, 0, static_cast<int>(width), static_cast<int>(height)};
    const lx::rect2i area = region.width > 0 && region.height > 0 ? region : full;
    if (area.x < 0 || area.y < 0 || area.x + area.width > full.width ||
        area.y + area.height > full.height) {
        return lx::invalid_argument("upload_rgba region outside the image");
    }
    if (rects.empty())
        rects = {&area, 1};
    for (const lx::rect2i& r : rects) {
        if (r.width <= 0 || r.height <= 0 || r.x < area.x || r.y < area.y ||
            r.x + r.width > area.x + area.width || r.y + r.height > area.y + area.height) {
            return lx::invalid_argument("upload_rgba rect outside its region");
        }
    }
    const std::size_t src_stride = static_cast<std::size_t>(area.width) * 4u;
    const auto source = [&](const lx::rect2i& r) {
        return rgba + static_cast<std::size_t>(r.y - area.y) * src_stride +
               static_cast<std::size_t>(r.x - area.x) * 4u;
    };

    // Present no longer blocks, so the frame this reads may still be in flight. Read-back
    // is for tests and screenshots and is explicitly not on the frame path, so waiting here
    // is the right trade — the alternative is a barrier against work the caller cannot see.
    wait_all_slots_idle();

    auto dev = static_cast<VkDevice>(ctx_.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx_.physical_device);

    const int index = alloc_texture(texture_id);
    if (index < 0) {
        return lx::make_error(lx::vulkan_err::import_failed, "texture table full");
    }
    auto& slot = textures_[static_cast<unsigned>(index)];
    // The copy below rewrites an image a UI renderer's frame may still sample.
    wait_external(slot);

    // Reallocate only on a size change; a resizing client is rare, a redrawing one is not.
    if (slot.image && (slot.width != width || slot.height != height)) {
        const unsigned keep_id = slot.id;
        destroy_texture(slot);
        slot.id = keep_id;
        slot.used = true;
    }

    if (!slot.image) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {width, height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    static_cast<VkImageUsageFlags>(host_copy_.usage());
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImage image = VK_NULL_HANDLE;
        if (vkCreateImage(dev, &ici, nullptr, &image) != VK_SUCCESS)
            return vk_error("shm texture vkCreateImage failed");

        VkMemoryRequirements reqs{};
        vkGetImageMemoryRequirements(dev, image, &reqs);
        const int type_index =
            find_memory_type(phys, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (type_index < 0) {
            vkDestroyImage(dev, image, nullptr);
            return vk_error("no device-local memory type for shm texture");
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = static_cast<uint32_t>(type_index);

        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
            vkDestroyImage(dev, image, nullptr);
            return vk_error("shm texture vkAllocateMemory failed");
        }
        if (vkBindImageMemory(dev, image, memory, 0) != VK_SUCCESS) {
            vkFreeMemory(dev, memory, nullptr);
            vkDestroyImage(dev, image, nullptr);
            return vk_error("shm texture vkBindImageMemory failed");
        }

        slot.image = image;
        slot.memory = memory;
        slot.width = width;
        slot.height = height;
        slot.owns_image = true;
        slot.layout_ready = false;

        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1;
        vci.subresourceRange.layerCount = 1;

        VkImageView view = VK_NULL_HANDLE;
        if (vkCreateImageView(dev, &vci, nullptr, &view) != VK_SUCCESS)
            return vk_error("shm texture vkCreateImageView failed");
        slot.view = view;

        if (auto described = create_descriptor(slot); !described)
            return described.get_error();
    }

    if (host_copy_.usable()) {
        // Every frame that could sample the image is complete (waited for above): the host
        // writes it in place — no staging copy of the pixels, no queue copy, no submit.
        if (!slot.layout_ready) {
            if (auto prepared = host_copy_.prepare(slot.image); !prepared)
                return prepared.get_error();
            slot.layout_ready = true;
        }
        for (const lx::rect2i& r : rects) {
            if (auto copied = host_copy_.copy(slot.image, source(r),
                                              static_cast<unsigned>(area.width), r);
                !copied)
                return copied.get_error();
        }
        return {};
    }

    if (auto staged = ensure_staging_ring(k_staging_ring_bytes); !staged)
        return staged.get_error();
    // Every submission is complete (waited for above), so nothing reads the ring: this
    // upload has all of it. One larger than the ring — a HiDPI background or fullscreen shm
    // window, 23 MiB at 3200x1800 — goes in row bands, a submission each, waited for
    // before the ring is rewritten; a damaged line is one band.
    staging_offset_ = 0;

    const bool whole = rects.size() == 1 && rects[0].x == 0 && rects[0].y == 0 &&
                       rects[0].width == full.width && rects[0].height == full.height;
    // A whole-image write need not keep the old content; a partial one must.
    VkImageLayout from = slot.layout_ready && !whole ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                     : VK_IMAGE_LAYOUT_UNDEFINED;
    constexpr unsigned k_band_copies = 32;
    VkBufferImageCopy copies[k_band_copies]{};
    unsigned count = 0;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    const auto image = static_cast<VkImage>(slot.image);

    const auto begin_band = [&]() -> lx::result<void> {
        cb = static_cast<VkCommandBuffer>(command_buffers_[submit_slot_]);
        auto fence = static_cast<VkFence>(fences_[submit_slot_]);
        // Fences start signaled, so the first use of each slot does not block.
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return vk_error("vkWaitForFences timed out reclaiming upload slot");
        vkResetFences(dev, 1, &fence);
        vkResetCommandBuffer(cb, 0);
        slot_timed_[submit_slot_] = false; // an upload is not a frame
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &begin);
        image_barrier(cb, image, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT);
        return {};
    };
    // `wait`: the next band rewrites the ring from its start, so this one must have read it.
    const auto end_band = [&](bool wait) -> lx::result<void> {
        if (count > 0)
            vkCmdCopyBufferToImage(cb, static_cast<VkBuffer>(staging_buffer_), image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, copies);
        image_barrier(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        vkEndCommandBuffer(cb);
        count = 0;
        cb = VK_NULL_HANDLE;
        // Later bands keep what this one wrote.
        from = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (auto submitted = submit_current_slot(wait); !submitted)
            return submitted.get_error();
        if (wait)
            staging_offset_ = 0;
        return {};
    };

    for (const lx::rect2i& r : rects) {
        const std::size_t row_bytes = static_cast<std::size_t>(r.width) * 4u;
        if (row_bytes > staging_capacity_)
            return lx::make_error(lx::vulkan_err::import_failed, "upload row exceeds staging ring");
        const unsigned char* src = source(r);
        int y = r.y;
        while (y < r.y + r.height) {
            if (!cb) {
                if (auto begun = begin_band(); !begun)
                    return begun.get_error();
            }
            const std::size_t free_bytes =
                staging_offset_ < staging_capacity_ ? staging_capacity_ - staging_offset_ : 0;
            const int rows = static_cast<int>(
                std::min<std::size_t>(free_bytes / row_bytes, static_cast<std::size_t>(r.y + r.height - y)));
            if (rows == 0 || count == k_band_copies) {
                if (auto ended = end_band(true); !ended)
                    return ended.get_error();
                continue;
            }
            unsigned char* dst = staging_mapped_ + staging_offset_;
            if (row_bytes == src_stride) {
                std::memcpy(dst, src, row_bytes * static_cast<std::size_t>(rows));
            } else {
                for (int i = 0; i < rows; ++i)
                    std::memcpy(dst + row_bytes * static_cast<std::size_t>(i),
                                src + src_stride * static_cast<std::size_t>(i), row_bytes);
            }
            VkBufferImageCopy& c = copies[count++];
            c = {};
            c.bufferOffset = staging_offset_;
            c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            c.imageSubresource.layerCount = 1;
            c.imageOffset = {r.x, y, 0};
            c.imageExtent = {static_cast<uint32_t>(r.width), static_cast<uint32_t>(rows), 1};
            staging_offset_ = static_cast<unsigned>(
                (staging_offset_ + row_bytes * static_cast<std::size_t>(rows) + 255u) & ~std::size_t{255});
            src += src_stride * static_cast<std::size_t>(rows);
            y += rows;
        }
    }
    if (cb) {
        if (auto ended = end_band(false); !ended)
            return ended.get_error();
    }

    slot.layout_ready = true;
    return {};
#else
    (void)texture_id;
    (void)width;
    (void)height;
    (void)rgba;
    (void)region;
    (void)rects;
    return lx::not_implemented("lx::gfx::vulkan_compositor::upload_rgba");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::sync_atlas(atlas& a) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::sync_atlas");
    const bool fresh_atlas = atlas_seen_ != &a;
    atlas_seen_ = &a;
    for (unsigned p = 0; p < k_atlas_r8_pages; ++p) {
        const atlas_page_view view = a.page(p);
        if (!view.valid() || view.format != atlas_format::r8)
            continue;
        const int index = find_texture(atlas_page_texture(p));
        const bool whole = fresh_atlas || a.dirty_full(p) || index < 0 ||
                           textures_[static_cast<unsigned>(index)].width != view.size;
        const std::span<const lx::rect2i> dirty = a.dirty_rects(p);
        if (!whole && dirty.empty())
            continue;
        if (auto up = upload_coverage(atlas_page_texture(p), view,
                                      whole ? std::span<const lx::rect2i>{} : dirty);
            !up)
            return up.get_error();
        a.clear_dirty(p);
    }
    return {};
#else
    (void)a;
    return lx::not_implemented("lx::gfx::vulkan_compositor::sync_atlas");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::upload_coverage(unsigned texture_id,
                                                             const atlas_page_view& view,
                                                             std::span<const lx::rect2i> rects) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx_.physical_device);
    // Every frame that may sample the page is complete before it is written (and the staging
    // ring is free from the start).
    wait_all_slots_idle();
    const int index = alloc_texture(texture_id);
    if (index < 0)
        return lx::make_error(lx::vulkan_err::import_failed, "texture table full");
    auto& slot = textures_[static_cast<unsigned>(index)];
    wait_external(slot);
    if (slot.image && slot.width != view.size) {
        destroy_texture(slot);
        slot.id = texture_id;
        slot.used = true;
    }
    if (!slot.image) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8_UNORM;
        ici.extent = {view.size, view.size, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        if (vkCreateImage(dev, &ici, nullptr, &image) != VK_SUCCESS)
            return vk_error("atlas page vkCreateImage failed");
        VkMemoryRequirements reqs{};
        vkGetImageMemoryRequirements(dev, image, &reqs);
        const int type_index =
            find_memory_type(phys, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (type_index < 0) {
            vkDestroyImage(dev, image, nullptr);
            return vk_error("no device-local memory type for an atlas page");
        }
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = static_cast<uint32_t>(type_index);
        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
            vkDestroyImage(dev, image, nullptr);
            return vk_error("atlas page vkAllocateMemory failed");
        }
        if (vkBindImageMemory(dev, image, memory, 0) != VK_SUCCESS) {
            vkFreeMemory(dev, memory, nullptr);
            vkDestroyImage(dev, image, nullptr);
            return vk_error("atlas page vkBindImageMemory failed");
        }
        slot.image = image;
        slot.memory = memory;
        slot.width = slot.height = view.size;
        slot.owns_image = true;
        slot.layout_ready = false;
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8_UNORM;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1;
        vci.subresourceRange.layerCount = 1;
        VkImageView image_view = VK_NULL_HANDLE;
        if (vkCreateImageView(dev, &vci, nullptr, &image_view) != VK_SUCCESS)
            return vk_error("atlas page vkCreateImageView failed");
        slot.view = image_view;
        if (auto described = create_descriptor(slot); !described)
            return described.get_error();
    }
    // A new image is written whole; one region per dirty rect otherwise (a full dirty list is
    // the page dirty whole, which the caller passes as no rects).
    static constexpr unsigned k_regions = 64;
    const lx::rect2i whole_page{0, 0, static_cast<int>(view.size), static_cast<int>(view.size)};
    const bool whole = !slot.layout_ready || rects.empty() || rects.size() > k_regions;
    const std::span<const lx::rect2i> parts = whole ? std::span<const lx::rect2i>{&whole_page, 1} : rects;
    VkDeviceSize bytes = 0;
    for (const lx::rect2i& r : parts)
        bytes += static_cast<VkDeviceSize>(r.width > 0 ? r.width : 0) * (r.height > 0 ? r.height : 0);
    if (auto staged = ensure_staging_ring(k_staging_ring_bytes); !staged)
        return staged.get_error();
    if (bytes > staging_capacity_)
        return lx::make_error(lx::vulkan_err::import_failed, "atlas page exceeds the staging ring");
    // Idle above: nothing reads the ring.
    staging_offset_ = 0;
    VkBufferImageCopy regions[k_regions]{};
    unsigned region_count = 0;
    VkDeviceSize offset = 0;
    for (const lx::rect2i& r : parts) {
        if (r.width <= 0 || r.height <= 0 || r.x < 0 || r.y < 0 ||
            static_cast<unsigned>(r.x + r.width) > view.size ||
            static_cast<unsigned>(r.y + r.height) > view.size)
            continue;
        for (int y = 0; y < r.height; ++y)
            std::memcpy(staging_mapped_ + offset + static_cast<std::size_t>(y) * r.width,
                        view.pixels + static_cast<std::size_t>(r.y + y) * view.stride + r.x,
                        static_cast<std::size_t>(r.width));
        VkBufferImageCopy& c = regions[region_count++];
        c.bufferOffset = offset;
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        c.imageSubresource.layerCount = 1;
        c.imageOffset = {r.x, r.y, 0};
        c.imageExtent = {static_cast<uint32_t>(r.width), static_cast<uint32_t>(r.height), 1};
        offset += static_cast<VkDeviceSize>(r.width) * r.height;
    }
    staging_offset_ = static_cast<unsigned>((offset + 255u) & ~VkDeviceSize{255u});
    if (region_count == 0)
        return {};

    const unsigned frame_slot = submit_slot_;
    auto cb = static_cast<VkCommandBuffer>(command_buffers_[frame_slot]);
    auto fence = static_cast<VkFence>(fences_[frame_slot]);
    if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
        return vk_error("vkWaitForFences timed out reclaiming upload slot");
    vkResetFences(dev, 1, &fence);
    vkResetCommandBuffer(cb, 0);
    slot_timed_[frame_slot] = false; // an upload is not a frame
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);
    // A partial update keeps the rest of the page: from its sampled layout, not UNDEFINED.
    image_barrier(cb, static_cast<VkImage>(slot.image),
                  whole ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  whole ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  whole ? VK_ACCESS_2_NONE : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(cb, static_cast<VkBuffer>(staging_buffer_),
                           static_cast<VkImage>(slot.image), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           region_count, regions);
    image_barrier(cb, static_cast<VkImage>(slot.image), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    vkEndCommandBuffer(cb);
    if (auto submitted = submit_current_slot(false); !submitted)
        return submitted.get_error();
    slot.layout_ready = true;
    return {};
#else
    (void)texture_id;
    (void)view;
    (void)rects;
    return lx::not_implemented("lx::gfx::vulkan_compositor::upload_coverage");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_staging_ring(unsigned need_bytes) {
#ifdef LUMEN_HAS_VULKAN
    if (staging_buffer_ && staging_capacity_ >= need_bytes)
        return {};
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx_.physical_device);
    if (!dev || !phys)
        return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_staging_ring");

    const VkDeviceSize capacity =
        need_bytes > k_staging_ring_bytes ? static_cast<VkDeviceSize>(need_bytes)
                                          : static_cast<VkDeviceSize>(k_staging_ring_bytes);

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = capacity;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(dev, &bci, nullptr, &buffer) != VK_SUCCESS)
        return vk_error("staging ring vkCreateBuffer failed");

    VkMemoryRequirements buffer_reqs{};
    vkGetBufferMemoryRequirements(dev, buffer, &buffer_reqs);
    const int staging_type =
        find_memory_type(phys, buffer_reqs.memoryTypeBits,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (staging_type < 0) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("no host-visible memory type for staging ring");
    }

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = buffer_reqs.size;
    mai.memoryTypeIndex = static_cast<uint32_t>(staging_type);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("staging ring vkAllocateMemory failed");
    }
    if (vkBindBufferMemory(dev, buffer, memory, 0) != VK_SUCCESS) {
        vkFreeMemory(dev, memory, nullptr);
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("staging ring vkBindBufferMemory failed");
    }

    void* mapped = nullptr;
    if (vkMapMemory(dev, memory, 0, capacity, 0, &mapped) != VK_SUCCESS) {
        vkFreeMemory(dev, memory, nullptr);
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("staging ring vkMapMemory failed");
    }

    staging_buffer_ = buffer;
    staging_memory_ = memory;
    staging_mapped_ = static_cast<unsigned char*>(mapped);
    staging_capacity_ = static_cast<unsigned>(capacity);
    staging_offset_ = 0;
    return {};
#else
    (void)need_bytes;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_staging_ring");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::submit_current_slot(bool wait_for_completion,
                                                                 int* out_fence_fd) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    const unsigned slot = submit_slot_;
    auto cb = static_cast<VkCommandBuffer>(command_buffers_[slot]);
    auto fence = static_cast<VkFence>(fences_[slot]);
    if (!dev || !queue || !cb || !fence)
        return lx::not_implemented("lx::gfx::vulkan_compositor::submit_current_slot");

    // The slot's previous timed frame has finished (every caller waited for the slot's fence
    // before recording it again): its times are read before this submit resets them.
    if (slot_serial_[slot] != 0)
        read_timing(slot);
    const bool timed = slot_timed_[slot];
    slot_timed_[slot] = false;

    // Export the frame's completion only when the caller wants it and the device can. The
    // signal has to be requested at submit time, so this decides before the submit.
    const bool want_export = out_fence_fd != nullptr && can_export_fence_ &&
                             slot_semaphores_[slot] != nullptr;
    auto sem = static_cast<VkSemaphore>(want_export ? slot_semaphores_[slot] : nullptr);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    if (want_export) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &sem;
    }
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
        return vk_error("vkQueueSubmit failed");
    if (timed)
        slot_serial_[slot] = ++gpu_serial_;

    bool exported = false;
    if (want_export) {
        VkSemaphoreGetFdInfoKHR get{};
        get.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
        get.semaphore = sem;
        get.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;

        auto get_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
            vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
        int fd = -1;
        if (get_fd && get_fd(dev, &get, &fd) == VK_SUCCESS && fd >= 0) {
            *out_fence_fd = fd;
            exported = true;
        }
    }

    // Blocking is the fallback, not the design. With an exported fence the display
    // controller waits for the GPU; without one the render thread has to, which serialises
    // the CPU against the GPU for the whole frame.
    if (wait_for_completion && !exported) {
        const VkResult waited = vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull);
        if (waited != VK_SUCCESS)
            return vk_error("vkWaitForFences timed out");
    }

    submit_slot_ = (submit_slot_ + 1u) % k_frame_slots;
    return {};
#else
    (void)wait_for_completion;
    (void)out_fence_fd;
    return lx::not_implemented("lx::gfx::vulkan_compositor::submit_current_slot");
#endif
}

void lx::gfx::vulkan_compositor::destroy_encode_pipeline() {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return;
    if (encode_pipeline_)
        vkDestroyPipeline(dev, static_cast<VkPipeline>(encode_pipeline_), nullptr);
    if (encode_pipeline_layout_)
        vkDestroyPipelineLayout(dev, static_cast<VkPipelineLayout>(encode_pipeline_layout_),
                                nullptr);
    // The encode sets come from descriptor_pool_ and die with it; encode_set_layout_ is
    // destroyed in shutdown() alongside the other layouts.
#endif
    encode_pipeline_ = nullptr;
    encode_pipeline_layout_ = nullptr;
    encode_ready_ = false;
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_encode_pipeline(lx::pixel_format format) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (encode_ready_ && encode_format_ == format)
        return {};

    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_encode_pipeline");

    wait_all_slots_idle();
    destroy_encode_pipeline();
    encode_format_ = format;

    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    push_range.offset = 0;
    push_range.size = sizeof(encode_push);

    auto set_layout = static_cast<VkDescriptorSetLayout>(encode_set_layout_);
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &push_range;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(dev, &plci, nullptr, &layout) != VK_SUCCESS)
        return vk_error("encode vkCreatePipelineLayout failed");
    encode_pipeline_layout_ = layout;

    VkShaderModule vert = create_shader(dev, k_encode_vert_spv, sizeof(k_encode_vert_spv));
    VkShaderModule frag = create_shader(dev, k_encode_frag_spv, sizeof(k_encode_frag_spv));
    if (!vert || !frag) {
        if (vert) vkDestroyShaderModule(dev, vert, nullptr);
        if (frag) vkDestroyShaderModule(dev, frag, nullptr);
        return vk_error("encode shader module creation failed");
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // No blending: this pass replaces the scanout buffer outright.
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_FALSE;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo blend_state{};
    blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend_state.attachmentCount = 1;
    blend_state.pAttachments = &blend;

    const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                              VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    const VkFormat scanout_format = vk_scanout_format(format);
    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &scanout_format;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.pNext = &rendering;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vertex_input;
    gpci.pInputAssemblyState = &input_assembly;
    gpci.pViewportState = &viewport_state;
    gpci.pRasterizationState = &raster;
    gpci.pMultisampleState = &multisample;
    gpci.pColorBlendState = &blend_state;
    gpci.pDynamicState = &dynamic;
    gpci.layout = layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult created =
        vkCreateGraphicsPipelines(dev, static_cast<VkPipelineCache>(pipeline_cache_), 1, &gpci,
                                  nullptr, &pipeline);
    vkDestroyShaderModule(dev, vert, nullptr);
    vkDestroyShaderModule(dev, frag, nullptr);
    if (created != VK_SUCCESS)
        return vk_error("encode vkCreateGraphicsPipelines failed");
    encode_pipeline_ = pipeline;

    encode_ready_ = true;
    return {};
#else
    (void)format;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_encode_pipeline");
#endif
}

#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
namespace {
/// Probes whether the device's R16G16B16A16_SFLOAT color-attachment store truncates
/// (round toward zero), which `composite_single.frag`'s `f16_store` emulates.
/// Draws 1x1 linear 0.5 + 0.75 * 2^-11 (truncates to 0x3800; RNE rounds to 0x3801).
[[nodiscard]] bool probe_f16_attachment_truncates(VkDevice dev, VkPhysicalDevice phys,
                                                  VkQueue queue, VkCommandPool pool,
                                                  VkPipeline pipeline, VkPipelineLayout layout,
                                                  VkDescriptorSet set) {
    if (!dev || !phys || !queue || !pool || !pipeline || !layout || !set) {
        log_vk.debug("f16 probe: null handle (pool={} set={})", pool != VK_NULL_HANDLE,
                     set != VK_NULL_HANDLE);
        return false;
    }

    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory image_mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory buf_mem = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    auto cleanup = [&]() {
        if (fence)
            vkDestroyFence(dev, fence, nullptr);
        if (cb)
            vkFreeCommandBuffers(dev, pool, 1, &cb);
        if (buf)
            vkDestroyBuffer(dev, buf, nullptr);
        if (buf_mem)
            vkFreeMemory(dev, buf_mem, nullptr);
        if (view)
            vkDestroyImageView(dev, view, nullptr);
        if (image)
            vkDestroyImage(dev, image, nullptr);
        if (image_mem)
            vkFreeMemory(dev, image_mem, nullptr);
    };

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = k_linear_format;
    img_ci.extent = {1, 1, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev, &img_ci, nullptr, &image) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkMemoryRequirements img_reqs{};
    vkGetImageMemoryRequirements(dev, image, &img_reqs);
    const int img_type =
        find_memory_type(phys, img_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (img_type < 0) {
        cleanup();
        return false;
    }
    VkMemoryAllocateInfo img_ai{};
    img_ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    img_ai.allocationSize = img_reqs.size;
    img_ai.memoryTypeIndex = static_cast<uint32_t>(img_type);
    if (vkAllocateMemory(dev, &img_ai, nullptr, &image_mem) != VK_SUCCESS ||
        vkBindImageMemory(dev, image, image_mem, 0) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = k_linear_format;
    view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev, &view_ci, nullptr, &view) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkBufferCreateInfo buf_ci{};
    buf_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buf_ci.size = 8;
    buf_ci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(dev, &buf_ci, nullptr, &buf) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkMemoryRequirements buf_reqs{};
    vkGetBufferMemoryRequirements(dev, buf, &buf_reqs);
    const int buf_type =
        find_memory_type(phys, buf_reqs.memoryTypeBits,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (buf_type < 0) {
        cleanup();
        return false;
    }
    VkMemoryAllocateInfo buf_ai{};
    buf_ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    buf_ai.allocationSize = buf_reqs.size;
    buf_ai.memoryTypeIndex = static_cast<uint32_t>(buf_type);
    if (vkAllocateMemory(dev, &buf_ai, nullptr, &buf_mem) != VK_SUCCESS ||
        vkBindBufferMemory(dev, buf, buf_mem, 0) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkCommandBufferAllocateInfo cb_ai{};
    cb_ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cb_ai.commandPool = pool;
    cb_ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cb_ai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(dev, &cb_ai, &cb) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkFenceCreateInfo fence_ci{};
    fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(dev, &fence_ci, nullptr, &fence) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &begin_info) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkImageMemoryBarrier2 to_att{};
    to_att.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    to_att.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    to_att.srcAccessMask = VK_ACCESS_2_NONE;
    to_att.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    to_att.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    to_att.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_att.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_att.image = image;
    to_att.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep1{};
    dep1.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep1.imageMemoryBarrierCount = 1;
    dep1.pImageMemoryBarriers = &to_att;
    vkCmdPipelineBarrier2(cb, &dep1);

    VkRenderingAttachmentInfo att{};
    att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    att.imageView = view;
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = {{0, 0}, {1, 1}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &att;
    vkCmdBeginRendering(cb, &ri);

    VkViewport vp{0.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    VkRect2D sc{{0, 0}, {1, 1}};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);

    quad_push push{};
    push.dst[2] = 1.f;
    push.dst[3] = 1.f;
    push.target[0] = 1.f;
    push.target[1] = 1.f;
    push.opacity = 1.f;
    push.use_solid = 1.f;
    push.transfer = transfer_slot(lx::transfer_function::linear);
    // 0.5 + 0.75 * 2^-11: binary16 truncation → 0x3800, round-to-nearest-even → 0x3801.
    push.solid[0] = 0.5003662109375f;
    push.solid[3] = 1.f;
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cb, 6, 1, 0, 0);
    vkCmdEndRendering(cb);

    VkImageMemoryBarrier2 to_src{};
    to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    to_src.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    to_src.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    to_src.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_src.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    to_src.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_src.image = image;
    to_src.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep2{};
    dep2.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep2.imageMemoryBarrierCount = 1;
    dep2.pImageMemoryBarriers = &to_src;
    vkCmdPipelineBarrier2(cb, &dep2);

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);

    if (vkEndCommandBuffer(cb) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS ||
        vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        cleanup();
        return false;
    }

    void* mapped = nullptr;
    uint16_t r_bits = 0;
    if (vkMapMemory(dev, buf_mem, 0, 8, 0, &mapped) == VK_SUCCESS && mapped) {
        std::memcpy(&r_bits, mapped, sizeof(r_bits));
        vkUnmapMemory(dev, buf_mem);
    }
    cleanup();
    log_vk.debug("f16 probe: r_bits={:#x} (want 0x3800)", r_bits);
    return r_bits == 0x3800u;
}
} // namespace
#endif

lx::result<void> lx::gfx::vulkan_compositor::ensure_single_pipeline(lx::pixel_format format) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (single_ready_ && single_format_ == format)
        return {};

    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_single_pipeline");

    wait_all_slots_idle();
    destroy_single_pipeline();
    single_format_ = format;

    // The single-pass shader emulates the F16 intermediate's store as truncation (round
    // toward zero). Probe once per pipeline creation: on a device whose attachment store
    // rounds to nearest-even, disable single-pass rather than silently diverging by 1 ULP.
    VkDescriptorSet probe_set = VK_NULL_HANDLE;
    for (const auto& t : textures_) {
        if (t.descriptor_set) {
            probe_set = static_cast<VkDescriptorSet>(t.descriptor_set);
            break;
        }
    }
    if (!probe_set) {
        static const unsigned char k_white[4] = {255, 255, 255, 255};
        if (upload_rgba(k_solid_texture_id, 1, 1, k_white)) {
            const int solid_idx = find_texture(k_solid_texture_id);
            if (solid_idx >= 0)
                probe_set = static_cast<VkDescriptorSet>(
                    textures_[static_cast<unsigned>(solid_idx)].descriptor_set);
        }
    }
    if (!probe_f16_attachment_truncates(
            dev, static_cast<VkPhysicalDevice>(ctx_.physical_device),
            static_cast<VkQueue>(ctx_.queue), static_cast<VkCommandPool>(ctx_.command_pool),
            static_cast<VkPipeline>(opaque_pipeline_),
            static_cast<VkPipelineLayout>(pipeline_layout_), probe_set))
        return vk_error("R16G16B16A16_SFLOAT attachment store does not truncate");

    // The compositor's own pipeline layout and descriptor set: the single pass samples the
    // client textures like the composite pass does, and pushes a `quad_push`. No blending:
    // every draw of an eligible frame replaces its pixels.
    const VkFormat scanout_format = vk_scanout_format(format);
    VkPipeline made = create_composite_pipeline(
        dev, static_cast<VkPipelineLayout>(pipeline_layout_), scanout_format,
        static_cast<VkPipelineCache>(pipeline_cache_), false, false, false, false, true);
    if (!made)
        return vk_error("single-pass composite pipeline creation failed");
    single_pipeline_ = made;

    single_ready_ = true;
    return {};
#else
    (void)format;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_single_pipeline");
#endif
}

void lx::gfx::vulkan_compositor::destroy_single_pipeline() {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return;
    if (single_pipeline_)
        vkDestroyPipeline(dev, static_cast<VkPipeline>(single_pipeline_), nullptr);
#endif
    single_pipeline_ = nullptr;
    single_ready_ = false;
}

void lx::gfx::vulkan_compositor::destroy_linear_target(linear_target& t) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return;
    if (t.view)
        vkDestroyImageView(dev, static_cast<VkImageView>(t.view), nullptr);
    if (t.image)
        vkDestroyImage(dev, static_cast<VkImage>(t.image), nullptr);
    if (t.memory)
        vkFreeMemory(dev, static_cast<VkDeviceMemory>(t.memory), nullptr);
#endif
    t.view = nullptr;
    t.image = nullptr;
    t.memory = nullptr;
    t.width = 0;
    t.height = 0;
    t.last_used = 0;
    t.content = nullptr;
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_linear_target(unsigned width,
                                                                  unsigned height,
                                                                  const void* previous,
                                                                  bool chained) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev || !pipeline_ || width == 0 || height == 0)
        return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_linear_target");

    ++linear_frame_;
    const auto idle = [this](const linear_target& t) {
        return t.image && linear_frame_ - t.last_used > k_linear_idle_frames;
    };
    linear_target* found = nullptr;
    linear_target* same = nullptr;
    bool any_idle = false;
    bool any_free = false;
    for (linear_target& t : linear_targets_) {
        if (t.image && t.width == width && t.height == height) {
            if (previous && t.content == previous)
                found = &t; // the chain's own
            else if (!same || (same->content && !t.content) ||
                     (!same->content == !t.content && t.last_used < same->last_used))
                same = &t;
        } else {
            any_free = any_free || !t.image;
            any_idle = any_idle || idle(t);
        }
    }
    // Another chain's (an output of the same size): a chained frame takes a slot of its own
    // while there is one, so both outputs keep continuing.
    if (!found && same && (!chained || !same->content || !any_free))
        found = same;
    if (found && !any_idle) {
        found->last_used = linear_frame_;
        linear_ = found;
        return {};
    }

    // Any in-flight frame may still be sampling what is freed or re-pointed below.
    wait_all_slots_idle();
    // Unused for long: its output is gone or was resized.
    for (linear_target& t : linear_targets_)
        if (&t != found && idle(t))
            destroy_linear_target(t);
    if (found) {
        found->last_used = linear_frame_;
        linear_ = found;
        return {};
    }

    // A size not kept: an empty slot, else the least recently used one.
    linear_target* slot = &linear_targets_[0];
    for (linear_target& t : linear_targets_) {
        if (!t.image) {
            slot = &t;
            break;
        }
        if (t.last_used < slot->last_used)
            slot = &t;
    }
    linear_target& t = *slot;
    destroy_linear_target(t);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = k_linear_format;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    // Optimal tiling and device-local: nothing outside the GPU ever reads this. Only the
    // scanout buffer has to be linear and exportable.
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(dev, &ici, nullptr, &image) != VK_SUCCESS) {
        linear_ = nullptr;
        return vk_error("linear intermediate vkCreateImage failed");
    }
    t.image = image;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(dev, image, &req);

    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(static_cast<VkPhysicalDevice>(ctx_.physical_device),
                                        &props);
    uint32_t type_index = UINT32_MAX;
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        const bool allowed = (req.memoryTypeBits & (1u << i)) != 0;
        const bool device_local = (props.memoryTypes[i].propertyFlags &
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        if (allowed && device_local) {
            type_index = i;
            break;
        }
    }
    if (type_index == UINT32_MAX) {
        destroy_linear_target(t);
        linear_ = nullptr;
        return vk_error("no device-local memory type for the linear intermediate");
    }

    // Every frame is composited through it: as high a priority as the scanout targets.
    VkMemoryPriorityAllocateInfoEXT priority{};
    priority.sType = VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT;
    priority.priority = 1.f;
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = ctx_.supports_memory_priority ? &priority : nullptr;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type_index;

    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
        destroy_linear_target(t);
        linear_ = nullptr;
        return vk_error("linear intermediate vkAllocateMemory failed");
    }
    t.memory = memory;

    if (vkBindImageMemory(dev, image, memory, 0) != VK_SUCCESS) {
        destroy_linear_target(t);
        linear_ = nullptr;
        return vk_error("linear intermediate vkBindImageMemory failed");
    }

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = k_linear_format;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1;
    vci.subresourceRange.layerCount = 1;

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(dev, &vci, nullptr, &view) != VK_SUCCESS) {
        destroy_linear_target(t);
        linear_ = nullptr;
        return vk_error("linear intermediate vkCreateImageView failed");
    }
    t.view = view;
    t.width = width;
    t.height = height;
    t.last_used = linear_frame_;
    linear_ = &t;
    ++linear_allocations_;

    // Point the encode pass's sampler at the new image.
    if (t.encode_set) {
        VkDescriptorImageInfo info{};
        info.sampler = static_cast<VkSampler>(sampler_);
        info.imageView = view;
        info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = static_cast<VkDescriptorSet>(t.encode_set);
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    }
    return {};
#else
    (void)width;
    (void)height;
    (void)previous;
    (void)chained;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_linear_target");
#endif
}

void lx::gfx::vulkan_compositor::track_target(const render_target& target) {
    int free_slot = -1;
    for (unsigned i = 0; i < k_max_targets; ++i) {
        if (targets_[i].image == target.vk_image()) {
            target_index_ = i;
            return;
        }
        if (!targets_[i].image && free_slot < 0)
            free_slot = static_cast<int>(i);
    }
    // More distinct targets than slots: evict the first rather than grow unbounded.
    if (free_slot < 0)
        free_slot = 0;
    targets_[static_cast<unsigned>(free_slot)] = {target.vk_image(), false};
    target_index_ = static_cast<unsigned>(free_slot);
}

void lx::gfx::vulkan_compositor::plan_frame(const render_target& target,
                                            const damage_region* region,
                                            const damage_region* changed,
                                            const render_target* previous, bool chained) {
    const lx::rect2i bounds{0, 0, static_cast<int>(target.width()),
                            static_cast<int>(target.height())};
    // Rects of `d` inside the target; true when it is the whole target.
    const auto fill = [&](const damage_region& d, lx::rect2i* out, unsigned& n) {
        n = 0;
        if (d.full)
            return true;
        for (unsigned i = 0; i < d.count; ++i) {
            const lx::rect2i r = detail::damage_intersect(d.rects[i], bounds);
            if (detail::damage_rect_empty(r))
                continue;
            if (r.width == bounds.width && r.height == bounds.height)
                return true;
            out[n++] = r;
        }
        return false;
    };
    const bool continues = region && changed && previous && linear_->content &&
                           linear_->content == previous->vk_image();
    pass_full_ = !continues || fill(*changed, pass_rects_, pass_count_);
    if (pass_full_)
        pass_count_ = 0;
    encode_full_ = !region || !targets_[target_index_].written;
    if (!encode_full_) {
        // What the composite pass changes is encoded too, whatever the caller's region says.
        damage_region encode = *region;
        if (changed)
            encode.add_region(*changed);
        encode_full_ = fill(encode, encode_rects_, encode_count_);
    }
    if (encode_full_)
        encode_count_ = 0;
    frame_chained_ = chained;
    // Until this frame is submitted, nothing continues from what the intermediate holds.
    linear_->content = nullptr;
}

void lx::gfx::vulkan_compositor::finish_frame(const render_target& target, bool single_pass) {
    targets_[target_index_].written = true;
    // One intermediate per target: any intermediate still claiming this target's pixels
    // is now stale, whether this frame wrote the target via single-pass or two-pass.
    for (linear_target& t : linear_targets_)
        if (t.content == target.vk_image())
            t.content = nullptr;
    // A single-pass frame's content lives only in the target: the intermediate holds
    // nothing of it, so nothing continues from it — it stays invalidated (as `plan_frame`
    // left it) and the next frame's pass covers the whole target.
    if (single_pass)
        return;
    if (!frame_chained_ || !linear_)
        return;
    linear_->content = target.vk_image();
}

void lx::gfx::vulkan_compositor::begin_composite_pass(void* command_buffer, unsigned width,
                                                      unsigned height, lx::color clear) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    // The attachment holds linear light, so the clear colour has to be decoded too —
    // clearing with the encoded value would make the background the wrong brightness.
    VkClearValue clear_value{};
    clear_value.color = {{lx::to_linear(clear.r, clear.encoding),
                          lx::to_linear(clear.g, clear.encoding),
                          lx::to_linear(clear.b, clear.encoding), clear.a}};
    for (unsigned i = 0; i < 4; ++i)
        pass_clear_[i] = clear_value.color.float32[i];

    // The previous frame's encode pass may still be sampling this intermediate and its
    // composite pass writing it: this frame's writes wait for both. A whole pass clears it
    // (what it held is not needed); a damage pass keeps the previous frame, left readable by
    // the pass before (`end_composite_pass`).
    image_barrier(cb, static_cast<VkImage>(linear_->image),
                  pass_full_ ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRect2D area{};
    if (pass_full_) {
        area.extent = {width, height};
    } else {
        // Loaded: the rects are cleared one by one as they are drawn (`clear_pass_rect`).
        // No rect (nothing changed): an empty pass over one pixel.
        damage_region rects{};
        for (unsigned i = 0; i < pass_count_; ++i)
            rects.rects[rects.count++] = pass_rects_[i];
        const lx::rect2i box = pass_count_ > 0 ? rects.bounds() : lx::rect2i{0, 0, 1, 1};
        area.offset = {box.x, box.y};
        area.extent = {static_cast<unsigned>(box.width), static_cast<unsigned>(box.height)};
    }
    pass_area_ = {area.offset.x, area.offset.y, static_cast<int>(area.extent.width),
                  static_cast<int>(area.extent.height)};
    begin_rendering(cb, static_cast<VkImageView>(linear_->view), area,
                    pass_full_ ? &clear_value : nullptr, true);

    VkViewport viewport{};
    viewport.width = static_cast<float>(width);
    viewport.height = static_cast<float>(height);
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(cb, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.extent = {width, height};
    vkCmdSetScissor(cb, 0, 1, &scissor);
#else
    (void)command_buffer;
    (void)width;
    (void)height;
    (void)clear;
#endif
}

void lx::gfx::vulkan_compositor::end_composite_pass(void* command_buffer) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    vkCmdEndRendering(cb);
    // The encode pass samples it next: its writes land before that read.
    image_barrier(cb, static_cast<VkImage>(linear_->image),
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
#else
    (void)command_buffer;
#endif
}

void lx::gfx::vulkan_compositor::clear_pass_rect(void* command_buffer, lx::rect2i rect) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    VkClearAttachment ca{};
    ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ca.colorAttachment = 0;
    for (unsigned i = 0; i < 4; ++i)
        ca.clearValue.color.float32[i] = pass_clear_[i];
    VkClearRect cr{};
    cr.rect.offset = {rect.x, rect.y};
    cr.rect.extent = {static_cast<unsigned>(rect.width), static_cast<unsigned>(rect.height)};
    cr.layerCount = 1;
    vkCmdClearAttachments(cb, 1, &ca, 1, &cr);
    vkCmdSetScissor(cb, 0, 1, &cr.rect);
#else
    (void)command_buffer;
    (void)rect;
#endif
}

void lx::gfx::vulkan_compositor::record_encode_pass(void* command_buffer,
                                                    const render_target& target) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    // ── Encode pass ────────────────────────────────────────────────────────────────
    //
    // The composite pass left the intermediate holding blended linear light, readable
    // (`end_composite_pass`). This converts it into the display's transfer function and
    // writes the scanout buffer. A fullscreen triangle, no blending. A region is the same
    // triangle once per rect, scissored to it, over a target that keeps the rest (loaded).
    if (!encode_full_ && encode_count_ == 0)
        return; // nothing of the target to write
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    auto image = static_cast<VkImage>(target.vk_image());
    // Ordered after the target's last write (a frame three back) or read (a capture's copy
    // out of it). The encode covers every pixel it writes, so a whole one need not keep what
    // the target held (DONT_CARE: no full read of the scanout buffer).
    image_barrier(cb, image, encode_full_ ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRect2D area{};
    if (encode_full_) {
        area.extent = {target.width(), target.height()};
    } else {
        damage_region rects{};
        for (unsigned i = 0; i < encode_count_; ++i)
            rects.rects[rects.count++] = encode_rects_[i];
        const lx::rect2i box = rects.bounds();
        area.offset = {box.x, box.y};
        area.extent = {static_cast<unsigned>(box.width), static_cast<unsigned>(box.height)};
    }
    begin_rendering(cb, static_cast<VkImageView>(target.vk_image_view()), area, nullptr,
                    !encode_full_);

    VkViewport viewport{};
    viewport.width = static_cast<float>(target.width());
    viewport.height = static_cast<float>(target.height());
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(cb, 0, 1, &viewport);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      static_cast<VkPipeline>(encode_pipeline_));
    auto encode_set = static_cast<VkDescriptorSet>(linear_->encode_set);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            static_cast<VkPipelineLayout>(encode_pipeline_layout_), 0, 1,
                            &encode_set, 0, nullptr);
    encode_push epush{};
    epush.transfer = transfer_slot(output_transfer_);
    vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(encode_pipeline_layout_),
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(epush), &epush);
    const unsigned passes = encode_full_ ? 1u : encode_count_;
    for (unsigned i = 0; i < passes; ++i) {
        VkRect2D scissor{};
        if (encode_full_) {
            scissor.extent = {target.width(), target.height()};
        } else {
            const lx::rect2i r = encode_rects_[i];
            scissor.offset = {r.x, r.y};
            scissor.extent = {static_cast<unsigned>(r.width), static_cast<unsigned>(r.height)};
        }
        vkCmdSetScissor(cb, 0, 1, &scissor);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    vkCmdEndRendering(cb);
    // GENERAL, not PRESENT_SRC: the consumer is KMS via dmabuf, not a Vulkan swapchain. A
    // capture's copy, or the next frame into it, waits on these stages.
    image_barrier(cb, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                  VK_ACCESS_2_NONE);
#else
    (void)command_buffer;
    (void)target;
#endif
}

void lx::gfx::vulkan_compositor::begin_single_pass(void* command_buffer,
                                                   const render_target& target, lx::color clear) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    // The single-pass shader writes encoded values (it folds the encode in): the clear is
    // the raw colour, not the linear-light decode the intermediate's pass uses. The whole
    // target is written, so what it held is not kept (UNDEFINED, as the encode pass's full
    // run does).
    VkClearValue clear_value{};
    clear_value.color = {{clear.r, clear.g, clear.b, clear.a}};
    auto image = static_cast<VkImage>(target.vk_image());
    image_barrier(
        cb, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRect2D area{};
    area.extent = {target.width(), target.height()};
    begin_rendering(cb, static_cast<VkImageView>(target.vk_image_view()), area, &clear_value,
                    false);

    VkViewport viewport{};
    viewport.width = static_cast<float>(target.width());
    viewport.height = static_cast<float>(target.height());
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(cb, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.extent = {target.width(), target.height()};
    vkCmdSetScissor(cb, 0, 1, &scissor);
#else
    (void)command_buffer;
    (void)target;
    (void)clear;
#endif
}

void lx::gfx::vulkan_compositor::end_single_pass(void* command_buffer,
                                                 const render_target& target) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    vkCmdEndRendering(cb);
    // The encode pass's discipline: GENERAL afterwards — a capture's copy, a damage-limited
    // frame's loaded encode, or the next single-pass frame waits on these stages.
    image_barrier(
        cb, static_cast<VkImage>(target.vk_image()), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
        VK_ACCESS_2_NONE);
#else
    (void)command_buffer;
    (void)target;
#endif
}

bool lx::gfx::vulkan_compositor::single_pass_eligible(lx::color clear, const blit_command* cmds,
                                                      unsigned count) const {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!pass_full_ || !encode_full_ || single_failed_ || !single_pipeline_)
        return false;
    // The clear is written as-is (the pass holds encoded values), so it must match the
    // two-pass path's decode → F16 store → encode round trip bit for bit: black does, and
    // the alpha has to survive the intermediate's F16 store exactly. The desktop's clear is
    // black; anything else keeps the intermediate.
    if (clear.r != 0.f || clear.g != 0.f || clear.b != 0.f ||
        from_half(to_half(clear.a)) != clear.a)
        return false;
    for (unsigned i = 0; i < count && cmds; ++i) {
        const blit_command& cmd = cmds[i];
        // A destination read would blend against encoded values where the two-pass path
        // blends against the linear-light intermediate — the sRGB-in-linear blending error
        // this whole path exists to avoid. Every draw must replace its pixels: opaque only,
        // no backdrop blur, no colour transform, and no lowered draw (coverage and rounded
        // solids blend premultiplied). Culled draws are checked with the rest: simpler, and
        // they change no pixel.
        if (cmd.blur || cmd.color.active || cmd.blend != lx::blend_mode::opaque || cmd.coverage ||
            (cmd.solid && cmd.corner_radius != 0))
            return false;
        // Untinted sRGB sources, the GL identity program's per-draw discipline: this
        // shader is pixel-exact for any source, but the decode-encode cancel is what makes
        // the single pass cheaper than the pair it replaces.
        if (cmd.src_transfer != lx::transfer_function::srgb || cmd.tint.r != 1.f ||
            cmd.tint.g != 1.f || cmd.tint.b != 1.f)
            return false;
    }
    return true;
#else
    (void)clear;
    (void)cmds;
    (void)count;
    return false;
#endif
}

lx::result<lx::gfx::composite_stats> lx::gfx::vulkan_compositor::composite(
    render_target& target, lx::color clear, const blit_command* cmds, unsigned count) {
    damage_region all{};
    all.set_full();
    return composite_frame(target, clear, cmds, count, all, all, nullptr, false);
}

lx::result<lx::gfx::composite_stats> lx::gfx::vulkan_compositor::composite_region(
    render_target& target, lx::color clear, const blit_command* cmds, unsigned count,
    const damage_region& region, const damage_region& changed, const render_target* previous) {
    return composite_frame(target, clear, cmds, count, region, changed, previous, true);
}

lx::result<lx::gfx::composite_stats> lx::gfx::vulkan_compositor::composite_frame(
    render_target& target, lx::color clear, const blit_command* cmds, unsigned count,
    const damage_region& region, const damage_region& changed, const render_target* previous,
    bool chained) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::composite");
    if (!target.valid()) {
        return lx::invalid_argument("composite into an invalid render target");
    }
    if (region.empty() && changed.empty())
        return composite_stats{};
    // Composite renders into a linear-light intermediate; a second pass encodes that into
    // the scanout buffer. Both are sized to the target and rebuilt only when it changes.
    if (auto linear = ensure_linear_target(target.width(), target.height(),
                                           previous ? previous->vk_image() : nullptr, chained);
        !linear)
        return linear.get_error();
    if (auto encode = ensure_encode_pipeline(target.format()); !encode)
        return encode.get_error();
    track_target(target);

    // A solid draw needs some bound descriptor set (see `k_solid_texture_id`).
    if (auto solid = ensure_solid_texture(cmds, count); !solid)
        return solid.get_error();

    const unsigned slot = submit_slot_;
    auto fence = static_cast<VkFence>(fences_[slot]);
    if (vkWaitForFences(static_cast<VkDevice>(ctx_.device), 1, &fence, VK_TRUE,
                        1'000'000'000ull) != VK_SUCCESS)
        return vk_error("vkWaitForFences timed out reclaiming composite slot");
    vkResetFences(static_cast<VkDevice>(ctx_.device), 1, &fence);

    plan_frame(target, &region, &changed, previous, chained);

    // A whole-target frame of plain opaque content composites straight into the encoded
    // target: the single-pass pipeline writes exactly what the composite + encode pair
    // would have (composite.frag's math, the F16 intermediate's store emulated, encode
    // .frag's encode), and neither the intermediate nor the encode pass is recorded. A
    // pipeline that cannot be made marks `single_failed_` and frames keep the intermediate.
    bool single_pass = false;
    if (!single_failed_) {
        if (auto made = ensure_single_pipeline(target.format()); !made) {
            log_vk.warn("single-pass composite pipeline creation failed: frames keep the "
                        "linear intermediate");
            single_failed_ = true;
        } else {
            single_pass = single_pass_eligible(clear, cmds, count);
        }
    }

    auto cb = static_cast<VkCommandBuffer>(command_buffers_[slot]);
    vkResetCommandBuffer(cb, 0);

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);
    begin_timing(cb);
    slot_single_pass_[slot] = single_pass;

    record_acquires(cb);
    if (single_pass) {
        begin_single_pass(cb, target, clear);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          static_cast<VkPipeline>(single_pipeline_));
    } else {
        begin_composite_pass(cb, target.width(), target.height(), clear);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, static_cast<VkPipeline>(pipeline_));
    }
    void* bound_pipeline = single_pass ? single_pipeline_ : pipeline_;

    const int max_x = static_cast<int>(target.width());
    const int max_y = static_cast<int>(target.height());
    composite_stats stats{};
    void* bound_set = nullptr;
    // One pass over the draws per rect (the whole target: one), each rect cleared first —
    // so rects that overlap redraw their overlap from the clear, never blend it twice.
    const unsigned passes = pass_full_ ? 1u : pass_count_;
    for (unsigned pass = 0; pass < passes; ++pass) {
        const lx::rect2i area = pass_full_ ? lx::rect2i{0, 0, max_x, max_y} : pass_rects_[pass];
        if (!pass_full_)
            clear_pass_rect(cb, area);
        for (unsigned i = 0; i < count && cmds; ++i) {
            const auto& cmd = cmds[i];
            if (cmd.occluded || draw_invisible(cmd)) {
                ++stats.draws_culled;
                continue;
            }
            if (cmd.blur) {
                record_blur(cb, cmd, area, target.width(), target.height(), true,
                            bound_pipeline, bound_set, stats);
                continue;
            }
            // A solid draw samples nothing: any set will do, the frame's current one first.
            const int index =
                find_texture(cmd.solid ? (bound_set ? 0u : k_solid_texture_id) : cmd.texture_id);
            if (index < 0 && !(cmd.solid && bound_set)) {
                ++stats.draws_skipped;
                continue;
            }
            const texture_slot* slot_ptr =
                index >= 0 && !cmd.solid ? &textures_[static_cast<unsigned>(index)] : nullptr;
            void* want_set = index >= 0 ? textures_[static_cast<unsigned>(index)].descriptor_set
                                        : bound_set;
            if (!want_set) {
                ++stats.draws_skipped;
                continue;
            }

            // Clip is a scissor, which costs nothing extra here — the pipeline already
            // declares scissor as dynamic state. An empty clip means unclipped. A damage
            // rect is one more scissor, and a draw whose quad (exactly `dst`) misses it is
            // not recorded.
            int x0 = area.x;
            int y0 = area.y;
            int x1 = area.x + area.width;
            int y1 = area.y + area.height;
            if (cmd.clip.width > 0 && cmd.clip.height > 0) {
                x0 = std::max(x0, cmd.clip.x);
                y0 = std::max(y0, cmd.clip.y);
                x1 = std::min(x1, cmd.clip.x + cmd.clip.width);
                y1 = std::min(y1, cmd.clip.y + cmd.clip.height);
            }
            if (x1 <= x0 || y1 <= y0 ||
                (!pass_full_ &&
                 (std::max(x0, cmd.dst.x) >= std::min(x1, cmd.dst.x + cmd.dst.width) ||
                  std::max(y0, cmd.dst.y) >= std::min(y1, cmd.dst.y + cmd.dst.height)))) {
                ++stats.draws_culled;
                continue; // clipped away entirely
            }
            // Partly covered (the visibility pass): one scissored draw per visible rect.
            VkRect2D parts[k_max_visible_rects]{};
            const unsigned part_count = visible_scissors(cmd, {x0, y0, x1 - x0, y1 - y0}, parts);
            if (part_count == 0) {
                ++stats.draws_culled;
                continue;
            }
            if (want_set != bound_set) {
                auto set = static_cast<VkDescriptorSet>(want_set);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        static_cast<VkPipelineLayout>(pipeline_layout_), 0, 1,
                                        &set, 0, nullptr);
                bound_set = want_set;
            }
            // Bound sets, push constants and dynamic state survive the switch: one layout.
            // A colour-managed draw (wp_color_manager_v1) takes composite_cm.frag's pair.
            const bool cm = cmd.color.active && supports_color_management() &&
                            ensure_cm_pipelines(static_cast<unsigned>(k_linear_format),
                                                cm_pipeline_, cm_opaque_pipeline_);
            // A lowered primitive through composite.frag's `k_lowered` pipeline, made now if
            // this is the first.
            const bool lowered = cmd.coverage || (cmd.solid && cmd.corner_radius != 0);
            if (lowered && !lowered_pipeline_ && !lowered_failed_) {
                lowered_pipeline_ = create_composite_pipeline(
                    static_cast<VkDevice>(ctx_.device),
                    static_cast<VkPipelineLayout>(pipeline_layout_), k_linear_format,
                    static_cast<VkPipelineCache>(pipeline_cache_), true, false, false, true);
                lowered_failed_ = lowered_pipeline_ == nullptr;
            }
            if (lowered && !lowered_pipeline_) {
                ++stats.draws_skipped;
                continue;
            }
            void* want_pipeline =
                single_pass ? single_pipeline_
                : lowered   ? lowered_pipeline_
                : cm ? (cmd.blend == lx::blend_mode::opaque ? cm_opaque_pipeline_ : cm_pipeline_)
                     : (cmd.blend == lx::blend_mode::opaque ? opaque_pipeline_ : pipeline_);
            if (want_pipeline != bound_pipeline) {
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  static_cast<VkPipeline>(want_pipeline));
                bound_pipeline = want_pipeline;
            }
            quad_push push = make_quad_push(cmd, slot_ptr ? slot_ptr->width : 0u,
                                            slot_ptr ? slot_ptr->height : 0u, target.width(),
                                            target.height(), transfer_slot(cmd.src_transfer));
            // The single-pass shader folds the encode in: it needs the output's transfer
            // (the plain composite never reads the field).
            if (single_pass)
                push.out_transfer = transfer_slot(output_transfer_);

            if (cm) {
                const quad_push_cm cpush = make_quad_push_cm(push, cmd.color, false);
                vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(pipeline_layout_),
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                   sizeof(cpush), &cpush);
            } else {
                vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(pipeline_layout_),
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                   sizeof(push), &push);
            }

            for (unsigned p = 0; p < part_count; ++p) {
                vkCmdSetScissor(cb, 0, 1, &parts[p]);
                vkCmdDraw(cb, 6, 1, 0, 0);
            }
            ++stats.draws_submitted;
        }
    }

    // The single pass has no encode pass to time: both bottom-of-pipe timestamps are
    // written at the end of the composite, and its `encode_us` reads 0.
    if (single_pass) {
        end_single_pass(cb, target);
        write_timestamp(cb, 1);
        write_timestamp(cb, 2);
    } else {
        end_composite_pass(cb);
        write_timestamp(cb, 1);
        record_encode_pass(cb, target);
        write_timestamp(cb, 2);
    }
    vkEndCommandBuffer(cb);

    if (auto submitted = submit_current_slot(true, &stats.out_fence_fd); !submitted)
        return submitted.get_error();
    stats.gpu_serial = slot_serial_[slot];
    finish_frame(target, single_pass);
    return stats;
#else
    (void)target;
    (void)clear;
    (void)cmds;
    (void)count;
    (void)region;
    (void)changed;
    (void)previous;
    (void)chained;
    return lx::not_implemented("lx::gfx::vulkan_compositor::composite");
#endif
}

void lx::gfx::vulkan_compositor::record_acquires(void* command_buffer) {
#ifdef LUMEN_HAS_VULKAN
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    acquired_count_ = 0;
    // Acquire freshly imported client images. A dma-buf written by another device has no
    // Vulkan release to pair with, so the acquire comes from the foreign queue family and
    // the modifier — not a Vulkan layout — is what guarantees the contents survive.
    for (unsigned i = 0; i < k_max_textures; ++i) {
        auto& slot = textures_[i];
        if (!slot.used || slot.layout_ready || !slot.image || slot.owns_image)
            continue;

        VkImageMemoryBarrier2 acquire{};
        acquire.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        acquire.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        acquire.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        acquire.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        acquire.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        acquire.srcQueueFamilyIndex = ctx_.supports_queue_family_foreign
                                          ? VK_QUEUE_FAMILY_FOREIGN_EXT
                                          : VK_QUEUE_FAMILY_IGNORED;
        acquire.dstQueueFamilyIndex = ctx_.supports_queue_family_foreign
                                          ? ctx_.queue_family
                                          : VK_QUEUE_FAMILY_IGNORED;
        acquire.image = static_cast<VkImage>(slot.image);
        acquire.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        acquire.subresourceRange.levelCount = 1;
        acquire.subresourceRange.layerCount = 1;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &acquire;
        vkCmdPipelineBarrier2(cb, &dep);
        slot.layout_ready = true;
        // Undone by `abandon_prepared_blits` when this command buffer is never submitted.
        if (acquired_count_ < k_max_textures)
            acquired_[acquired_count_++] = static_cast<std::uint16_t>(i);
    }
#else
    (void)command_buffer;
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_solid_texture(const blit_command* cmds,
                                                                  unsigned count) {
    if (find_texture(k_solid_texture_id) >= 0)
        return {};
    bool any_solid = false;
    for (unsigned i = 0; i < count && cmds && !any_solid; ++i)
        any_solid = cmds[i].solid;
    if (!any_solid)
        return {};
    static const unsigned char k_white[4] = {255, 255, 255, 255};
    return upload_rgba(k_solid_texture_id, 1, 1, k_white);
}

lx::result<void> lx::gfx::vulkan_compositor::prepare_blits(void* command_buffer,
                                                           const blit_command* cmds,
                                                           unsigned count) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!ready() || !command_buffer)
        return lx::not_implemented("lx::gfx::vulkan_compositor::prepare_blits");
    if (auto solid = ensure_solid_texture(cmds, count); !solid)
        return solid.get_error();
    record_acquires(command_buffer);
    return {};
#else
    (void)command_buffer;
    (void)cmds;
    (void)count;
    return lx::not_implemented("lx::gfx::vulkan_compositor::prepare_blits");
#endif
}

lx::result<lx::gfx::composite_stats> lx::gfx::vulkan_compositor::record_blits(
    void* command_buffer, unsigned vk_format, void* pipeline_cache, unsigned width,
    unsigned height, const blit_command* cmds, unsigned count, lx::rect2i scissor,
    bool encoded) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!ready() || !command_buffer)
        return lx::not_implemented("lx::gfx::vulkan_compositor::record_blits");
    if (width == 0 || height == 0)
        return lx::invalid_argument("record_blits into an empty attachment");
    auto dev = static_cast<VkDevice>(ctx_.device);

    // The pipeline for this attachment format, made once; the linear format draws with this
    // compositor's own composite pipeline.
    const bool linear = vk_format == static_cast<unsigned>(k_linear_format);
    void* pipeline = linear ? pipeline_ : nullptr;
    void* opaque_pipeline = linear ? opaque_pipeline_ : nullptr;
    for (const pass_pipeline& p : pass_pipelines_)
        if (!pipeline && p.pipeline && p.format == vk_format) {
            pipeline = p.pipeline;
            opaque_pipeline = p.opaque_pipeline;
        }
    // Another command buffer than this compositor's frame: its textures are marked as an
    // external user's until the users are waited for.
    const bool external = command_buffer != linear_cb_;
    if (!pipeline) {
        VkPipeline made = create_composite_pipeline(
            dev, static_cast<VkPipelineLayout>(pipeline_layout_), static_cast<VkFormat>(vk_format),
            static_cast<VkPipelineCache>(pipeline_cache));
        VkPipeline made_opaque =
            made ? create_composite_pipeline(dev, static_cast<VkPipelineLayout>(pipeline_layout_),
                                             static_cast<VkFormat>(vk_format),
                                             static_cast<VkPipelineCache>(pipeline_cache), false)
                 : VK_NULL_HANDLE;
        if (!made_opaque) {
            if (made)
                vkDestroyPipeline(dev, made, nullptr);
            return vk_error("record_blits pipeline creation failed");
        }
        unsigned slot = 0;
        while (slot < k_pass_pipelines && pass_pipelines_[slot].pipeline)
            ++slot;
        if (slot == k_pass_pipelines) {
            // Evicted: whatever recorded it may still be in flight.
            (void)vkDeviceWaitIdle(dev);
            vkDestroyPipeline(dev, static_cast<VkPipeline>(pass_pipelines_[0].pipeline), nullptr);
            vkDestroyPipeline(dev, static_cast<VkPipeline>(pass_pipelines_[0].opaque_pipeline),
                              nullptr);
            if (pass_pipelines_[0].cm_pipeline)
                vkDestroyPipeline(dev, static_cast<VkPipeline>(pass_pipelines_[0].cm_pipeline),
                                  nullptr);
            if (pass_pipelines_[0].cm_opaque_pipeline)
                vkDestroyPipeline(
                    dev, static_cast<VkPipeline>(pass_pipelines_[0].cm_opaque_pipeline), nullptr);
            slot = 0;
        }
        pass_pipelines_[slot] = {vk_format, made, made_opaque, nullptr, nullptr};
        pipeline = made;
        opaque_pipeline = made_opaque;
    }

    composite_stats stats{};
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, static_cast<VkPipeline>(pipeline));
    void* bound_pipeline = pipeline;
    VkViewport viewport{};
    viewport.width = static_cast<float>(width);
    viewport.height = static_cast<float>(height);
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(cb, 0, 1, &viewport);

    void* bound_set = nullptr;
    for (unsigned i = 0; i < count && cmds; ++i) {
        const blit_command& cmd = cmds[i];
        if (cmd.occluded || draw_invisible(cmd)) {
            ++stats.draws_culled;
            continue;
        }
        if (cmd.blur) {
            // Only into the linear pass (`:ui_vk`'s frame); its own command buffer may blur.
            if (!linear) {
                ++stats.draws_culled;
                continue;
            }
            record_blur(cb, cmd, scissor, width, height, !external && linear_pass_open_,
                        bound_pipeline, bound_set, stats);
            vkCmdSetViewport(cb, 0, 1, &viewport);
            continue;
        }
        // As `composite`: a solid draw samples nothing, any set will do.
        const int index =
            find_texture(cmd.solid ? (bound_set ? 0u : k_solid_texture_id) : cmd.texture_id);
        if (index < 0 && !(cmd.solid && bound_set)) {
            ++stats.draws_skipped;
            continue;
        }
        const texture_slot* slot_ptr =
            index >= 0 && !cmd.solid ? &textures_[static_cast<unsigned>(index)] : nullptr;
        void* want_set = index >= 0 ? textures_[static_cast<unsigned>(index)].descriptor_set
                                    : bound_set;
        if (!want_set) {
            ++stats.draws_skipped;
            continue;
        }
        lx::rect2i clip = scissor;
        if (cmd.clip.width > 0 && cmd.clip.height > 0) {
            const long long x0 = clip.x > cmd.clip.x ? clip.x : cmd.clip.x;
            const long long y0 = clip.y > cmd.clip.y ? clip.y : cmd.clip.y;
            const long long x1 = std::min(static_cast<long long>(clip.x) + clip.width,
                                          static_cast<long long>(cmd.clip.x) + cmd.clip.width);
            const long long y1 = std::min(static_cast<long long>(clip.y) + clip.height,
                                          static_cast<long long>(cmd.clip.y) + cmd.clip.height);
            clip = x1 > x0 && y1 > y0 ? lx::rect2i{static_cast<int>(x0), static_cast<int>(y0),
                                                   static_cast<int>(x1 - x0),
                                                   static_cast<int>(y1 - y0)}
                                      : lx::rect2i{};
        }
        if (clip.width <= 0 || clip.height <= 0 || clip.x < 0 || clip.y < 0) {
            ++stats.draws_culled;
            continue;
        }
        // As `composite`: one scissored draw per visible rect of a partly covered draw.
        VkRect2D parts[k_max_visible_rects]{};
        const unsigned part_count = visible_scissors(cmd, clip, parts);
        if (part_count == 0) {
            ++stats.draws_culled;
            continue;
        }
        if (want_set != bound_set) {
            auto set = static_cast<VkDescriptorSet>(want_set);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    static_cast<VkPipelineLayout>(pipeline_layout_), 0, 1, &set,
                                    0, nullptr);
            bound_set = want_set;
        }
        if (external && index >= 0)
            textures_[static_cast<unsigned>(index)].external_use = true;
        // Lowered primitives belong to this compositor's own frames (`composite`): a stream
        // recorded here is drawn by the UI renderer, which never lowers.
        if (cmd.coverage || (cmd.solid && cmd.corner_radius != 0)) {
            ++stats.draws_skipped;
            continue;
        }
        // As `composite`: opaque draws without blending, sets and push ranges kept bound;
        // a colour-managed draw through the format's composite_cm.frag pair (on an encoded
        // target it encodes its result itself).
        void* cm_blend = nullptr;
        void* cm_opaque = nullptr;
        bool cm = false;
        if (cmd.color.active && supports_color_management()) {
            if (linear) {
                cm = ensure_cm_pipelines(vk_format, cm_pipeline_, cm_opaque_pipeline_);
                cm_blend = cm_pipeline_;
                cm_opaque = cm_opaque_pipeline_;
            } else {
                for (pass_pipeline& p : pass_pipelines_)
                    if (!cm && p.pipeline && p.format == vk_format) {
                        cm = ensure_cm_pipelines(vk_format, p.cm_pipeline, p.cm_opaque_pipeline);
                        cm_blend = p.cm_pipeline;
                        cm_opaque = p.cm_opaque_pipeline;
                    }
            }
        }
        void* want_pipeline = cm ? (cmd.blend == lx::blend_mode::opaque ? cm_opaque : cm_blend)
                                 : (cmd.blend == lx::blend_mode::opaque ? opaque_pipeline : pipeline);
        if (want_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              static_cast<VkPipeline>(want_pipeline));
            bound_pipeline = want_pipeline;
        }
        // Encoded target: transfer slot 0 ("linear") is the identity — the texel's encoded
        // values blend as they are.
        const quad_push push =
            make_quad_push(cmd, slot_ptr ? slot_ptr->width : 0u, slot_ptr ? slot_ptr->height : 0u,
                           width, height, encoded ? 0 : transfer_slot(cmd.src_transfer));
        if (cm) {
            const quad_push_cm cpush = make_quad_push_cm(push, cmd.color, encoded);
            vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(pipeline_layout_),
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(cpush), &cpush);
        } else {
            vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(pipeline_layout_),
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(push), &push);
        }
        for (unsigned p = 0; p < part_count; ++p) {
            vkCmdSetScissor(cb, 0, 1, &parts[p]);
            vkCmdDraw(cb, 6, 1, 0, 0);
        }
        ++stats.draws_submitted;
    }
    return stats;
#else
    (void)command_buffer;
    (void)vk_format;
    (void)pipeline_cache;
    (void)width;
    (void)height;
    (void)cmds;
    (void)count;
    (void)scissor;
    (void)encoded;
    return lx::not_implemented("lx::gfx::vulkan_compositor::record_blits");
#endif
}

bool lx::gfx::vulkan_compositor::supports_color_management() const {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    return ready() && cm_push_ && !cm_failed_;
#else
    return false;
#endif
}

bool lx::gfx::vulkan_compositor::ensure_cm_pipelines(unsigned vk_format, void*& blend,
                                                     void*& opaque) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (blend && opaque)
        return true;
    if (cm_failed_)
        return false;
    auto dev = static_cast<VkDevice>(ctx_.device);
    const auto layout = static_cast<VkPipelineLayout>(pipeline_layout_);
    const auto cache = static_cast<VkPipelineCache>(pipeline_cache_);
    VkPipeline b = create_composite_pipeline(dev, layout, static_cast<VkFormat>(vk_format), cache,
                                             true, false, true);
    VkPipeline o = b ? create_composite_pipeline(dev, layout, static_cast<VkFormat>(vk_format),
                                                 cache, false, false, true)
                     : VK_NULL_HANDLE;
    if (!o) {
        if (b)
            vkDestroyPipeline(dev, b, nullptr);
        // Colour-managed draws are drawn as sRGB from here on; never retried per frame.
        cm_failed_ = true;
        log_vk.error(vk_error("colour-managed composite pipeline creation failed"));
        return false;
    }
    blend = b;
    opaque = o;
    return true;
#else
    (void)vk_format;
    (void)blend;
    (void)opaque;
    return false;
#endif
}

bool lx::gfx::vulkan_compositor::supports_blur() const {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    return ready() && !blur_failed_;
#else
    return false;
#endif
}

bool lx::gfx::vulkan_compositor::begin_blur_frame(unsigned output,
                                                  std::span<const blur_source> sources,
                                                  damage_region& damage, int width, int height) {
    blur_current_ = -1;
    if (!supports_blur() || output >= k_blur_outputs || sources.empty())
        return false;
    blur_output& o = blur_outputs_[output];
    o.used = true;
    blur_current_ = static_cast<int>(output);
    const bool again = o.plan.plan(sources, damage, width, height);
    // Levels are made (or remade, after waiting for the frames in flight) here, before the
    // frame's command buffer is begun — never while it is being recorded.
    for (unsigned k = 0; k < o.plan.count(); ++k)
        if (o.plan.pending(k) && sources[k].visible)
            (void)(ensure_blur_pipeline() && ensure_blur_levels(o.entries[k], o.plan.footprint(k)));
    return again;
}

void lx::gfx::vulkan_compositor::destroy_blur_entry(blur_entry& e) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    for (blur_level& l : e.levels) {
        if (dev) {
            if (l.set) {
                auto set = static_cast<VkDescriptorSet>(l.set);
                (void)vkFreeDescriptorSets(dev, static_cast<VkDescriptorPool>(descriptor_pool_), 1,
                                           &set);
                --blur_sets_used_;
            }
            if (l.view)
                vkDestroyImageView(dev, static_cast<VkImageView>(l.view), nullptr);
            if (l.image)
                vkDestroyImage(dev, static_cast<VkImage>(l.image), nullptr);
            if (l.memory)
                vkFreeMemory(dev, static_cast<VkDeviceMemory>(l.memory), nullptr);
        }
        l = {};
    }
#else
    (void)e;
#endif
}

void lx::gfx::vulkan_compositor::release_blur(unsigned output) {
    if (output >= k_blur_outputs || !blur_outputs_[output].used)
        return;
    blur_output& o = blur_outputs_[output];
    // Rare (an output stops blurring, or goes): whatever is in flight may sample its levels.
    bool any = false;
    for (const blur_entry& e : o.entries)
        any = any || e.levels[0].image;
    if (any)
        wait_all_slots_idle();
    for (blur_entry& e : o.entries)
        destroy_blur_entry(e);
    o.plan.reset();
    o.used = false;
    if (blur_current_ == static_cast<int>(output))
        blur_current_ = -1;
}

bool lx::gfx::vulkan_compositor::ensure_blur_pipeline() {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (blur_pipeline_)
        return true;
    if (blur_failed_)
        return false;
    // Made on the first blur, not at start-up: a session nobody blurs in builds nothing.
    auto dev = static_cast<VkDevice>(ctx_.device);
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    push_range.size = 32;
    auto set_layout = static_cast<VkDescriptorSetLayout>(descriptor_layout_);
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &push_range;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(dev, &plci, nullptr, &layout) == VK_SUCCESS) {
        blur_layout_ = layout;
        blur_pipeline_ = create_composite_pipeline(
            dev, layout, k_linear_format, static_cast<VkPipelineCache>(pipeline_cache_), false,
            true);
    }
    if (!blur_pipeline_) {
        blur_failed_ = true;
        if (blur_layout_)
            vkDestroyPipelineLayout(dev, static_cast<VkPipelineLayout>(blur_layout_), nullptr);
        blur_layout_ = nullptr;
        log_vk.warn("backdrop blur pipeline creation failed: blur regions are not drawn");
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool lx::gfx::vulkan_compositor::ensure_blur_levels(blur_entry& e, lx::rect2i footprint) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto dev = static_cast<VkDevice>(ctx_.device);
    bool waited = false;
    for (unsigned k = 0; k < k_blur_levels; ++k) {
        const lx::size2i want = blur_level_size(footprint, k);
        if (want.width <= 0 || want.height <= 0)
            return false;
        blur_level& l = e.levels[k];
        // Rounded up (with a texel to spare, which the draws' source box may reach), and kept
        // unless far too large: a region resizing with its window reallocates now and then.
        if (l.image && want.width < l.width && want.height < l.height &&
            l.width <= 2 * want.width + 64 && l.height <= 2 * want.height + 64)
            continue;
        if (l.image && !waited) {
            wait_all_slots_idle();
            waited = true;
        }
        // The image goes; its descriptor set stays, to be pointed at the new one.
        if (l.view)
            vkDestroyImageView(dev, static_cast<VkImageView>(l.view), nullptr);
        if (l.image)
            vkDestroyImage(dev, static_cast<VkImage>(l.image), nullptr);
        if (l.memory)
            vkFreeMemory(dev, static_cast<VkDeviceMemory>(l.memory), nullptr);
        l.view = nullptr;
        l.image = nullptr;
        l.memory = nullptr;
        const int aw = (want.width + 1 + 31) & ~31;
        const int ah = (want.height + 1 + 31) & ~31;

        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = k_linear_format;
        ici.extent = {static_cast<unsigned>(aw), static_cast<unsigned>(ah), 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        bool ok = vkCreateImage(dev, &ici, nullptr, &image) == VK_SUCCESS;
        l.image = image;
        VkMemoryRequirements req{};
        int type = -1;
        if (ok) {
            vkGetImageMemoryRequirements(dev, image, &req);
            type = find_memory_type(static_cast<VkPhysicalDevice>(ctx_.physical_device),
                                    req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            ok = type >= 0;
        }
        if (ok) {
            VkMemoryAllocateInfo mai{};
            mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = static_cast<uint32_t>(type);
            VkDeviceMemory memory = VK_NULL_HANDLE;
            ok = vkAllocateMemory(dev, &mai, nullptr, &memory) == VK_SUCCESS;
            l.memory = memory;
            ok = ok && vkBindImageMemory(dev, image, memory, 0) == VK_SUCCESS;
        }
        if (ok) {
            VkImageViewCreateInfo vci{};
            vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vci.image = image;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = k_linear_format;
            vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            vci.subresourceRange.levelCount = 1;
            vci.subresourceRange.layerCount = 1;
            VkImageView view = VK_NULL_HANDLE;
            ok = vkCreateImageView(dev, &vci, nullptr, &view) == VK_SUCCESS;
            l.view = view;
        }
        if (ok && !l.set) {
            if (blur_sets_used_ >= k_blur_sets) {
                ok = false;
            } else {
                auto layout = static_cast<VkDescriptorSetLayout>(descriptor_layout_);
                VkDescriptorSetAllocateInfo dsai{};
                dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                dsai.descriptorPool = static_cast<VkDescriptorPool>(descriptor_pool_);
                dsai.descriptorSetCount = 1;
                dsai.pSetLayouts = &layout;
                VkDescriptorSet s = VK_NULL_HANDLE;
                ok = vkAllocateDescriptorSets(dev, &dsai, &s) == VK_SUCCESS;
                if (ok) {
                    l.set = s;
                    ++blur_sets_used_;
                }
            }
        }
        if (ok) {
            VkDescriptorImageInfo info{};
            info.sampler = static_cast<VkSampler>(sampler_);
            info.imageView = static_cast<VkImageView>(l.view);
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = static_cast<VkDescriptorSet>(l.set);
            write.dstBinding = 0;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &info;
            vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
        }
        l.width = aw;
        l.height = ah;
        if (!ok) {
            if (!waited)
                wait_all_slots_idle();
            destroy_blur_entry(e);
            return false;
        }
    }
    return true;
#else
    (void)e;
    (void)footprint;
    return false;
#endif
}

void lx::gfx::vulkan_compositor::run_blur(void* command_buffer, const blur_entry& e,
                                          lx::rect2i footprint) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    struct blur_push {
        float valid[2];
        float inv_size[2];
        float origin[2];
        float offset;
        int mode;
    };
    static_assert(sizeof(blur_push) == 32, "blur_push must match blur.frag");
    // The pass so far is the backdrop: ended, and read as the source of level 0.
    vkCmdEndRendering(cb);
    auto linear_image = static_cast<VkImage>(linear_->image);
    image_barrier(cb, linear_image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, static_cast<VkPipeline>(blur_pipeline_));
    auto layout = static_cast<VkPipelineLayout>(blur_layout_);
    const auto pass = [&](unsigned to, void* source_set, lx::size2i valid, int alloc_w,
                          int alloc_h, int mode) {
        const blur_level& dst = e.levels[to];
        // One texel past the level's size too (there is always room): a tap clamped to the
        // last valid texel centre still weighs its neighbour by zero, and an uninitialised
        // half float there may be a NaN, which zero does not cancel.
        lx::size2i size = blur_level_size(footprint, to);
        size.width = std::min(size.width + 1, dst.width);
        size.height = std::min(size.height + 1, dst.height);
        // Whatever it held is replaced; earlier passes (and frames) may still sample it.
        image_barrier(cb, static_cast<VkImage>(dst.image), VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRect2D area{};
        area.extent = {static_cast<unsigned>(size.width), static_cast<unsigned>(size.height)};
        begin_rendering(cb, static_cast<VkImageView>(dst.view), area, nullptr, false);
        VkViewport viewport{};
        viewport.width = static_cast<float>(size.width);
        viewport.height = static_cast<float>(size.height);
        viewport.maxDepth = 1.f;
        vkCmdSetViewport(cb, 0, 1, &viewport);
        vkCmdSetScissor(cb, 0, 1, &area);
        auto set = static_cast<VkDescriptorSet>(source_set);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0,
                                nullptr);
        blur_push push{};
        push.valid[0] = static_cast<float>(valid.width);
        push.valid[1] = static_cast<float>(valid.height);
        push.inv_size[0] = 1.f / static_cast<float>(alloc_w);
        push.inv_size[1] = 1.f / static_cast<float>(alloc_h);
        push.origin[0] = static_cast<float>(footprint.x);
        push.origin[1] = static_cast<float>(footprint.y);
        push.offset = k_blur_radius;
        push.mode = mode;
        vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(cb, 3, 1, 0, 0);
        vkCmdEndRendering(cb);
        image_barrier(cb, static_cast<VkImage>(dst.image), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    };
    // Level 0 from the intermediate (its encode set samples it through the same layout).
    pass(0, linear_->encode_set,
         {static_cast<int>(linear_->width), static_cast<int>(linear_->height)},
         static_cast<int>(linear_->width), static_cast<int>(linear_->height), 0);
    for (unsigned l = 1; l < k_blur_levels; ++l)
        pass(l, e.levels[l - 1].set, blur_level_size(footprint, l - 1), e.levels[l - 1].width,
             e.levels[l - 1].height, 1);
    for (unsigned l = k_blur_levels - 1; l > 0; --l)
        pass(l - 1, e.levels[l].set, blur_level_size(footprint, l), e.levels[l].width,
             e.levels[l].height, 2);
    // The pass resumes over what it held, at the same area.
    image_barrier(cb, linear_image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRect2D area{};
    area.offset = {pass_area_.x, pass_area_.y};
    area.extent = {static_cast<unsigned>(pass_area_.width),
                   static_cast<unsigned>(pass_area_.height)};
    begin_rendering(cb, static_cast<VkImageView>(linear_->view), area, nullptr, true);
    VkViewport viewport{};
    viewport.width = static_cast<float>(linear_->width);
    viewport.height = static_cast<float>(linear_->height);
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(cb, 0, 1, &viewport);
#else
    (void)command_buffer;
    (void)e;
    (void)footprint;
#endif
}

void lx::gfx::vulkan_compositor::record_blur(void* command_buffer, const blit_command& cmd,
                                             lx::rect2i area, unsigned target_w,
                                             unsigned target_h, bool own_pass,
                                             void*& bound_pipeline, void*& bound_set,
                                             composite_stats& stats) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    auto cb = static_cast<VkCommandBuffer>(command_buffer);
    if (blur_current_ < 0) {
        ++stats.draws_culled;
        return;
    }
    // As any draw: the area ∩ clip, culled when dst misses it, once per visible rect.
    int x0 = area.x;
    int y0 = area.y;
    int x1 = area.x + area.width;
    int y1 = area.y + area.height;
    if (cmd.clip.width > 0 && cmd.clip.height > 0) {
        x0 = std::max(x0, cmd.clip.x);
        y0 = std::max(y0, cmd.clip.y);
        x1 = std::min(x1, cmd.clip.x + cmd.clip.width);
        y1 = std::min(y1, cmd.clip.y + cmd.clip.height);
    }
    x0 = std::max(x0, cmd.dst.x);
    y0 = std::max(y0, cmd.dst.y);
    x1 = std::min(x1, cmd.dst.x + cmd.dst.width);
    y1 = std::min(y1, cmd.dst.y + cmd.dst.height);
    if (x1 <= x0 || y1 <= y0 || x0 < 0 || y0 < 0) {
        ++stats.draws_culled;
        return;
    }
    VkRect2D parts[k_max_visible_rects]{};
    const unsigned part_count = visible_scissors(cmd, {x0, y0, x1 - x0, y1 - y0}, parts);
    blur_output& o = blur_outputs_[static_cast<unsigned>(blur_current_)];
    const unsigned k = cmd.blur_source;
    const lx::rect2i footprint = o.plan.footprint_for(k, cmd.blur_box);
    if (part_count == 0 || footprint.width <= 0 || footprint.height <= 0 || !linear_) {
        ++stats.draws_culled;
        return;
    }
    blur_entry& e = o.entries[k];
    const lx::size2i valid = blur_level_size(footprint, 0);
    if (o.plan.pending(k)) {
        // Made by `begin_blur_frame` when the region was seen visible.
        if (!own_pass || !detail::damage_contains(area, footprint) || !blur_pipeline_ ||
            !e.levels[k_blur_levels - 1].set ||
            e.levels[0].width <= valid.width || e.levels[0].height <= valid.height) {
            ++stats.draws_culled;
            return;
        }
        run_blur(cb, e, footprint);
        o.plan.done(k);
        ++blur_runs_;
        bound_pipeline = nullptr;
        bound_set = nullptr;

    } else if (!e.levels[0].set || e.levels[0].width <= valid.width ||
               e.levels[0].height <= valid.height) {
        ++stats.draws_culled;
        return;
    }
    if (bound_pipeline != pipeline_) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, static_cast<VkPipeline>(pipeline_));
        bound_pipeline = pipeline_;
    }
    if (bound_set != e.levels[0].set) {
        auto set = static_cast<VkDescriptorSet>(e.levels[0].set);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                static_cast<VkPipelineLayout>(pipeline_layout_), 0, 1, &set, 0,
                                nullptr);
        bound_set = e.levels[0].set;
    }
    // Level 0 holds the footprint at half resolution, in linear light: a pixel's centre
    // samples it at (p − footprint origin) / 2, clamped to its valid texels.
    blit_command s = cmd;
    s.blur = false;
    s.src = {0.5f * static_cast<float>(cmd.dst.x - footprint.x),
             0.5f * static_cast<float>(cmd.dst.y - footprint.y),
             0.5f * static_cast<float>(cmd.dst.width), 0.5f * static_cast<float>(cmd.dst.height)};
    s.buffer_xform = lx::buffer_transform::normal;
    const auto aw = static_cast<unsigned>(e.levels[0].width);
    const auto ah = static_cast<unsigned>(e.levels[0].height);
    quad_push push = make_quad_push(s, aw, ah, target_w, target_h, 0);
    push.src_bounds[0] = 0.5f / static_cast<float>(aw);
    push.src_bounds[1] = 0.5f / static_cast<float>(ah);
    push.src_bounds[2] = (static_cast<float>(valid.width) - 0.5f) / static_cast<float>(aw);
    push.src_bounds[3] = (static_cast<float>(valid.height) - 0.5f) / static_cast<float>(ah);
    vkCmdPushConstants(cb, static_cast<VkPipelineLayout>(pipeline_layout_),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                       &push);
    for (unsigned p = 0; p < part_count; ++p) {
        vkCmdSetScissor(cb, 0, 1, &parts[p]);
        vkCmdDraw(cb, 6, 1, 0, 0);
    }
    ++stats.draws_submitted;
#else
    (void)command_buffer;
    (void)cmd;
    (void)area;
    (void)target_w;
    (void)target_h;
    (void)own_pass;
    (void)bound_pipeline;
    (void)bound_set;
    ++stats.draws_culled;
#endif
}

lx::result<lx::gfx::vulkan_compositor::linear_frame>
lx::gfx::vulkan_compositor::begin_linear_frame(render_target& target, const blit_command* cmds,
                                               unsigned count, const damage_region* region,
                                               const damage_region* changed,
                                               const render_target* previous) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::begin_linear_frame");
    if (!target.valid())
        return lx::invalid_argument("begin_linear_frame on an invalid render target");
    if (linear_cb_)
        abandon_linear_frame(); // a frame begun and never ended: dropped
    // As `composite`: the intermediate, the encode pipeline and the framebuffer, rebuilt only
    // when the target changes; the solid texture before the slot is taken (it is an upload of
    // its own). A region makes the frame part of a chain, as `composite_region`.
    if (auto linear = ensure_linear_target(target.width(), target.height(),
                                           previous ? previous->vk_image() : nullptr,
                                           region != nullptr);
        !linear)
        return linear.get_error();
    if (auto encode = ensure_encode_pipeline(target.format()); !encode)
        return encode.get_error();
    track_target(target);
    if (auto solid = ensure_solid_texture(cmds, count); !solid)
        return solid.get_error();

    auto dev = static_cast<VkDevice>(ctx_.device);
    const unsigned slot = submit_slot_;
    auto fence = static_cast<VkFence>(fences_[slot]);
    // The fence is reset just before the submit: a frame abandoned on the way leaves it
    // signalled, and the next wait does not hang on work never submitted.
    if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
        return vk_error("vkWaitForFences timed out reclaiming composite slot");
    auto cb = static_cast<VkCommandBuffer>(command_buffers_[slot]);
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &begin) != VK_SUCCESS)
        return vk_error("vkBeginCommandBuffer failed");
    begin_timing(cb);
    damage_region all{};
    all.set_full();
    plan_frame(target, region ? region : &all, region ? changed : nullptr, previous,
               region != nullptr);
    linear_cb_ = cb;
    linear_target_ = &target;
    linear_pass_open_ = false;
    record_acquires(cb);
    linear_frame f{};
    f.command_buffer = cb;
    f.vk_format = static_cast<unsigned>(k_linear_format);
    f.width = target.width();
    f.height = target.height();
    f.full = pass_full_;
    f.rects = pass_rects_;
    f.rect_count = pass_count_;
    return f;
#else
    (void)target;
    (void)cmds;
    (void)count;
    (void)region;
    (void)changed;
    (void)previous;
    return lx::not_implemented("lx::gfx::vulkan_compositor::begin_linear_frame");
#endif
}

void lx::gfx::vulkan_compositor::begin_linear_pass(lx::color clear) {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!linear_cb_ || !linear_target_ || linear_pass_open_)
        return;
    // As `composite`: the attachment holds linear light, so the clear is decoded.
    begin_composite_pass(linear_cb_, linear_target_->width(), linear_target_->height(), clear);
    linear_pass_open_ = true;
#else
    (void)clear;
#endif
}

void lx::gfx::vulkan_compositor::begin_linear_rect(lx::rect2i rect) {
    if (!linear_cb_ || !linear_pass_open_ || pass_full_)
        return;
    clear_pass_rect(linear_cb_, rect);
}

lx::result<lx::gfx::composite_stats> lx::gfx::vulkan_compositor::end_linear_frame() {
#if defined(LUMEN_HAS_VULKAN) && defined(LUMEN_HAS_SHADERS)
    if (!linear_cb_ || !linear_target_)
        return lx::invalid_argument("end_linear_frame without begin_linear_frame");
    auto cb = static_cast<VkCommandBuffer>(linear_cb_);
    const render_target& target = *linear_target_;
    if (!linear_pass_open_)
        begin_linear_pass(lx::color::rgb(0.f, 0.f, 0.f));
    end_composite_pass(cb);
    write_timestamp(cb, 1);
    linear_pass_open_ = false;

    // The encode pass, as `composite` records it: the intermediate (left in
    // SHADER_READ_ONLY_OPTIMAL by the pass) into the scanout target's transfer function.
    record_encode_pass(cb, target);
    write_timestamp(cb, 2);

    linear_cb_ = nullptr;
    linear_target_ = nullptr;
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) {
        abandon_prepared_blits();
        return vk_error("vkEndCommandBuffer failed");
    }
    const unsigned slot = submit_slot_;
    auto fence = static_cast<VkFence>(fences_[slot]);
    vkResetFences(static_cast<VkDevice>(ctx_.device), 1, &fence);
    composite_stats stats{};
    if (auto submitted = submit_current_slot(true, &stats.out_fence_fd); !submitted) {
        // Nothing ran: the acquires go again, and the fence must not stay unsignalled.
        abandon_prepared_blits();
        VkSubmitInfo none{};
        none.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        (void)vkQueueSubmit(static_cast<VkQueue>(ctx_.queue), 0, &none, fence);
        return submitted.get_error();
    }
    acquired_count_ = 0;
    stats.gpu_serial = slot_serial_[slot];
    finish_frame(target);
    return stats;
#else
    return lx::not_implemented("lx::gfx::vulkan_compositor::end_linear_frame");
#endif
}

void lx::gfx::vulkan_compositor::abandon_linear_frame() {
#ifdef LUMEN_HAS_VULKAN
    if (linear_cb_) {
        auto cb = static_cast<VkCommandBuffer>(linear_cb_);
        if (linear_pass_open_)
            vkCmdEndRendering(cb);
        (void)vkEndCommandBuffer(cb);
    }
#endif
    linear_cb_ = nullptr;
    linear_target_ = nullptr;
    linear_pass_open_ = false;
    abandon_prepared_blits();
}

lx::result<void> lx::gfx::vulkan_compositor::read_back(const render_target& target,
                                                        unsigned char* rgba,
                                                        unsigned capacity) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready() || !target.valid())
        return lx::not_implemented("lx::gfx::vulkan_compositor::read_back");
    const unsigned needed = target.width() * target.height() * 4u;
    if (!rgba || capacity < needed) {
        return lx::invalid_argument("read_back destination too small");
    }
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    // Its own persistent slot: the first read makes the buffer, the fence and the command
    // buffer; later ones create nothing, and the frame slots' fences are left alone.
    if (auto ok = ensure_readback_buffer(sync_read_, needed); !ok)
        return ok;
    if (auto ok = ensure_readback_sync(sync_read_); !ok)
        return ok;
    if (sync_read_.submitted) {
        auto fence = static_cast<VkFence>(sync_read_.fence);
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return vk_error("read_back: the previous read never completed");
    }
    auto fence = static_cast<VkFence>(sync_read_.fence);
    vkResetFences(dev, 1, &fence);
    auto cb = static_cast<VkCommandBuffer>(sync_read_.command_buffer);
    vkResetCommandBuffer(cb, 0);

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);

    image_barrier(cb, static_cast<VkImage>(target.vk_image()), VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);

    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {target.width(), target.height(), 1};
    vkCmdCopyImageToBuffer(cb, static_cast<VkImage>(target.vk_image()),
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           static_cast<VkBuffer>(sync_read_.buffer), 1, &copy);

    image_barrier(cb, static_cast<VkImage>(target.vk_image()),
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_NONE,
                  VK_ACCESS_2_NONE);

    VkBufferMemoryBarrier2 to_host{};
    to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    to_host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.buffer = static_cast<VkBuffer>(sync_read_.buffer);
    to_host.size = VK_WHOLE_SIZE;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = 1;
    dep.pBufferMemoryBarriers = &to_host;
    vkCmdPipelineBarrier2(cb, &dep);
    vkEndCommandBuffer(cb);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
        return vk_error("read_back vkQueueSubmit failed");
    sync_read_.submitted = true;
    if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
        return vk_error("read_back vkWaitForFences timed out");

    // The target is B8G8R8A8; callers expect tightly packed RGBA.
    const auto* src = sync_read_.mapped;
    for (unsigned i = 0; i < needed; i += 4u) {
        rgba[i + 0] = src[i + 2];
        rgba[i + 1] = src[i + 1];
        rgba[i + 2] = src[i + 0];
        rgba[i + 3] = src[i + 3];
    }
    return {};
#else
    (void)target;
    (void)rgba;
    (void)capacity;
    return lx::not_implemented("lx::gfx::vulkan_compositor::read_back");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::read_back_async(unsigned slot,
                                                              const render_target& target,
                                                              const lx::rect2i* rects,
                                                              unsigned count) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready() || !target.valid() || slot >= k_readback_slots)
        return lx::not_implemented("lx::gfx::vulkan_compositor::read_back_async");
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    readback_slot& rb = readbacks_[slot];
    const unsigned w = target.width();
    const unsigned h = target.height();
    const unsigned needed = w * h * 4u;

    if (rb.submitted) {
        // The caller waited for it already (its read landed); this only reclaims the fence.
        auto fence = static_cast<VkFence>(rb.fence);
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return vk_error("read_back_async: the slot's previous read never completed");
        rb.submitted = false;
    }
    if (auto ok = ensure_readback_buffer(rb, needed); !ok)
        return ok;
    if (auto ok = ensure_readback_sync(rb); !ok)
        return ok;
    auto fence = static_cast<VkFence>(rb.fence);
    vkResetFences(dev, 1, &fence);

    auto cb = static_cast<VkCommandBuffer>(rb.command_buffer);
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);

    // After the composites that wrote the target (earlier submissions on this queue).
    image_barrier(cb, static_cast<VkImage>(target.vk_image()), VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);

    // Only the rects asked for, each at its own place in the buffer.
    constexpr unsigned k_max_regions = 32;
    VkBufferImageCopy regions[k_max_regions]{};
    unsigned nregions = 0;
    const auto add = [&](int x, int y, int rw, int rh) {
        const int x0 = x < 0 ? 0 : x;
        const int y0 = y < 0 ? 0 : y;
        const int x1 = x + rw > static_cast<int>(w) ? static_cast<int>(w) : x + rw;
        const int y1 = y + rh > static_cast<int>(h) ? static_cast<int>(h) : y + rh;
        if (x1 <= x0 || y1 <= y0)
            return;
        VkBufferImageCopy& r = regions[nregions++];
        r.bufferOffset = (static_cast<VkDeviceSize>(y0) * w + static_cast<VkDeviceSize>(x0)) * 4u;
        r.bufferRowLength = w;
        r.bufferImageHeight = h;
        r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        r.imageSubresource.layerCount = 1;
        r.imageOffset = {x0, y0, 0};
        r.imageExtent = {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0), 1};
    };
    if (count == 0 || count > k_max_regions) {
        add(0, 0, static_cast<int>(w), static_cast<int>(h));
    } else {
        for (unsigned i = 0; i < count; ++i)
            add(rects[i].x, rects[i].y, rects[i].width, rects[i].height);
    }
    if (nregions > 0)
        vkCmdCopyImageToBuffer(cb, static_cast<VkImage>(target.vk_image()),
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               static_cast<VkBuffer>(rb.buffer), nregions, regions);

    // Back for the next composite, which must not write the image before this read is done
    // (no CPU wait orders them any more).
    VkImageMemoryBarrier2 back{};
    back.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    back.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    back.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    back.dstAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    back.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    back.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    back.image = static_cast<VkImage>(target.vk_image());
    back.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    back.subresourceRange.levelCount = 1;
    back.subresourceRange.layerCount = 1;
    // And the copy's writes made visible to the host that reads the mapping.
    VkBufferMemoryBarrier2 to_host{};
    to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    to_host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.buffer = static_cast<VkBuffer>(rb.buffer);
    to_host.size = VK_WHOLE_SIZE;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = 1;
    dep.pBufferMemoryBarriers = &to_host;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &back;
    vkCmdPipelineBarrier2(cb, &dep);
    vkEndCommandBuffer(cb);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
        return vk_error("read_back_async vkQueueSubmit failed");
    rb.submitted = true;
    return {};
#else
    (void)slot;
    (void)target;
    (void)rects;
    (void)count;
    return lx::not_implemented("lx::gfx::vulkan_compositor::read_back_async");
#endif
}

const unsigned char* lx::gfx::vulkan_compositor::read_back_wait(
    unsigned slot, unsigned long long timeout_ns) const {
#ifdef LUMEN_HAS_VULKAN
    if (slot >= k_readback_slots)
        return nullptr;
    const readback_slot& rb = readbacks_[slot];
    if (!rb.submitted || !rb.fence || !rb.mapped)
        return nullptr;
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto fence = static_cast<VkFence>(rb.fence);
    if (vkWaitForFences(dev, 1, &fence, VK_TRUE, timeout_ns) != VK_SUCCESS)
        return nullptr;
    return rb.mapped;
#else
    (void)slot;
    (void)timeout_ns;
    return nullptr;
#endif
}

bool lx::gfx::vulkan_compositor::read_back_wait_fence(unsigned slot,
                                                      unsigned long long timeout_ns) const {
#ifdef LUMEN_HAS_VULKAN
    if (slot >= k_readback_slots)
        return false;
    const readback_slot& rb = readbacks_[slot];
    // No `rb.mapped` here by design: a dma-buf copy's destination is the client's buffer,
    // and the fence every read-back or copy submit signals is the completion to wait.
    if (!rb.submitted || !rb.fence)
        return false;
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto fence = static_cast<VkFence>(rb.fence);
    return vkWaitForFences(dev, 1, &fence, VK_TRUE, timeout_ns) == VK_SUCCESS;
#else
    (void)slot;
    (void)timeout_ns;
    return false;
#endif
}

void lx::gfx::vulkan_compositor::read_back_free(unsigned slot) {
#ifdef LUMEN_HAS_VULKAN
    if (slot >= k_readback_slots)
        return;
    free_readback_slot(readbacks_[slot]);
#else
    (void)slot;
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_readback_buffer(readback_slot& rb,
                                                                     unsigned needed) {
#ifdef LUMEN_HAS_VULKAN
    if (rb.capacity >= needed)
        return {};
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto phys = static_cast<VkPhysicalDevice>(ctx_.physical_device);
    if (rb.memory) {
        vkUnmapMemory(dev, static_cast<VkDeviceMemory>(rb.memory));
        vkFreeMemory(dev, static_cast<VkDeviceMemory>(rb.memory), nullptr);
    }
    if (rb.buffer)
        vkDestroyBuffer(dev, static_cast<VkBuffer>(rb.buffer), nullptr);
    rb.buffer = rb.memory = nullptr;
    rb.mapped = nullptr;
    rb.capacity = 0;

    // The buffer is made once per size (an output grew, or the first frame).
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = needed;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(dev, &bci, nullptr, &buffer) != VK_SUCCESS)
        return vk_error("read-back vkCreateBuffer failed");
    VkMemoryRequirements reqs{};
    vkGetBufferMemoryRequirements(dev, buffer, &reqs);
    // Cached memory where there is some: the CPU reads every byte of it back.
    int type = find_memory_type(phys, reqs.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                    VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (type < 0)
        type = find_memory_type(phys, reqs.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type < 0) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("no host-visible memory type for read-back");
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = reqs.size;
    mai.memoryTypeIndex = static_cast<uint32_t>(type);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("read-back vkAllocateMemory failed");
    }
    void* mapped = nullptr;
    if (vkBindBufferMemory(dev, buffer, memory, 0) != VK_SUCCESS ||
        vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        vkFreeMemory(dev, memory, nullptr);
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("read-back: buffer bind or map failed");
    }
    rb.buffer = buffer;
    rb.memory = memory;
    rb.mapped = static_cast<unsigned char*>(mapped);
    rb.capacity = needed;
    ++readback_allocations_;
    return {};
#else
    (void)rb;
    (void)needed;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_readback_buffer");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::ensure_readback_sync(readback_slot& rb) {
#ifdef LUMEN_HAS_VULKAN
    if (rb.command_buffer && rb.fence && (!can_export_fence_ || rb.semaphore))
        return {};
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!rb.command_buffer) {
        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = static_cast<VkCommandPool>(ctx_.command_pool);
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(dev, &cbai, &cb) != VK_SUCCESS)
            return vk_error("read-back vkAllocateCommandBuffers failed");
        rb.command_buffer = cb;
    }
    if (!rb.fence) {
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence fence = VK_NULL_HANDLE;
        if (vkCreateFence(dev, &fci, nullptr, &fence) != VK_SUCCESS)
            return vk_error("read-back vkCreateFence failed");
        rb.fence = fence;
    }
    // A slot that copies into a client's dma-buf hands its completion to the client as a
    // sync file, exactly as the frame slots do for KMS.
    if (can_export_fence_ && !rb.semaphore) {
        VkExportSemaphoreCreateInfo export_info{};
        export_info.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        export_info.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        sem_ci.pNext = &export_info;
        VkSemaphore sem = VK_NULL_HANDLE;
        if (vkCreateSemaphore(dev, &sem_ci, nullptr, &sem) == VK_SUCCESS)
            rb.semaphore = sem; // else: copies wait inline, which is correct but serialises
    }
    return {};
#else
    (void)rb;
    return lx::not_implemented("lx::gfx::vulkan_compositor::ensure_readback_sync");
#endif
}

void lx::gfx::vulkan_compositor::free_readback_slot(readback_slot& rb) {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev) {
        rb = {};
        return;
    }
    if (rb.submitted && rb.fence) {
        auto fence = static_cast<VkFence>(rb.fence);
        (void)vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull);
    }
    if (rb.memory) {
        vkUnmapMemory(dev, static_cast<VkDeviceMemory>(rb.memory));
        vkFreeMemory(dev, static_cast<VkDeviceMemory>(rb.memory), nullptr);
    }
    if (rb.buffer)
        vkDestroyBuffer(dev, static_cast<VkBuffer>(rb.buffer), nullptr);
    if (rb.command_buffer) {
        auto cb = static_cast<VkCommandBuffer>(rb.command_buffer);
        vkFreeCommandBuffers(dev, static_cast<VkCommandPool>(ctx_.command_pool), 1, &cb);
    }
    if (rb.fence)
        vkDestroyFence(dev, static_cast<VkFence>(rb.fence), nullptr);
    if (rb.semaphore)
        vkDestroySemaphore(dev, static_cast<VkSemaphore>(rb.semaphore), nullptr);
    rb = {};
#endif
}

lx::gfx::vulkan_compositor::capture_dmabuf* lx::gfx::vulkan_compositor::find_capture_dmabuf(
    unsigned key) {
    for (capture_dmabuf& d : capture_dmabufs_)
        if (d.key == key && key != 0)
            return &d;
    return nullptr;
}

void lx::gfx::vulkan_compositor::wait_capture_copies() {
#ifdef LUMEN_HAS_VULKAN
    auto dev = static_cast<VkDevice>(ctx_.device);
    if (!dev)
        return;
    for (readback_slot& rb : readbacks_)
        if (rb.submitted && rb.fence) {
            auto fence = static_cast<VkFence>(rb.fence);
            (void)vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull);
            rb.submitted = false;
        }
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::capture_dmabuf_import(
    unsigned key, int fd, unsigned offset, unsigned stride, unsigned width, unsigned height,
    lx::fourcc format, unsigned long long modifier) {
#ifdef LUMEN_HAS_VULKAN
    (void)modifier; // LINEAR and the implicit (invalid) are the same layout; anything else
                    // never reaches here (the constraints offer LINEAR only).
    if (!ready())
        return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_import");
    if (key == 0 || fd < 0)
        return lx::invalid_argument("capture dma-buf without a key or fd");
    // XR24/AR24 (DRM XRGB8888/ARGB8888): the constraints' formats, in this compositor's
    // scanout byte order — the copy needs no swizzle.
    constexpr std::uint32_t k_xr24 = 0x34325258u;
    constexpr std::uint32_t k_ar24 = 0x34325241u;
    if (format != k_xr24 && format != k_ar24)
        return lx::invalid_argument("capture dma-buf format is not XR24/AR24");
    if (stride % 4u != 0 || stride < width * 4u)
        return lx::invalid_argument("capture dma-buf stride does not fit its rows");
    if (!capture_dmabuf_importable_)
        return vk_error("capture dma-buf: the device imports no dma-buf memory");
    if (capture_dmabuf* have = find_capture_dmabuf(key)) {
        have->used = ++capture_dmabuf_clock_;
        return {};
    }
    // The allocation the client handed over: the last row ends inside it.
    const off_t size = ::lseek(fd, 0, SEEK_END);
    const unsigned long long needed =
        static_cast<unsigned long long>(offset) + stride * (height - 1ull) + width * 4ull;
    if (size <= 0 || static_cast<unsigned long long>(size) < needed)
        return lx::invalid_argument("capture dma-buf smaller than its frame");
    (void)::lseek(fd, 0, SEEK_SET);

    auto dev = static_cast<VkDevice>(ctx_.device);
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = needed;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(dev, &bci, nullptr, &buffer) != VK_SUCCESS)
        return vk_error("capture dma-buf vkCreateBuffer failed");
    VkMemoryRequirements reqs{};
    vkGetBufferMemoryRequirements(dev, buffer, &reqs);
    std::uint32_t bits = reqs.memoryTypeBits;
    if (bits == 0) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("capture dma-buf: no memory type takes the import");
    }
    unsigned type = 0;
    while ((bits & 1u) == 0) {
        bits >>= 1;
        ++type;
    }
    VkImportMemoryFdInfoKHR import{};
    import.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    // A dup of our own: whatever the driver does with the fd it is handed (the spec lets
    // an implementation take it), the caller's must stay open until it closes it.
    import.fd = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (import.fd < 0) {
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("capture dma-buf: cannot dup the descriptor");
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &import;
    mai.allocationSize = static_cast<VkDeviceSize>(size);
    mai.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &mai, nullptr, &memory) != VK_SUCCESS) {
        ::close(import.fd);
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("capture dma-buf vkAllocateMemory failed");
    }
    ::close(import.fd); // the memory holds its own reference from here
    if (vkBindBufferMemory(dev, buffer, memory, 0) != VK_SUCCESS) {
        vkFreeMemory(dev, memory, nullptr);
        vkDestroyBuffer(dev, buffer, nullptr);
        return vk_error("capture dma-buf vkBindBufferMemory failed");
    }

    // A free slot, else the least recently used (its buffer re-imports when it returns).
    capture_dmabuf* slot = &capture_dmabufs_[0];
    for (capture_dmabuf& d : capture_dmabufs_) {
        if (d.key == 0) {
            slot = &d;
            break;
        }
        if (d.used < slot->used)
            slot = &d;
    }
    // An evicted import stays alive until its last copy lands, exactly like a forgotten
    // one: freeing the memory under a still-executing copy writes into the client's freed
    // dma-buf.
    if (slot->memory || slot->buffer)
        wait_capture_copies();
    if (slot->memory)
        vkFreeMemory(dev, static_cast<VkDeviceMemory>(slot->memory), nullptr);
    if (slot->buffer)
        vkDestroyBuffer(dev, static_cast<VkBuffer>(slot->buffer), nullptr);
    *slot = {key, buffer, memory, offset, stride, width, height, ++capture_dmabuf_clock_};
    ++capture_dmabuf_imports_;
    return {};
#else
    (void)key;
    (void)fd;
    (void)offset;
    (void)stride;
    (void)width;
    (void)height;
    (void)format;
    (void)modifier;
    return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_import");
#endif
}

void lx::gfx::vulkan_compositor::capture_dmabuf_forget(unsigned key) {
#ifdef LUMEN_HAS_VULKAN
    if (capture_dmabuf* d = find_capture_dmabuf(key)) {
        auto dev = static_cast<VkDevice>(ctx_.device);
        if (dev) {
            wait_capture_copies();
            vkFreeMemory(dev, static_cast<VkDeviceMemory>(d->memory), nullptr);
            vkDestroyBuffer(dev, static_cast<VkBuffer>(d->buffer), nullptr);
        }
        *d = {};
    }
#else
    (void)key;
#endif
}

lx::result<int> lx::gfx::vulkan_compositor::capture_dmabuf_copy(unsigned slot, unsigned key,
                                                                const render_target& src,
                                                                const lx::rect2i* rects,
                                                                unsigned count, int dx, int dy) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready() || !src.valid() || slot >= k_readback_slots)
        return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_copy");
    capture_dmabuf* d = find_capture_dmabuf(key);
    if (!d)
        return lx::invalid_argument("capture_dmabuf_copy of an unimported buffer");
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    readback_slot& rb = readbacks_[slot];
    if (auto ok = ensure_readback_sync(rb); !ok)
        return lx::result<int>{ok.get_error()};
    if (rb.submitted) {
        auto fence = static_cast<VkFence>(rb.fence);
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return lx::result<int>{vk_error(
                "capture_dmabuf_copy: the slot's previous copy never completed")};
        rb.submitted = false;
    }
    auto fence = static_cast<VkFence>(rb.fence);
    vkResetFences(dev, 1, &fence);
    auto cb = static_cast<VkCommandBuffer>(rb.command_buffer);
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);

    // After the composites that wrote the source (earlier submissions on this queue).
    image_barrier(cb, static_cast<VkImage>(src.vk_image()), VK_IMAGE_LAYOUT_GENERAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);

    // The asked rects, each row at the client's stride: the buffer places them, the CPU
    // never touches a row.
    constexpr unsigned k_max_regions = 32;
    VkBufferImageCopy regions[k_max_regions]{};
    unsigned nregions = 0;
    const int w = static_cast<int>(src.width());
    const int h = static_cast<int>(src.height());
    const auto add = [&](int x, int y, int rw, int rh) {
        const int sx = x + dx; // the rect is in buffer pixels; the source's are (dx, dy) in
        const int sy = y + dy; // (a wlr-screencopy region, a window at its own origin)
        const int x0 = sx < 0 ? 0 : sx;
        const int y0 = sy < 0 ? 0 : sy;
        const int x1 = sx + rw > w ? w : sx + rw;
        const int y1 = sy + rh > h ? h : sy + rh;
        if (x1 <= x0 || y1 <= y0)
            return;
        VkBufferImageCopy& r = regions[nregions++];
        r.bufferOffset = static_cast<VkDeviceSize>(d->offset) +
                         static_cast<VkDeviceSize>(y + y0 - sy) * d->stride +
                         static_cast<VkDeviceSize>(x + x0 - sx) * 4u;
        r.bufferRowLength = d->stride / 4u;
        r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        r.imageSubresource.layerCount = 1;
        r.imageOffset = {x0, y0, 0};
        r.imageExtent = {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0), 1};
    };
    if (count == 0 || count > k_max_regions) {
        add(0, 0, static_cast<int>(d->width), static_cast<int>(d->height));
    } else {
        for (unsigned i = 0; i < count; ++i)
            add(rects[i].x, rects[i].y, rects[i].width, rects[i].height);
    }
    if (nregions > 0)
        vkCmdCopyImageToBuffer(cb, static_cast<VkImage>(src.vk_image()),
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               static_cast<VkBuffer>(d->buffer), nregions, regions);

    // The source back for the next composite, and the writes visible to whoever reads the
    // client's buffer once the fence says the copy is done.
    VkImageMemoryBarrier2 back{};
    back.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    back.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    back.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    back.dstAccessMask =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    back.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    back.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    back.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    back.image = static_cast<VkImage>(src.vk_image());
    back.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    back.subresourceRange.levelCount = 1;
    back.subresourceRange.layerCount = 1;
    VkBufferMemoryBarrier2 to_host{};
    to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_HOST_WRITE_BIT;
    to_host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.buffer = static_cast<VkBuffer>(d->buffer);
    to_host.size = VK_WHOLE_SIZE;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = 1;
    dep.pBufferMemoryBarriers = &to_host;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &back;
    vkCmdPipelineBarrier2(cb, &dep);
    vkEndCommandBuffer(cb);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    VkSemaphore sem = static_cast<VkSemaphore>(rb.semaphore);
    if (sem) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &sem;
    }
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture_dmabuf_copy vkQueueSubmit failed")};
    rb.submitted = true;
    if (!sem) {
        // No sync files: the copy has to complete here (the frame path's fallback too). The
        // slot stays marked — the fence is signalled, a waiter reclaims it instantly.
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return lx::result<int>{vk_error("capture_dmabuf_copy vkWaitForFences timed out")};
        return -1;
    }
    VkSemaphoreGetFdInfoKHR get{};
    get.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    get.semaphore = sem;
    get.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    auto get_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
    int fd_out = -1;
    if (!get_fd || get_fd(dev, &get, &fd_out) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture_dmabuf_copy: no sync file for the copy")};
    // A successful export may hand back -1: the semaphore was already signalled — the copy
    // completed before the export ran. That is the documented -1 (already completed)
    // return, the frame path's own reading of this call (:2811 treats fd < 0 as
    // not-exported, never as failure); the slot's fence stays signalled for the reclaimer.
    return fd_out;
#else
    (void)slot;
    (void)key;
    (void)src;
    (void)rects;
    (void)count;
    (void)dx;
    (void)dy;
    return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_copy");
#endif
}

lx::result<int> lx::gfx::vulkan_compositor::capture_dmabuf_fill(unsigned slot, unsigned key) {
#ifdef LUMEN_HAS_VULKAN
    if (!ready() || slot >= k_readback_slots)
        return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_fill");
    capture_dmabuf* d = find_capture_dmabuf(key);
    if (!d)
        return lx::invalid_argument("capture_dmabuf_fill of an unimported buffer");
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    readback_slot& rb = readbacks_[slot];
    if (auto ok = ensure_readback_sync(rb); !ok)
        return lx::result<int>{ok.get_error()};
    if (rb.submitted) {
        auto fence = static_cast<VkFence>(rb.fence);
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return lx::result<int>{vk_error(
                "capture_dmabuf_fill: the slot's previous copy never completed")};
        rb.submitted = false;
    }
    auto fence = static_cast<VkFence>(rb.fence);
    vkResetFences(dev, 1, &fence);
    auto cb = static_cast<VkCommandBuffer>(rb.command_buffer);
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);
    // 0xFF000000 little-endian: B, G, R zero, the padding byte opaque — the same black the
    // shm curtain writes.
    vkCmdFillBuffer(cb, static_cast<VkBuffer>(d->buffer), 0, VK_WHOLE_SIZE, 0xFF000000u);
    VkBufferMemoryBarrier2 to_host{};
    to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    to_host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.buffer = static_cast<VkBuffer>(d->buffer);
    to_host.size = VK_WHOLE_SIZE;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = 1;
    dep.pBufferMemoryBarriers = &to_host;
    vkCmdPipelineBarrier2(cb, &dep);
    vkEndCommandBuffer(cb);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    VkSemaphore sem = static_cast<VkSemaphore>(rb.semaphore);
    if (sem) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &sem;
    }
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture_dmabuf_fill vkQueueSubmit failed")};
    rb.submitted = true;
    if (!sem) {
        if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
            return lx::result<int>{vk_error("capture_dmabuf_fill vkWaitForFences timed out")};
        return -1;
    }
    VkSemaphoreGetFdInfoKHR get{};
    get.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    get.semaphore = sem;
    get.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    auto get_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
    int fd_out = -1;
    if (!get_fd || get_fd(dev, &get, &fd_out) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture_dmabuf_fill: no sync file for the fill")};
    // As the copy's: -1 from a successful export is the fill already completed, not a
    // failure.
    return fd_out;
#else
    (void)slot;
    (void)key;
    return lx::not_implemented("lx::gfx::vulkan_compositor::capture_dmabuf_fill");
#endif
}

lx::result<void> lx::gfx::vulkan_compositor::capture_view_target(render_target& slot,
                                                                 unsigned width,
                                                                 unsigned height) {
    if (slot.valid() && slot.width() == width && slot.height() == height)
        return {};
    auto made = render_target::create(ctx_, width, height, lx::pixel_format::argb8888);
    if (!made)
        return made.get_error();
    slot = std::move(made).value();
    return {};
}

lx::result<int> lx::gfx::vulkan_compositor::capture_sample_fence() {
#ifdef LUMEN_HAS_VULKAN
    if (!ready() || !can_export_fence_)
        return -1;
    auto dev = static_cast<VkDevice>(ctx_.device);
    auto queue = static_cast<VkQueue>(ctx_.queue);
    if (!sample_semaphore_) {
        VkExportSemaphoreCreateInfo export_info{};
        export_info.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        export_info.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        sem_ci.pNext = &export_info;
        VkSemaphore sem = VK_NULL_HANDLE;
        if (vkCreateSemaphore(dev, &sem_ci, nullptr, &sem) != VK_SUCCESS)
            return lx::result<int>{vk_error("capture fence vkCreateSemaphore failed")};
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT; // the first wait (nothing submitted yet)
        VkFence fence = VK_NULL_HANDLE;
        if (vkCreateFence(dev, &fci, nullptr, &fence) != VK_SUCCESS) {
            // Pair them in the members only once both exist: a semaphore without its
            // fence would make the next call wait on VK_NULL_HANDLE.
            vkDestroySemaphore(dev, sem, nullptr);
            return lx::result<int>{vk_error("capture fence vkCreateFence failed")};
        }
        sample_semaphore_ = sem;
        sample_fence_ = fence;
    }
    auto sem = static_cast<VkSemaphore>(sample_semaphore_);
    auto fence = static_cast<VkFence>(sample_fence_);
    if (vkWaitForFences(dev, 1, &fence, VK_TRUE, 1'000'000'000ull) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture fence: the previous one never completed")};
    vkResetFences(dev, 1, &fence);
    if (sample_command_buffer_) {
        // Kept until the fence above signalled: freeing a pending buffer is not allowed.
        auto old = static_cast<VkCommandBuffer>(sample_command_buffer_);
        vkFreeCommandBuffers(dev, static_cast<VkCommandPool>(ctx_.command_pool), 1, &old);
        sample_command_buffer_ = nullptr;
    }
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = static_cast<VkCommandPool>(ctx_.command_pool);
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(dev, &cbai, &cb) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture fence vkAllocateCommandBuffers failed")};
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &begin);
    // A global barrier: its first scope is every command submitted to the queue so far —
    // the capture composite this follows included.
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cb, &dep);
    vkEndCommandBuffer(cb);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &sem;
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS) {
        vkFreeCommandBuffers(dev, static_cast<VkCommandPool>(ctx_.command_pool), 1, &cb);
        return lx::result<int>{vk_error("capture fence vkQueueSubmit failed")};
    }
    sample_command_buffer_ = cb;
    VkSemaphoreGetFdInfoKHR get{};
    get.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    get.semaphore = sem;
    get.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    auto get_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
    int fd = -1;
    if (!get_fd || get_fd(dev, &get, &fd) != VK_SUCCESS)
        return lx::result<int>{vk_error("capture fence: no sync file")};
    // -1 from a successful export: everything submitted so far — this sample included —
    // had already completed; the documented "the device exports none" -1, nothing to
    // follow. The fence stays for the next call's wait.
    return fd;
#else
    return -1;
#endif
}
