module;

// wl_buffer tracking (shm and dma-buf), texture retirement and shm staging, plus the
// staging hook for compositor-drawn textures (cursor, server-side frames). Part of the
// protocol wire split; shared declarations live in the :wire partition (wire.cppm).

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stddef.h>
#include <stdint.h>

#include <wayland-server.h>

module lx.compositor:wire_buffer;

import std;

import lx.foundation;
import lx.wayland.server;
import lx.gfx;
import lx.trace;
import lx.input;
import :surface;
import :surface_tree;
import :toplevel;
import :output;
import :wire;
import lx.compositor;


namespace lx::compositor::wire {

namespace {

constexpr unsigned k_max_buffers = 512;

buffer_obj buffers[k_max_buffers]{};
shm_buffer_listener shm_listeners[k_max_buffers]{};

} // namespace

buffer_obj* alloc_buffer() {
    for (auto& b : buffers)
        if (!b.used) {
            b = {};
            b.used = true;
            return &b;
        }
    return nullptr;
}

namespace {

/// Textures closing windows' ghosts still draw (window animations), with how many ghosts
/// hold each and whether a retirement waits for the last of them.
struct texture_hold {
    unsigned id = 0;
    unsigned count = 0;
    bool retire = false;
};
constexpr unsigned k_max_texture_holds = 128;
texture_hold g_texture_holds[k_max_texture_holds]{};
/// Entries of `g_texture_holds` in use: none (always, with animations off) costs one test.
unsigned g_texture_hold_count = 0;
/// Retirements held back until the next tick (`protocol_context::defer_retire`).
constexpr unsigned k_max_deferred_retires = 64;
unsigned g_deferred_retires[k_max_deferred_retires]{};
unsigned g_deferred_count = 0;

void retire_texture_now(unsigned texture_id);

} // namespace

/// Queues a dated retirement for a texture.
///
/// Dated, because queue order alone is not enough: a snapshot published while the texture
/// was alive can still be waiting to composite, and it references the texture by id. Being
/// one frame conservative costs a frame of texture memory; being one frame early drops a
/// texture out from under a draw.
void retire_texture(unsigned texture_id) {
    if (!g_ctx || !g_ctx->textures || texture_id == 0)
        return;
    // A ghost holds it: retired when the ghost lets go.
    if (g_texture_hold_count > 0)
        for (texture_hold& h : g_texture_holds)
            if (h.count > 0 && h.id == texture_id) {
                h.retire = true;
                return;
            }
    if (g_ctx->defer_retire && g_deferred_count < k_max_deferred_retires) {
        g_deferred_retires[g_deferred_count++] = texture_id;
        return;
    }
    retire_texture_now(texture_id);
}

bool hold_texture(unsigned texture_id) {
    if (texture_id == 0)
        return true;
    // A retirement asked for in this dispatch, not queued yet, becomes the hold's.
    bool retire = false;
    for (unsigned i = 0; i < g_deferred_count;) {
        if (g_deferred_retires[i] == texture_id) {
            g_deferred_retires[i] = g_deferred_retires[--g_deferred_count];
            retire = true;
        } else {
            ++i;
        }
    }
    texture_hold* free_slot = nullptr;
    for (texture_hold& h : g_texture_holds) {
        if (h.count > 0 && h.id == texture_id) {
            ++h.count;
            h.retire = h.retire || retire;
            return true;
        }
        if (h.count == 0 && !free_slot)
            free_slot = &h;
    }
    if (!free_slot) {
        if (retire)
            retire_texture_now(texture_id);
        return false;
    }
    *free_slot = {texture_id, 1, retire};
    ++g_texture_hold_count;
    return true;
}

void release_texture(unsigned texture_id) {
    for (texture_hold& h : g_texture_holds) {
        if (h.count == 0 || h.id != texture_id)
            continue;
        if (--h.count == 0) {
            const bool retire = h.retire;
            h = {};
            --g_texture_hold_count;
            if (retire)
                retire_texture(texture_id);
        }
        return;
    }
}

void flush_deferred_retires() {
    const unsigned n = g_deferred_count;
    g_deferred_count = 0;
    for (unsigned i = 0; i < n; ++i)
        retire_texture_now(g_deferred_retires[i]);
}

namespace {

void retire_texture_now(unsigned texture_id) {
    if (!g_ctx || !g_ctx->textures || texture_id == 0)
        return;
    texture_update forget{};
    forget.kind = texture_update::op::forget;
    forget.texture_id = texture_id;
    forget.retire_after_frame = g_ctx->frame_index + 1;
    forget.visible_from_frame = g_ctx->building_frame;
    (void)g_ctx->textures->try_push(forget);
    // The CPU store keeps a texture's pixels for its lifetime; once the render thread has
    // applied this forget and let go of the slots, `collect` frees them.
    if (g_ctx->shm_store)
        g_ctx->shm_store->retire(texture_id);
    if (g_ctx->headless)
        g_ctx->headless->forget_texture(texture_id);
}

} // namespace

namespace {

/// True while some surface is still showing this buffer.
bool buffer_is_displayed(struct wl_resource* buffer_resource) {
    if (!buffer_resource)
        return false;
    for (auto& s : surfaces) {
        if (s.used && s.current.buffer == buffer_resource)
            return true;
    }
    return false;
}

} // namespace

void destroy_buffer(buffer_obj* b) {
    if (!b || !b->used)
        return;
    // The buffer object is going: the get_release callbacks handed to it answer now —
    // nothing will ever retire it again (done rather than never).
    release_cbs_fire_now(b->release_cbs);

    // Destroying a wl_buffer does not take the content off the screen. The protocol is
    // explicit that a surface keeps displaying what it was given until a new buffer is
    // committed, and clients rely on it — the usual pattern is attach, commit, destroy the
    // buffer object immediately, because the compositor has either copied the pixels (shm)
    // or holds its own reference (dma-buf, via a duplicated fd).
    //
    // Retiring here regardless is what made a window render for about a second and then
    // vanish: the texture was dropped while the scene was still drawing it, and every
    // frame after that skipped the draw. The retirement belongs where the surface stops
    // referencing the content — a new commit, or the surface being destroyed.
    const unsigned texture_id =
        g_ctx && g_ctx->surfaces ? g_ctx->surfaces->texture_for(b->id) : 0;
    if (texture_id != 0 && !buffer_is_displayed(b->resource))
        retire_texture(texture_id);
    // The surface manager's record goes with the object (it owns duplicated plane fds);
    // a surface still showing the content keeps the texture id itself.
    if (g_ctx && g_ctx->surfaces)
        g_ctx->surfaces->forget_buffer(b->id);

    b->dmabuf = {};
    *b = {};
}

/// wl_shm numbers ARGB8888 and XRGB8888 0 and 1 rather than by fourcc; every other format
/// in the enum is already a DRM fourcc.
lx::fourcc shm_format_to_fourcc(uint32_t shm_format) {
    switch (shm_format) {
    case WL_SHM_FORMAT_ARGB8888:
        return static_cast<lx::fourcc>(lx::pixel_format::argb8888);
    case WL_SHM_FORMAT_XRGB8888:
        return static_cast<lx::fourcc>(lx::pixel_format::xrgb8888);
    default:
        return static_cast<lx::fourcc>(shm_format);
    }
}

/// Channel order of the rows `stage_shm_pixels` will produce, which is not always the
/// client's: the Vulkan path samples RGBA textures, so it pays for a swizzle.
lx::fourcc staged_shm_format(wl_shm_buffer* shm) {
    if (!shm)
        return static_cast<lx::fourcc>(lx::pixel_format::rgba8888);
    if (g_ctx && g_ctx->shm_native_format)
        return shm_format_to_fourcc(wl_shm_buffer_get_format(shm));
    return static_cast<lx::fourcc>(lx::pixel_format::rgba8888);
}

namespace {
/// Copies rect `r` of the client's buffer (`data` at `stride`) to `dst` (where the rect's
/// first pixel goes, rows `dst_stride` apart), converting to the staged channel order.
void copy_shm_rect(const unsigned char* data, unsigned stride, uint32_t fmt, bool native,
                   lx::rect2i r, unsigned char* dst, unsigned dst_stride) {
    const unsigned rw = static_cast<unsigned>(r.width);
    const unsigned rh = static_cast<unsigned>(r.height);
    const unsigned row_bytes = rw * 4u;
    const auto* src = data + static_cast<size_t>(r.y) * stride + static_cast<size_t>(r.x) * 4u;
    if (native) {
        // Nothing to reorder — a contiguous client buffer staged whole is one memcpy for
        // the frame, and anything else is a memcpy per row.
        if (stride == dst_stride && row_bytes == dst_stride) {
            std::memcpy(dst, src, static_cast<size_t>(row_bytes) * rh);
            return;
        }
        for (unsigned y = 0; y < rh; ++y)
            std::memcpy(dst + static_cast<size_t>(y) * dst_stride,
                        src + static_cast<size_t>(y) * stride, row_bytes);
        return;
    }
    const bool swap_rb = fmt == WL_SHM_FORMAT_ARGB8888 || fmt == WL_SHM_FORMAT_XRGB8888;
    const uint32_t alpha_fill = fmt == WL_SHM_FORMAT_XRGB8888 ? 0xFF000000u : 0u;
    for (unsigned y = 0; y < rh; ++y) {
        const auto* src_row = reinterpret_cast<const uint32_t*>(src + static_cast<size_t>(y) * stride);
        auto* dst_row = reinterpret_cast<uint32_t*>(dst + static_cast<size_t>(y) * dst_stride);
        for (unsigned x = 0; x < rw; ++x) {
            // Word-at-a-time so the loop vectorises; the byte-wise form did not.
            const uint32_t p = src_row[x];
            dst_row[x] = swap_rb ? (((p & 0xFF00FF00u) | ((p & 0x00FF0000u) >> 16) |
                                     ((p & 0x000000FFu) << 16)) |
                                    alpha_fill)
                                 : p;
        }
    }
}
} // namespace

/// Copies the client's shm pixels into compositor-owned staging. Must run on every commit:
/// a client is free to redraw into the same wl_buffer.
///
/// Which staging is used depends on how the render thread consumes it — see
/// `shm_pixel_store` and `shm_upload_pool`. Exactly one of `token_out` / `pool_token_out` is
/// set.
const unsigned char* stage_shm_pixels(buffer_obj* buf, wl_shm_buffer* shm, unsigned texture_id,
                                      lx::rect2i region, unsigned long long& token_out,
                                      unsigned long long& pool_token_out,
                                      const surface_damage_history* history,
                                      lx::surface_id surface) {
    lx::trace::scoped_span span{"wayland", "shm.stage"};
    token_out = 0;
    pool_token_out = 0;
    if (!buf || !shm || !g_ctx)
        return nullptr;

    const int stride = wl_shm_buffer_get_stride(shm);
    const uint32_t fmt = wl_shm_buffer_get_format(shm);
    if (buf->width == 0 || buf->height == 0 || stride <= 0)
        return nullptr;
    const bool native = g_ctx->shm_native_format;
    const lx::rect2i full{0, 0, static_cast<int>(buf->width), static_cast<int>(buf->height)};

    if (g_ctx->shm_store) {
        // The CPU compositor samples the store's slot as the texture itself, so the slot
        // always holds a whole image; only the rects that changed since the content it
        // already has are rewritten. A typing terminal rewrites a line, not the window.
        const unsigned dst_stride = buf->width * 4u;
        shm_pixel_store::stamp held{};
        const shm_pixel_store::stamp now{surface, history ? history->seq : 0};
        unsigned char* image = g_ctx->shm_store->acquire(texture_id, dst_stride * buf->height,
                                                            token_out, now, &held);
        if (!image)
            return nullptr;
        client_damage rects{};
        if (history)
            rects = shm_store_damage(*history, held, surface, buf->width, buf->height);
        else
            rects.add(full);
        wl_shm_buffer_begin_access(shm);
        const auto* data = static_cast<const unsigned char*>(wl_shm_buffer_get_data(shm));
        for (unsigned i = 0; i < rects.count; ++i) {
            const lx::rect2i& r = rects.rects[i];
            copy_shm_rect(data, static_cast<unsigned>(stride), fmt, native, r,
                          image + static_cast<size_t>(r.y) * dst_stride +
                              static_cast<size_t>(r.x) * 4u,
                          dst_stride);
        }
        wl_shm_buffer_end_access(shm);
        return image;
    }

    // The transient pool carries just the region, packed at its own width, where the
    // backend uploads regions (GL); the Vulkan upload takes whole images.
    const bool whole = region.width <= 0 || region.height <= 0 || !g_ctx->shm_regions ||
                       (region.x == 0 && region.y == 0 &&
                        static_cast<unsigned>(region.width) == buf->width &&
                        static_cast<unsigned>(region.height) == buf->height);
    if (whole)
        region = full;
    const unsigned dst_stride = static_cast<unsigned>(region.width) * 4u;
    const unsigned bytes = dst_stride * static_cast<unsigned>(region.height);
    unsigned char* out = nullptr;
    if (g_ctx->shm_pool)
        out = g_ctx->shm_pool->acquire(bytes, pool_token_out, g_ctx->now_ns);
    if (!out)
        return nullptr;
    wl_shm_buffer_begin_access(shm);
    copy_shm_rect(static_cast<const unsigned char*>(wl_shm_buffer_get_data(shm)),
                  static_cast<unsigned>(stride), fmt, native, region, out, dst_stride);
    wl_shm_buffer_end_access(shm);
    return out;
}

unsigned direct_shm_upload(wl_resource* buffer, wl_shm_buffer* shm, buffer_obj* buf,
                           lx::rect2i region, const unsigned char*& pixels, unsigned& stride) {
    if (!g_ctx || !g_ctx->shm_direct || !g_ctx->textures || !buffer || !shm || !buf)
        return 0;
    const uint32_t fmt = wl_shm_buffer_get_format(shm);
    const int client_stride = wl_shm_buffer_get_stride(shm);
    if ((fmt != WL_SHM_FORMAT_ARGB8888 && fmt != WL_SHM_FORMAT_XRGB8888) || client_stride <= 0 ||
        buf->width == 0 || buf->height == 0)
        return 0;
    if (region.width <= 0 || region.height <= 0)
        region = {0, 0, static_cast<int>(buf->width), static_cast<int>(buf->height)};
    // The pointer is computed here, where the buffer is known to be alive; the pool
    // reference keeps the mapping it points into until `retire`.
    const auto* base = static_cast<const unsigned char*>(wl_shm_buffer_get_data(shm));
    const auto* first = base + static_cast<size_t>(region.y) * static_cast<unsigned>(client_stride) +
                        static_cast<size_t>(region.x) * 4u;
    wl_shm_pool* pool = wl_shm_buffer_ref_pool(shm);
    const unsigned handle = g_ctx->shm_direct->add(buffer, shm, pool, first,
                                                      static_cast<unsigned>(client_stride), region);
    if (!handle) {
        wl_shm_pool_unref(pool);
        return 0;
    }
    pixels = first;
    stride = static_cast<unsigned>(client_stride);
    return handle;
}

void bind_shm_direct(protocol_context& ctx) {
    if (!ctx.shm_direct)
        return;
    shm_direct_uploads::hooks h{};
    h.begin_access = [](void* shm) { wl_shm_buffer_begin_access(static_cast<wl_shm_buffer*>(shm)); };
    h.end_access = [](void* shm) { wl_shm_buffer_end_access(static_cast<wl_shm_buffer*>(shm)); };
    h.release = [](void* buffer) {
        fire_release_callbacks_for_buffer(static_cast<wl_resource*>(buffer));
        wl_buffer_send_release(static_cast<wl_resource*>(buffer));
    };
    h.unref_pool = [](void* pool) { wl_shm_pool_unref(static_cast<wl_shm_pool*>(pool)); };
    ctx.shm_direct->bind(h, ctx.shm_pool);
}

lx::buffer_id next_buffer_id() {
    static unsigned n = 1;
    return lx::buffer_id{n++};
}

namespace {

// ── wl_buffer ──────────────────────────────────────────────────────────────

/// A wl_buffer object is going away (either kind).
void buffer_gone(struct wl_resource* resource, buffer_obj* b) {
    // The tracker may still hold this buffer — the surface's content, or read by a frame in
    // flight: it forgets the resource now rather than release it after the client freed it,
    // and keeps the record until nothing samples the import. An explicit-sync release point
    // still owed goes with it (signalled after the last composite that read the buffer), so
    // the client cannot recycle the memory while the GPU reads it.
    bool adopted = false;
    if (g_ctx && g_ctx->lifecycle)
        adopted = g_ctx->lifecycle->on_buffer_destroyed(
            resource, b ? b->release.timeline : 0u, b ? b->release.point : 0ull);
    // Likewise an upload still to read it: it keeps a copy, made now while it is readable.
    if (g_ctx && g_ctx->shm_direct)
        g_ctx->shm_direct->on_buffer_gone(resource);
    // Explicit sync: a release point no lifecycle record took (the buffer was never
    // sampled, or already released) is signalled now.
    if (b) {
        if (adopted)
            b->release = {}; // the record holds its timeline reference now
        else
            sync_point_signal_now(b->release);
    }
    // A screen capture's import of it on the render thread goes with it.
    capture_buffer_gone(resource, b);
    // Before the references below are dropped: it asks whether a surface still shows it.
    if (b)
        destroy_buffer(b);
    // Queued content updates attaching it drop the attach (their other state stays).
    cu_buffer_gone(resource);
    // No surface may keep naming the dead object. A pending or cached attach of it is
    // dropped — its contents are undefined now, and keeping the previous content is the
    // safe reading — and content already on screen stays there without its object.
    for (auto& s : surfaces) {
        if (!s.used)
            continue;
        if (s.pending.buffer == resource) {
            s.pending.buffer = nullptr;
            s.pending.buffer_set = false;
        }
        if (s.cached.buffer == resource) {
            s.cached.buffer = nullptr;
            s.cached.buffer_set = false;
        }
        if (s.current.buffer == resource)
            s.current.buffer = nullptr;
    }
}

} // namespace

/// Destructor of the dma-buf wl_buffers this file creates itself.
void buffer_destroy_resource(struct wl_resource* resource) {
    auto* b = static_cast<buffer_obj*>(wl_resource_get_user_data(resource));
    buffer_gone(resource, b && b->used && b->resource == resource ? b : nullptr);
}

namespace {

void shm_buffer_destroyed(struct wl_listener* listener, void* data) {
    auto* l = reinterpret_cast<shm_buffer_listener*>(listener);
    wl_list_remove(&listener->link);
    wl_list_init(&listener->link);
    buffer_obj* b = l->owner;
    l->owner = nullptr;
    buffer_gone(static_cast<wl_resource*>(data), b);
}

} // namespace

extern const struct wl_buffer_interface buffer_impl = {
    .destroy = [](struct wl_client*, struct wl_resource* resource) {
        wl_resource_destroy(resource);
    },
};

/// The record of a wl_buffer: user data for the dma-buf buffers created here, the destroy
/// listener for shm buffers (libwayland's objects). O(1) either way.
buffer_obj* find_buffer(wl_resource* res) {
    if (!res)
        return nullptr;
    if (wl_resource_instance_of(res, &wl_buffer_interface, &buffer_impl)) {
        auto* b = static_cast<buffer_obj*>(wl_resource_get_user_data(res));
        return b && b->used && b->resource == res ? b : nullptr;
    }
    if (wl_listener* l = wl_resource_get_destroy_listener(res, shm_buffer_destroyed))
        return reinterpret_cast<shm_buffer_listener*>(l)->owner;
    return nullptr;
}

/// Starts tracking a wl_shm buffer the first time a surface names it — at attach, so that
/// destroying it before the commit is seen too.
buffer_obj* track_shm_buffer(wl_resource* res, wl_shm_buffer* shm) {
    if (auto* known = find_buffer(res))
        return known;
    if (!shm)
        return nullptr;
    buffer_obj* b = alloc_buffer();
    if (!b)
        return nullptr;
    b->resource = res;
    b->is_shm = true;
    b->id = next_buffer_id();
    b->width = static_cast<unsigned>(wl_shm_buffer_get_width(shm));
    b->height = static_cast<unsigned>(wl_shm_buffer_get_height(shm));
    auto& l = shm_listeners[static_cast<unsigned>(b - buffers)];
    l = {};
    l.owner = b;
    l.listener.notify = shm_buffer_destroyed;
    wl_resource_add_destroy_listener(res, &l.listener);
    return b;
}

/// Compositor textures (the software cursor, server-side frames): a premultiplied ARGB image
/// padded into a `canvas_w` x `canvas_h` canvas and queued like any shm texture, in the
/// order the active backend samples (native for CPU, RGBA otherwise).
bool stage_image(void* user, unsigned texture_id, const uint32_t* argb, unsigned width,
                 unsigned height, unsigned stride_px, unsigned canvas_w, unsigned canvas_h) {
    auto* ctx = static_cast<protocol_context*>(user);
    if (!ctx || !ctx->textures || !argb || canvas_w == 0 || canvas_h == 0)
        return false;
    const unsigned bytes = canvas_w * canvas_h * 4u;
    unsigned long long token = 0;
    unsigned long long pool_token = 0;
    unsigned char* out = nullptr;
    if (ctx->shm_pool)
        out = ctx->shm_pool->acquire(bytes, pool_token, ctx->now_ns);
    else if (ctx->shm_store)
        out = ctx->shm_store->acquire(texture_id, bytes, token);
    if (!out)
        return false;
    const bool native = ctx->shm_native_format;
    for (unsigned y = 0; y < canvas_h; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(out + static_cast<size_t>(y) * canvas_w * 4u);
        for (unsigned x = 0; x < canvas_w; ++x) {
            const uint32_t p =
                (y < height && x < width) ? argb[static_cast<size_t>(y) * stride_px + x] : 0u;
            row[x] = native ? p
                            : ((p & 0xFF00FF00u) | ((p & 0x00FF0000u) >> 16) |
                               ((p & 0x000000FFu) << 16));
        }
    }
    texture_update update{};
    update.kind = texture_update::op::shm;
    update.texture_id = texture_id;
    update.visible_from_frame = ctx->building_frame;
    update.width = canvas_w;
    update.height = canvas_h;
    update.stride = canvas_w * 4u;
    update.format = native ? static_cast<lx::fourcc>(lx::pixel_format::argb8888)
                           : static_cast<lx::fourcc>(lx::pixel_format::rgba8888);
    update.pixels = out;
    update.shm_token = token;
    update.shm_pool_token = pool_token;
    if (!ctx->textures->try_push(update)) {
        if (token && ctx->shm_store)
            ctx->shm_store->release(token);
        if (pool_token && ctx->shm_pool)
            ctx->shm_pool->release(pool_token);
        return false;
    }
    return true;
}

void retire_image(void*, unsigned texture_id) { retire_texture(texture_id); }

void buffer_release_now(wl_resource* buffer) {
    if (!buffer)
        return;
    fire_release_callbacks_for_buffer(buffer);
    if (buffer_obj* b = find_buffer(buffer))
        sync_point_signal_now(b->release);
    wl_buffer_send_release(buffer);
}

} // namespace lx::compositor::wire

