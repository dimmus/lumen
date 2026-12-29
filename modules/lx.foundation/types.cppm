export module lx.foundation:types;

import std;

export namespace lx {

/// A fixed-capacity table whose storage is allocated `Block` slots at a time, the first time
/// a slot of the block is written. Fixed arrays of a few hundred records sized for the worst
/// case were resident from start-up, because constructing the owner writes every slot (the
/// records have non-zero defaults): a desktop with a few windows paid for 256. Here an
/// untouched block reads as default records and costs a pointer.
///
/// - `operator[]` (non-const) allocates the slot's block; `operator[] const` does not and
///   reads a default `T` for a block never touched.
/// - Iteration visits the allocated blocks only. Every slot of an untouched block is a
///   default `T`, which a table's loops skip as unused anyway; a search for a free slot
///   must index (`operator[]`), or it would never reach an untouched block.
/// - Blocks are kept once allocated (a high-water mark, like the array's pages were).
///
/// Single-threaded, like the tables it holds.
template <class T, unsigned N, unsigned Block = 16>
class sparse_slots {
    static_assert(N % Block == 0, "whole blocks");
    using block_type = std::array<T, Block>;

public:
    static constexpr unsigned k_blocks = N / Block;

    [[nodiscard]] T& operator[](unsigned i) { return block(i / Block)[i % Block]; }
    [[nodiscard]] const T& operator[](unsigned i) const {
        const auto& b = blocks_[i / Block];
        return b ? (*b)[i % Block] : empty();
    }
    [[nodiscard]] static constexpr unsigned size() { return N; }

    template <bool Const>
    class basic_iterator {
    public:
        using owner = std::conditional_t<Const, const sparse_slots, sparse_slots>;
        using reference = std::conditional_t<Const, const T&, T&>;
        basic_iterator(owner* o, unsigned i) : o_{o}, i_{i} { skip(); }
        reference operator*() const { return (*o_->blocks_[i_ / Block])[i_ % Block]; }
        basic_iterator& operator++() {
            ++i_;
            skip();
            return *this;
        }
        bool operator==(const basic_iterator& other) const { return i_ == other.i_; }

    private:
        void skip() {
            while (i_ < N && !o_->blocks_[i_ / Block])
                i_ = (i_ / Block + 1) * Block;
        }
        owner* o_;
        unsigned i_;
    };
    [[nodiscard]] basic_iterator<false> begin() { return {this, 0}; }
    [[nodiscard]] basic_iterator<false> end() { return {this, N}; }
    [[nodiscard]] basic_iterator<true> begin() const { return {this, 0}; }
    [[nodiscard]] basic_iterator<true> end() const { return {this, N}; }

    /// Blocks allocated (diagnostics, tests).
    [[nodiscard]] unsigned blocks_allocated() const {
        unsigned n = 0;
        for (const auto& b : blocks_)
            n += b ? 1u : 0u;
        return n;
    }

private:
    block_type& block(unsigned b) {
        auto& p = blocks_[b];
        if (!p)
            p = std::make_unique<block_type>();
        return *p;
    }
    static const T& empty() {
        static const T e{};
        return e;
    }
    std::unique_ptr<block_type> blocks_[k_blocks]{};
};

struct point2i {
    int x = 0;
    int y = 0;
    constexpr point2i() = default;
    constexpr point2i(int x_, int y_) : x{x_}, y{y_} {}
    constexpr point2i operator+(point2i o) const { return {x + o.x, y + o.y}; }
};

struct size2i {
    int width = 0;
    int height = 0;
    constexpr size2i() = default;
    constexpr size2i(int w, int h) : width{w}, height{h} {}
    [[nodiscard]] constexpr bool empty() const { return width <= 0 || height <= 0; }
};

struct rect2i {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    [[nodiscard]] constexpr point2i origin() const { return {x, y}; }
    [[nodiscard]] constexpr size2i size() const { return {width, height}; }
    [[nodiscard]] constexpr bool contains(point2i p) const;
};

/// A rectangle with fractional edges: a buffer source box (wp_viewport.set_source is in
/// 24.8 fixed point, then multiplied by the buffer scale). `float` holds every 24.8 value
/// up to 2^15 exactly, which covers every buffer a GPU can allocate.
struct rect2f {
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
    constexpr rect2f() = default;
    constexpr rect2f(float x_, float y_, float w, float h) : x{x_}, y{y_}, width{w}, height{h} {}
    constexpr rect2f(int x_, int y_, int w, int h)
        : x{static_cast<float>(x_)}, y{static_cast<float>(y_)}, width{static_cast<float>(w)},
          height{static_cast<float>(h)} {}
    /// Every integer rect is a fractional one (a crop on whole texels).
    constexpr rect2f(rect2i r) : rect2f{r.x, r.y, r.width, r.height} {}
    [[nodiscard]] constexpr bool empty() const { return !(width > 0.f) || !(height > 0.f); }
};

struct inset {
    int top = 0;
    int right = 0;
    int bottom = 0;
    int left = 0;
};

/// CIE xy chromaticity primaries for a color space.
struct color_primaries {
    float red_x = 0.64f;
    float red_y = 0.33f;
    float green_x = 0.30f;
    float green_y = 0.60f;
    float blue_x = 0.15f;
    float blue_y = 0.06f;
    float white_x = 0.3127f;
    float white_y = 0.3290f;
};

enum class color_space : unsigned char {
    srgb,
    display_p3,
    bt2020,
    scrgb,
};

enum class transfer_function : unsigned char {
    linear,
    srgb,
    gamma22,
    pq,
    hlg,
};

/// 2×3 affine transform (column-major): [m0 m2 tx; m1 m3 ty].
struct transform2d {
    float m0 = 1.f;
    float m1 = 0.f;
    float m2 = 0.f;
    float m3 = 1.f;
    float tx = 0.f;
    float ty = 0.f;

