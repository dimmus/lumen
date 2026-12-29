module;

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#ifdef __linux__
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

// xdg-toplevel-icon-v1's icon store (design-app-compat-capture B.2, I1). Wayland-free: the
// wire (wire_toplevel_icon.cppm) hands it pixels it read from a client's wl_shm buffer at
// set_icon; this keeps them as sealed memfds the shell maps read-only (zlm_policy_bridge_v1
// v6 toplevel_icon_buffer) — the compositor never decodes or draws an icon, and the pixels
// cross the process boundary as an fd, not over the wire.
//
// Why a copy at set_icon: "After making this call, the xdg_toplevel_icon_v1 provided as
// 'icon' can be destroyed by the client without 'toplevel' losing its icon", and nothing
// keeps the client's buffers alive after that. Bounded: at most `k_icon_max_images` images
// per icon, edges up to `k_icon_max_edge`, `k_icon_table_max` icons and
// `k_icon_pixel_budget` bytes of pixels in all; beyond the budget only the image nearest
// the panel's size is kept. Entries are refcounted: a toplevel's applied and staged icons
// hold one reference each. UI affinity. The bodies are at the end of this unit.

export module lx.compositor:toplevel_icon;

import std;

export namespace lx::compositor {

inline constexpr unsigned k_icon_max_images = 4;
inline constexpr int k_icon_max_edge = 256;
inline constexpr unsigned k_icon_table_max = 128;
inline constexpr unsigned long long k_icon_pixel_budget = 16ull << 20;
inline constexpr unsigned k_icon_name_bytes = 256;
/// The edge (buffer pixels) the shell draws most: a 16 px panel icon at scale 2.
inline constexpr int k_icon_preferred_edge = 32;

/// One buffer an icon object offers: its edge in buffer pixels and its scale.
struct icon_candidate {
    int size = 0;
    int scale = 1;
};

/// Which of the candidates `in` an icon keeps (indices into `in`, written to `out`, at most
/// `k_icon_max_images`; the count is returned). Edges outside 1…`k_icon_max_edge` are
/// dropped; the rest are ranked by distance from `k_icon_preferred_edge` (ties: the larger
/// edge, then the earlier candidate). When the ranked set does not fit `budget_bytes`
/// (4 bytes per pixel), only the best-ranked candidate that fits is kept — none when even
/// that one does not.
unsigned select_icon_images(std::span<const icon_candidate> in, unsigned long long budget_bytes,
                            unsigned* out);

struct icon_image {
    int fd = -1; ///< sealed memfd: size × size premultiplied ARGB8888, stride size × 4
    int size = 0;
    int scale = 1;
};

struct icon_entry {
    char name[k_icon_name_bytes]{};
    icon_image images[k_icon_max_images]{};
    unsigned count = 0;
    unsigned refs = 0;
    bool used = false;
};

class toplevel_icon_table {
public:
    toplevel_icon_table() = default;
    ~toplevel_icon_table();
    toplevel_icon_table(const toplevel_icon_table&) = delete;
    toplevel_icon_table& operator=(const toplevel_icon_table&) = delete;