    [[nodiscard]] static constexpr transform2d identity() { return {}; }
    [[nodiscard]] static constexpr transform2d translate(int x, int y) {
        return {1.f, 0.f, 0.f, 1.f, static_cast<float>(x), static_cast<float>(y)};
    }
    [[nodiscard]] static constexpr transform2d scale(float sx, float sy) {
        return {sx, 0.f, 0.f, sy, 0.f, 0.f};
    }
};

/// wl_output.transform values (0–7).
enum class buffer_transform : unsigned char {
    normal = 0,
    rotate_90 = 1,
    rotate_180 = 2,
    rotate_270 = 3,
    flipped = 4,
    flipped_90 = 5,
    flipped_180 = 6,
    flipped_270 = 7,
};

enum class blend_mode : unsigned char {
    opaque,
    premultiplied,
    additive,
};

/// Packed draw sort key: high 8 bits = layer, low 24 = z-order within layer.
struct draw_sort_key {
    unsigned value = 0;

    [[nodiscard]] static constexpr draw_sort_key make(unsigned layer, unsigned z_order) {
        return {(layer << 24u) | (z_order & 0x00FFFFFFu)};
    }
    [[nodiscard]] constexpr unsigned layer() const { return value >> 24u; }
    [[nodiscard]] constexpr unsigned z_order() const { return value & 0x00FFFFFFu; }
};

struct color {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    float a = 1.f;
    color_space space = color_space::srgb;
    transfer_function encoding = transfer_function::srgb;

    static constexpr color rgb(float r_, float g_, float b_, float a_ = 1.f) {
        return {r_, g_, b_, a_, color_space::srgb, transfer_function::srgb};
    }

    [[nodiscard]] static constexpr color linear(float r_, float g_, float b_, float a_ = 1.f,
                                                color_space cs = color_space::srgb) {
        return {r_, g_, b_, a_, cs, transfer_function::linear};
    }