    /// A new entry holding one reference, named `name` (cut to 255 bytes; null or "" for
    /// none). 0 when the table is full.
    [[nodiscard]] unsigned create(const char* name);
    /// Copies a `size`² image (rows `stride` bytes apart, ARGB8888 premultiplied — or
    /// XRGB8888 with `opaque`, whose alpha becomes 0xff) into a sealed memfd of entry `id`.
    /// False when the entry is full, the edge is out of range, the budget is spent or the
    /// memfd could not be made.
    bool add_image(unsigned id, const void* pixels, unsigned stride, int size, int scale,
                   bool opaque);
    void ref(unsigned id);
    /// Drops a reference; the last one closes the entry's memfds.
    void unref(unsigned id);
    [[nodiscard]] const icon_entry* get(unsigned id) const;
    /// Pixel bytes held by every live entry, and what is left of the budget.
    [[nodiscard]] unsigned long long pixel_bytes() const { return bytes_; }
    [[nodiscard]] unsigned long long budget_left() const {
        return bytes_ < k_icon_pixel_budget ? k_icon_pixel_budget - bytes_ : 0;
    }
    [[nodiscard]] unsigned live() const { return live_; }

private:
    icon_entry entries_[k_icon_table_max]{};
    unsigned long long bytes_ = 0;
    unsigned live_ = 0;
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

[[nodiscard]] int edge_distance(int size) {
    const int d = size - k_icon_preferred_edge;
    return d < 0 ? -d : d;
}

/// Ranks `a` before `b`: nearer the preferred edge, then larger, then earlier.
[[nodiscard]] bool ranks_before(std::span<const icon_candidate> in, unsigned a, unsigned b) {
    const int da = edge_distance(in[a].size);
    const int db = edge_distance(in[b].size);
    if (da != db)
        return da < db;
    if (in[a].size != in[b].size)
        return in[a].size > in[b].size;
    return a < b;
}

[[nodiscard]] unsigned long long image_bytes(int size) {
    return static_cast<unsigned long long>(size) * static_cast<unsigned long long>(size) * 4ull;
}

} // namespace

unsigned select_icon_images(std::span<const icon_candidate> in, unsigned long long budget_bytes,
                            unsigned* out) {
    if (!out)
        return 0;
    // Insertion into a ranked list of at most k_icon_max_images: `in` is small (≤ 8 tracked
    // buffers per icon object), and nothing here allocates.
    unsigned ranked[k_icon_max_images]{};
    unsigned count = 0;
    for (unsigned i = 0; i < in.size(); ++i) {
        if (in[i].size <= 0 || in[i].size > k_icon_max_edge)
            continue;
        unsigned at = count;
        while (at > 0 && ranks_before(in, i, ranked[at - 1]))
            --at;
        if (at >= k_icon_max_images)
            continue;
        const unsigned last = count < k_icon_max_images ? count : k_icon_max_images - 1;
        for (unsigned j = last; j > at; --j)
            ranked[j] = ranked[j - 1];
        ranked[at] = i;
        if (count < k_icon_max_images)
            ++count;
    }
    unsigned long long total = 0;
    for (unsigned i = 0; i < count; ++i)
        total += image_bytes(in[ranked[i]].size);
    if (total <= budget_bytes) {
        for (unsigned i = 0; i < count; ++i)
            out[i] = ranked[i];
        return count;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (image_bytes(in[ranked[i]].size) <= budget_bytes) {
            out[0] = ranked[i];
            return 1;
        }
    }
    return 0;
}

toplevel_icon_table::~toplevel_icon_table() {
    for (auto& e : entries_) {
        if (!e.used)
            continue;
        for (unsigned i = 0; i < e.count; ++i)
            if (e.images[i].fd >= 0)
                ::close(e.images[i].fd);
    }
}

unsigned toplevel_icon_table::create(const char* name) {
    for (unsigned i = 0; i < k_icon_table_max; ++i) {
        icon_entry& e = entries_[i];
        if (e.used)
            continue;
        e = {};
        e.used = true;
        e.refs = 1;
        if (name)
            *std::format_to_n(e.name, sizeof(e.name) - 1, "{}", name).out = '\0';
        ++live_;
        return i + 1;
    }
    return 0;
}

bool toplevel_icon_table::add_image(unsigned id, const void* pixels, unsigned stride, int size,
                                    int scale, bool opaque) {
    if (id == 0 || id > k_icon_table_max || !pixels)
        return false;
    icon_entry& e = entries_[id - 1];
    if (!e.used || e.count >= k_icon_max_images || size <= 0 || size > k_icon_max_edge ||
        stride < static_cast<unsigned>(size) * 4u)
        return false;
    const unsigned long long bytes = image_bytes(size);
    if (bytes > budget_left())
        return false;
#ifdef __linux__
    const int fd = ::memfd_create("lumen-toplevel-icon", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0)
        return false;
    if (::ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        ::close(fd);
        return false;
    }
    void* map = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    const auto* src = static_cast<const unsigned char*>(pixels);
    auto* dst = static_cast<unsigned char*>(map);
    const unsigned row = static_cast<unsigned>(size) * 4u;
    for (int y = 0; y < size; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * row,
                    src + static_cast<std::size_t>(y) * stride, row);
        if (opaque) {
            auto* px = reinterpret_cast<std::uint32_t*>(dst + static_cast<std::size_t>(y) * row);
            for (int x = 0; x < size; ++x)
                px[x] |= 0xff000000u;
        }
    }
    ::munmap(map, bytes);
    // Sealed: the shell maps it read-only and nothing (the compositor included) can change or
    // resize it under that mapping.
    (void)::fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    e.images[e.count++] = {fd, size, scale > 0 ? scale : 1};
    bytes_ += bytes;
    return true;
#else
    (void)stride;
    (void)scale;
    (void)opaque;
    return false;
#endif
}

void toplevel_icon_table::ref(unsigned id) {
    if (id == 0 || id > k_icon_table_max)
        return;
    icon_entry& e = entries_[id - 1];
    if (e.used)
        ++e.refs;
}

void toplevel_icon_table::unref(unsigned id) {
    if (id == 0 || id > k_icon_table_max)
        return;
    icon_entry& e = entries_[id - 1];
    if (!e.used || e.refs == 0)
        return;
    if (--e.refs > 0)
        return;
    for (unsigned i = 0; i < e.count; ++i) {
        if (e.images[i].fd >= 0) {
#ifdef __linux__
            ::close(e.images[i].fd);
#endif
            bytes_ -= image_bytes(e.images[i].size);
        }
    }
    e = {};
    --live_;
}

const icon_entry* toplevel_icon_table::get(unsigned id) const {
    if (id == 0 || id > k_icon_table_max)
        return nullptr;
    const icon_entry& e = entries_[id - 1];
    return e.used ? &e : nullptr;
}

} // namespace lx::compositor