    [[nodiscard]] static constexpr color encoded(float r_, float g_, float b_, float a_ = 1.f,
                                                 color_space cs = color_space::srgb,
                                                 transfer_function tf = transfer_function::srgb) {
        return {r_, g_, b_, a_, cs, tf};
    }
};

[[nodiscard]] constexpr color_primaries primaries_for(color_space cs) {
    switch (cs) {
    case color_space::display_p3:
        return {0.680f, 0.320f, 0.265f, 0.690f, 0.150f, 0.060f, 0.3127f, 0.3290f};
    case color_space::bt2020:
        return {0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, 0.3127f, 0.3290f};
    case color_space::scrgb:
        return {0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, 0.3127f, 0.3290f};
    case color_space::srgb:
    default:
        return {};
    }
}

// ── Transfer functions ──────────────────────────────────────────────────────────────
//
// Compositing is only correct in linear light: alpha blending is a weighted average of
// light, and averaging gamma-encoded values darkens edges (the classic halo around
// antialiased text). Everything below converts between an encoded signal and linear light.
//
// These are the reference definitions. The composite shaders implement the same curves in
// GLSL and the CPU blitter bakes them into lookup tables; all three must agree, so any
// change here belongs in `shaders/composite.frag`, `shaders/encode.frag` and
// `cpu_renderer`'s tables at the same time.

/// sRGB EOTF (IEC 61966-2-1): encoded signal → linear light, both in [0, 1].
[[nodiscard]] inline float srgb_to_linear(float v) {
    if (v <= 0.04045f)
        return v / 12.92f;
    return std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/// sRGB inverse EOTF: linear light → encoded signal.
[[nodiscard]] inline float linear_to_srgb(float v) {
    if (v <= 0.0031308f)
        return v * 12.92f;
    return 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
}

/// SMPTE ST 2084 (PQ) EOTF, normalized so 1.0 is 10000 nits. The HDR path.
[[nodiscard]] inline float pq_to_linear(float v) {
    constexpr float m1 = 2610.f / 16384.f;
    constexpr float m2 = 2523.f / 4096.f * 128.f;
    constexpr float c1 = 3424.f / 4096.f;
    constexpr float c2 = 2413.f / 4096.f * 32.f;
    constexpr float c3 = 2392.f / 4096.f * 32.f;
    const float e = std::pow(v, 1.f / m2);
    const float num = e - c1 > 0.f ? e - c1 : 0.f;
    const float den = c2 - c3 * e;
    return den != 0.f ? std::pow(num / den, 1.f / m1) : 0.f;
}

/// SMPTE ST 2084 (PQ) inverse EOTF.
[[nodiscard]] inline float linear_to_pq(float v) {
    constexpr float m1 = 2610.f / 16384.f;
    constexpr float m2 = 2523.f / 4096.f * 128.f;
    constexpr float c1 = 3424.f / 4096.f;
    constexpr float c2 = 2413.f / 4096.f * 32.f;
    constexpr float c3 = 2392.f / 4096.f * 32.f;
    const float y = std::pow(v < 0.f ? 0.f : v, m1);
    return std::pow((c1 + c2 * y) / (1.f + c3 * y), m2);
}

/// Decode one channel of an encoded signal to linear light.
[[nodiscard]] inline float to_linear(float v, transfer_function tf) {
    switch (tf) {
    case transfer_function::linear: return v;
    case transfer_function::gamma22: return std::pow(v < 0.f ? 0.f : v, 2.2f);
    case transfer_function::pq: return pq_to_linear(v);
    // HLG's full OOTF depends on peak luminance and system gamma; the inverse OETF alone
    // is the scene-referred part and is what a compositor without display metadata can do.
    case transfer_function::hlg:
        return v <= 0.5f ? (v * v) / 3.f
                         : (std::exp((v - 0.55991073f) / 0.17883277f) + 0.28466892f) / 12.f;
    case transfer_function::srgb:
    default: return srgb_to_linear(v);
    }
}

/// Encode linear light back into a transfer function.
[[nodiscard]] inline float from_linear(float v, transfer_function tf) {
    switch (tf) {
    case transfer_function::linear: return v;
    case transfer_function::gamma22: return std::pow(v < 0.f ? 0.f : v, 1.f / 2.2f);
    case transfer_function::pq: return linear_to_pq(v);
    case transfer_function::hlg:
        return v <= 1.f / 12.f ? std::sqrt(3.f * (v < 0.f ? 0.f : v))
                               : 0.17883277f * std::log(12.f * v - 0.28466892f) + 0.55991073f;
    case transfer_function::srgb:
    default: return linear_to_srgb(v);
    }
}

using fourcc = unsigned;

enum class pixel_format : fourcc {
    argb8888 = 0x34325241,
    xrgb8888 = 0x34325258,
    rgba8888 = 0x41424752,
    argb2101010 = 0x30335241,
    xrgb2101010 = 0x30335258,
    abgr16f = 0x48324741,
    /// DRM_FORMAT_NV12: two-plane 4:2:0 YCbCr — what hardware video decoders
    /// export as dma-bufs (VAAPI surfaces). Imported as
    /// VK_FORMAT_G8_B8R8_2PLANE_420_UNORM and sampled dual-plane (see lx.gfx).
    nv12 = 0x3231564E,
};

} // namespace lx


constexpr bool lx::rect2i::contains(lx::point2i p) const {
    return p.x >= x && p.y >= y && p.x < x + width && p.y < y + height;
}
