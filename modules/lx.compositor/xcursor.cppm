module;

#include <stdio.h>
#include <unistd.h>

import lx.foundation;

export module lx.compositor:xcursor;

import std;

export namespace lx::compositor {

/// Cursor shapes, numbered exactly as `wp_cursor_shape_device_v1.shape` so a protocol value
/// converts with a cast. `none` (0) is not a shape — it means "no override".
enum class cursor_shape : unsigned {
    none = 0,
    default_ = 1,
    context_menu,
    help,
    pointer,
    progress,
    wait,
    cell,
    crosshair,
    text,
    vertical_text,
    alias,
    copy,
    move,
    no_drop,
    not_allowed,
    grab,
    grabbing,
    e_resize,
    n_resize,
    ne_resize,
    nw_resize,
    s_resize,
    se_resize,
    sw_resize,
    w_resize,
    ew_resize,
    ns_resize,
    nesw_resize,
    nwse_resize,
    col_resize,
    row_resize,
    all_scroll,
    zoom_in,
    zoom_out,
    dnd_ask,
    all_resize,
};

inline constexpr unsigned k_cursor_shape_count = 37;
inline constexpr unsigned k_cursor_max_px = 256;

/// The configured size is logical. A zero size consults XCURSOR_SIZE and the theme default.
[[nodiscard]] unsigned cursor_logical_size(const char* theme, unsigned size);
[[nodiscard]] unsigned cursor_device_size(unsigned logical_size, unsigned scale120);

/// Resize cursor for an edge mask (top=1, bottom=2, left=4, right=8 — the xdg_toplevel
/// resize_edge bits). No edges is a move.
[[nodiscard]] cursor_shape shape_for_edges(unsigned edges);

/// CSS name of a shape (`default`, `nw-resize`, …), for logs and theme lookup.
[[nodiscard]] const char* cursor_shape_name(cursor_shape shape);

/// A premultiplied ARGB8888 image (native-endian words, so DRM_FORMAT_ARGB8888 in memory).
struct cursor_image_view {
    const std::uint32_t* pixels = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned stride_px = 0;
    int hot_x = 0;
    int hot_y = 0;

    [[nodiscard]] bool empty() const { return !pixels || width == 0 || height == 0; }
};

/// Native animation pixels in TOC order; cumulative frame ends in milliseconds.
struct xcursor_action {
    std::vector<std::uint32_t> pixels;
    std::vector<unsigned> ends_ms;
    unsigned width = 0;
    unsigned height = 0;
    int hot_x = 0;
    int hot_y = 0;

    [[nodiscard]] cursor_image_view frame(unsigned index) const;
};

/// Decode the chosen nominal size only; malformed, static or oversized sequences return
/// empty. The caller can still use the ordinary first-image parser for a static fallback.
[[nodiscard]] std::shared_ptr<const xcursor_action>
parse_xcursor_action(const unsigned char* data, std::size_t len, unsigned want_size,
                     std::shared_ptr<const xcursor_action> previous = {});

/// Bilinear resample of premultiplied ARGB; pixel centres map onto each other, with
/// clamped edge taps. The caller owns the tightly packed destination pixels.
void resample_cursor(const cursor_image_view& src, std::uint32_t* out, unsigned width,
                     unsigned height);

/// Cursor images for every shape: the user's Xcursor theme where it has them, and a
/// compiled-in vector set everywhere else, so there is always something to show.
///
/// File I/O happens on load; lookups after that are a table index and allocate nothing.
class xcursor_theme {
public:
    /// `theme` null → $XCURSOR_THEME, else "default". `size` is the requested device
    /// nominal (0 uses the logical default at 1×). Searches $XCURSOR_PATH, or the libXcursor
    /// default path, following `Inherits=`. Other scales may share the same native actions.
    void load(const char* theme, unsigned size, const xcursor_theme* action_source = nullptr);
    /// Overrides the search path (a colon list) for the next `load`; tests use it.
    void set_search_path(const char* colon_list);

    /// Never empty after `load`.
    [[nodiscard]] cursor_image_view image(cursor_shape shape) const;
    [[nodiscard]] const xcursor_action* action(cursor_shape shape) const;
    [[nodiscard]] unsigned from_theme() const { return from_theme_; }
    [[nodiscard]] unsigned builtin() const { return builtin_; }
    [[nodiscard]] unsigned size() const { return size_; }
    [[nodiscard]] const char* name() const { return name_.c_str(); }
    /// Largest width or height among the loaded images — what a cursor plane must hold.
    [[nodiscard]] unsigned max_dimension() const { return max_dimension_; }

private:
    struct entry {
        std::vector<std::uint32_t> pixels{};
        unsigned width = 0;
        unsigned height = 0;
        int hot_x = 0;
        int hot_y = 0;
        std::shared_ptr<const xcursor_action> action{};
    };

    entry entries_[k_cursor_shape_count]{};
    std::string name_{};
    std::string search_path_override_{};
    unsigned size_ = 0;
    unsigned from_theme_ = 0;
    unsigned builtin_ = 0;
    unsigned max_dimension_ = 0;
};

/// Parses an Xcursor file (untrusted input: every offset and size is bounds-checked).
/// Picks the image whose nominal size is closest to `want_size` (ties → the larger), first
/// frame only. Pixels are already premultiplied ARGB.
[[nodiscard]] bool parse_xcursor(const unsigned char* data, std::size_t len, unsigned want_size,
                                 std::vector<std::uint32_t>& out, unsigned& width,
                                 unsigned& height, int& hot_x, int& hot_y);

/// Reads a named asset file from a cursor theme's own directory — the glow the theme
/// package ships beside its cursors — along the same places the themes are found: the
/// build tree's staged icons dir, `<exe>/../<datadir>/icons` (a relocated install), then
/// the Xcursor search path ($XCURSOR_PATH, else the libXcursor default) under `theme`'s
/// name. The first candidate that exists and parses wins. False — never an error — when
/// none does (a host without the asset simply has no glow).
[[nodiscard]] bool load_cursor_asset(const char* theme_name, const char* file_name,
                                     unsigned want_size, std::vector<std::uint32_t>& out,
                                     unsigned& width, unsigned& height, int& hot_x, int& hot_y);

/// Rasterizes the built-in vector cursor for `shape` at `size` px: 4x4 supersampled, black
/// fill with a white outline, premultiplied ARGB. Shapes without their own drawing use the
/// nearest one (resize family → its arrow, the rest → the default arrow).
void rasterize_builtin(cursor_shape shape, unsigned size, std::vector<std::uint32_t>& out,
                       unsigned& width, unsigned& height, int& hot_x, int& hot_y);

} // namespace lx::compositor


namespace {

using lx::compositor::cursor_shape;

using lx::compositor::k_cursor_max_px;
constexpr std::string_view k_enlightenment = "Enlightenment";
constexpr unsigned k_action_nominal = 32;
constexpr unsigned k_max_action_frames = 128;
constexpr unsigned k_max_action_pixels = k_action_nominal * k_action_nominal * k_max_action_frames;
constexpr unsigned k_image_chunk = 0xfffd0002u;

// ── shape names ────────────────────────────────────────────────────────────

/// CSS name first, then the legacy X11 names themes still ship under.
struct shape_names {
    const char* names[5];
};

const shape_names k_names[lx::compositor::k_cursor_shape_count] = {
    {{nullptr}},
    {{"default", "left_ptr", nullptr}},
    {{"context-menu", nullptr}},
    {{"help", "question_arrow", "whats_this", "left_ptr_help", nullptr}},
    {{"pointer", "hand2", "hand1", "pointing_hand", nullptr}},
    {{"progress", "left_ptr_watch", "half-busy", nullptr}},
    {{"wait", "watch", nullptr}},
    {{"cell", "plus", nullptr}},
    {{"crosshair", "cross", "tcross", nullptr}},
    {{"text", "xterm", "ibeam", nullptr}},
    {{"vertical-text", nullptr}},
    {{"alias", "link", "dnd-link", nullptr}},
    {{"copy", "dnd-copy", nullptr}},
    {{"move", "fleur", "size_all", "all-scroll", nullptr}},
    {{"no-drop", "dnd-no-drop", nullptr}},
    {{"not-allowed", "crossed_circle", "forbidden", nullptr}},
    {{"grab", "openhand", "hand1", nullptr}},
    {{"grabbing", "closedhand", "fleur", nullptr}},
    {{"e-resize", "right_side", nullptr}},
    {{"n-resize", "top_side", nullptr}},
    {{"ne-resize", "top_right_corner", nullptr}},
    {{"nw-resize", "top_left_corner", nullptr}},
    {{"s-resize", "bottom_side", nullptr}},
    {{"se-resize", "bottom_right_corner", nullptr}},
    {{"sw-resize", "bottom_left_corner", nullptr}},
    {{"w-resize", "left_side", nullptr}},
    {{"ew-resize", "sb_h_double_arrow", "h_double_arrow", "size_hor", nullptr}},
    {{"ns-resize", "sb_v_double_arrow", "v_double_arrow", "size_ver", nullptr}},
    {{"nesw-resize", "fd_double_arrow", "size_bdiag", nullptr}},
    {{"nwse-resize", "bd_double_arrow", "size_fdiag", nullptr}},
    {{"col-resize", "split_h", "sb_h_double_arrow", nullptr}},
    {{"row-resize", "split_v", "sb_v_double_arrow", nullptr}},
    {{"all-scroll", "fleur", nullptr}},
    {{"zoom-in", nullptr}},
    {{"zoom-out", nullptr}},
    {{"dnd-ask", "copy", nullptr}},
    {{"all-resize", "fleur", nullptr}},
};

// ── Xcursor file format ────────────────────────────────────────────────────

[[nodiscard]] std::uint32_t le32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

[[nodiscard]] bool read_file(const std::string& path, std::vector<unsigned char>& out) {
    constexpr long k_max_file = 16L * 1024 * 1024;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f)
        return false;
    bool ok = false;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        const long len = std::ftell(f);
        if (len > 0 && len <= k_max_file && std::fseek(f, 0, SEEK_SET) == 0) {
            out.resize(static_cast<std::size_t>(len));
            ok = std::fread(out.data(), 1, out.size(), f) == out.size();
        }
    }
    std::fclose(f);
    return ok;
}

// ── theme search ───────────────────────────────────────────────────────────

void split_colon_list(const char* list, std::vector<std::string>& out) {
    if (!list)
        return;
    const char* start = list;
    for (const char* p = list;; ++p) {
        if (*p == ':' || *p == '\0') {
            if (p > start)
                out.emplace_back(start, static_cast<std::size_t>(p - start));
            if (*p == '\0')
                break;
            start = p + 1;
        }
    }
}

/// libXcursor's default search path, XDG-aware.
void default_search_path(std::vector<std::string>& out) {
    const char* home = std::getenv("HOME");
    const char* data_home = std::getenv("XDG_DATA_HOME");
    if (data_home && *data_home)
        out.emplace_back(std::string{data_home} + "/icons");
    else if (home && *home)
        out.emplace_back(std::string{home} + "/.local/share/icons");
    if (home && *home)
        out.emplace_back(std::string{home} + "/.icons");
    const char* data_dirs = std::getenv("XDG_DATA_DIRS");
    std::vector<std::string> dirs;
    split_colon_list(data_dirs && *data_dirs ? data_dirs : "/usr/local/share:/usr/share", dirs);
    for (auto& d : dirs)
        out.emplace_back(d + "/icons");
    out.emplace_back("/usr/share/pixmaps");
}

void bundled_search_path(std::vector<std::string>& dirs) {
#ifdef LUMEN_CURSOR_ICONS_BUILD
    dirs.emplace_back(LUMEN_CURSOR_ICONS_BUILD);
#endif
#ifdef LUMEN_CURSOR_ICONS_INSTALL_RELATIVE
    {
        char exe[512]{};
        const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n > 0) {
            exe[n] = '\0';
            for (int cut = 0; cut < 2; ++cut)
                if (char* slash = std::strrchr(exe, '/'))
                    *slash = '\0';
            char rel[512]{};
            const auto seg = std::format_to_n(rel, sizeof(rel) - 1, "{}/{}", exe,
                                              LUMEN_CURSOR_ICONS_INSTALL_RELATIVE);
            if (seg.size > 0 && static_cast<std::size_t>(seg.size) < sizeof(rel))
                dirs.emplace_back(rel);
        }
    }
#endif
}

[[nodiscard]] bool is_action_role(cursor_shape shape, std::string_view name) {
    switch (shape) {
    case cursor_shape::pointer:
        return name == "pointer" || name == "hand2";
    case cursor_shape::move:
        return name == "move" || name == "fleur";
    case cursor_shape::copy:
        return name == "copy";
    case cursor_shape::e_resize:
    case cursor_shape::n_resize:
    case cursor_shape::ne_resize:
    case cursor_shape::nw_resize:
    case cursor_shape::s_resize:
    case cursor_shape::se_resize:
    case cursor_shape::sw_resize:
    case cursor_shape::w_resize:
        return name == k_names[std::to_underlying(shape)].names[0];
    default:
        return false;
    }
}

/// `Inherits=` of `theme`, from the first index.theme found along the search path.
void theme_inherits(const std::vector<std::string>& dirs, const std::string& theme,
                    std::vector<std::string>& out) {
    std::vector<unsigned char> text;
    for (const auto& dir : dirs) {
        if (!read_file(dir + "/" + theme + "/index.theme", text))
            continue;
        const std::string s(text.begin(), text.end());
        std::size_t pos = 0;
        while (pos < s.size()) {
            std::size_t eol = s.find('\n', pos);
            if (eol == std::string::npos)
                eol = s.size();
            const std::string line = s.substr(pos, eol - pos);
            pos = eol + 1;
            if (line.rfind("Inherits", 0) != 0)
                continue;
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            std::string name;
            for (std::size_t i = eq + 1; i <= line.size(); ++i) {
                const char c = i < line.size() ? line[i] : ',';
                if (c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r') {
                    if (!name.empty())
                        out.push_back(name);
                    name.clear();
                } else {
                    name.push_back(c);
                }
            }
        }
        return; // libXcursor stops at the first index.theme
    }
}

/// Lookup order: the theme, then what it inherits, depth first (as libXcursor does),
/// bounded against cycles and runaway chains.
void build_theme_chain(const std::vector<std::string>& dirs, const std::string& theme,
                       unsigned depth, std::vector<std::string>& chain) {
    constexpr unsigned k_max_depth = 8;
    constexpr std::size_t k_max_themes = 16;
    if (depth > k_max_depth || chain.size() >= k_max_themes)
        return;
    for (const auto& seen : chain)
        if (seen == theme)
            return;
    chain.push_back(theme);
    std::vector<std::string> parents;
    theme_inherits(dirs, theme, parents);
    for (const auto& parent : parents)
        build_theme_chain(dirs, parent, depth + 1, chain);
}

// ── built-in vector shapes ─────────────────────────────────────────────────
//
// Drawn on a 32-unit design grid and rasterized at the requested size, so the fallback is
// as crisp at XCURSOR_SIZE=48 as at 24 — a bitmap fallback would be scaled and blurry.

struct pt {
    float x;
    float y;
};

constexpr unsigned k_max_polys = 6;
constexpr unsigned k_max_points = 8;

struct poly {
    pt p[k_max_points];
    unsigned n;
};

struct vector_shape {
    std::inplace_vector<poly, k_max_polys> polys;
    pt hot{16.f, 16.f};

    void add(std::initializer_list<pt> points) {
        if (polys.size() >= k_max_polys)
            return;
        poly& q = polys.emplace_back(); // value-initialized: n == 0
        for (const pt& v : points)
            if (q.n < k_max_points)
                q.p[q.n++] = v;
    }
    void add_rect(float x0, float y0, float x1, float y1) {
        add({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
    }
    /// Clockwise on screen (y grows downward), about the grid centre.
    void rotate(float degrees) {
        const float r = degrees * 3.14159265358979f / 180.f;
        const float c = std::cos(r);
        const float s = std::sin(r);
        for (poly& q : polys) {
            for (unsigned k = 0; k < q.n; ++k) {
                const float dx = q.p[k].x - 16.f;
                const float dy = q.p[k].y - 16.f;
                q.p[k] = {16.f + dx * c - dy * s, 16.f + dx * s + dy * c};
            }
        }
    }
};

enum class builtin_kind { arrow, four_way, edge_arrow, double_arrow, ibeam };

struct builtin_choice {
    builtin_kind kind;
    float degrees;
};

[[nodiscard]] builtin_choice builtin_for(cursor_shape shape) {
    switch (shape) {
    case cursor_shape::move:
    case cursor_shape::grab:
    case cursor_shape::grabbing:
    case cursor_shape::all_scroll:
    case cursor_shape::all_resize: return {builtin_kind::four_way, 0.f};
    case cursor_shape::n_resize: return {builtin_kind::edge_arrow, 0.f};
    case cursor_shape::ne_resize: return {builtin_kind::edge_arrow, 45.f};
    case cursor_shape::e_resize: return {builtin_kind::edge_arrow, 90.f};
    case cursor_shape::se_resize: return {builtin_kind::edge_arrow, 135.f};
    case cursor_shape::s_resize: return {builtin_kind::edge_arrow, 180.f};
    case cursor_shape::sw_resize: return {builtin_kind::edge_arrow, 225.f};
    case cursor_shape::w_resize: return {builtin_kind::edge_arrow, 270.f};
    case cursor_shape::nw_resize: return {builtin_kind::edge_arrow, 315.f};
    case cursor_shape::ns_resize:
    case cursor_shape::row_resize: return {builtin_kind::double_arrow, 0.f};
    case cursor_shape::nesw_resize: return {builtin_kind::double_arrow, 45.f};
    case cursor_shape::ew_resize:
    case cursor_shape::col_resize: return {builtin_kind::double_arrow, 90.f};
    case cursor_shape::nwse_resize: return {builtin_kind::double_arrow, 135.f};
    case cursor_shape::text: return {builtin_kind::ibeam, 0.f};
    case cursor_shape::vertical_text: return {builtin_kind::ibeam, 90.f};
    default: return {builtin_kind::arrow, 0.f};
    }
}

[[nodiscard]] vector_shape make_shape(builtin_choice choice) {
    vector_shape s{};
    switch (choice.kind) {
    case builtin_kind::arrow:
        // The classic left_ptr; the hotspot is the tip.
        s.add({{2.f, 2.f},
               {2.f, 24.f},
               {7.2f, 19.2f},
               {10.6f, 27.f},
               {14.f, 25.6f},
               {10.7f, 17.9f},
               {17.8f, 17.9f}});
        s.hot = {2.f, 2.f};
        break;
    case builtin_kind::edge_arrow:
        // Arrowhead pointing at a bar: "this edge moves". Drawn for north, then rotated.
        s.add_rect(8.f, 4.f, 24.f, 6.5f);
        s.add({{16.f, 8.5f}, {22.5f, 15.f}, {9.5f, 15.f}});
        s.add_rect(14.6f, 14.5f, 17.4f, 27.f);
        break;
    case builtin_kind::double_arrow:
        s.add({{16.f, 3.f}, {22.5f, 10.f}, {9.5f, 10.f}});
        s.add({{16.f, 29.f}, {9.5f, 22.f}, {22.5f, 22.f}});
        s.add_rect(14.6f, 9.5f, 17.4f, 22.5f);
        break;
    case builtin_kind::four_way:
        s.add({{16.f, 2.f}, {21.f, 8.f}, {11.f, 8.f}});
        s.add({{16.f, 30.f}, {11.f, 24.f}, {21.f, 24.f}});
        s.add({{2.f, 16.f}, {8.f, 11.f}, {8.f, 21.f}});
        s.add({{30.f, 16.f}, {24.f, 21.f}, {24.f, 11.f}});
        s.add_rect(14.75f, 7.5f, 17.25f, 24.5f);
        s.add_rect(7.5f, 14.75f, 24.5f, 17.25f);
        break;
    case builtin_kind::ibeam:
        s.add_rect(11.f, 4.f, 21.f, 6.4f);
        s.add_rect(14.8f, 6.f, 17.2f, 26.f);
        s.add_rect(11.f, 25.6f, 21.f, 28.f);
        break;
    }
    if (choice.degrees != 0.f)
        s.rotate(choice.degrees);
    return s;
}

[[nodiscard]] bool inside_poly(const poly& q, float x, float y) {
    bool in = false;
    for (unsigned i = 0, j = q.n - 1; i < q.n; j = i++) {
        const pt a = q.p[i];
        const pt b = q.p[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}

[[nodiscard]] float dist2_to_segment(pt a, pt b, float x, float y) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len2 = dx * dx + dy * dy;
    float t = len2 > 0.f ? ((x - a.x) * dx + (y - a.y) * dy) / len2 : 0.f;
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    const float px = a.x + t * dx - x;
    const float py = a.y + t * dy - y;
    return px * px + py * py;
}

void rasterize(const vector_shape& s, unsigned size, std::vector<std::uint32_t>& out) {
    const float scale = static_cast<float>(size) / 32.f;
    // A 1.5 px outline at the common sizes (one design unit once that is larger): thinner
    // and the antialiased band never reaches full white, so the pointer vanishes on dark
    // content.
    const float r = 1.5f / scale > 1.f ? 1.5f / scale : 1.f;
    const float r2 = r * r;
    out.assign(static_cast<std::size_t>(size) * size, 0u);
    constexpr unsigned k_ss = 4;
    for (unsigned py = 0; py < size; ++py) {
        for (unsigned px = 0; px < size; ++px) {
            unsigned fill = 0;
            unsigned outline = 0;
            for (unsigned sy = 0; sy < k_ss; ++sy) {
                for (unsigned sx = 0; sx < k_ss; ++sx) {
                    const float ux = (static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) / k_ss) / scale;
                    const float uy = (static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) / k_ss) / scale;
                    const bool in = std::ranges::any_of(
                        s.polys, [&](const poly& q) { return inside_poly(q, ux, uy); });
                    if (in) {
                        ++fill;
                        continue;
                    }
                    bool near = false;
                    for (const poly& q : s.polys) {
                        for (unsigned a = 0, b = q.n - 1; a < q.n && !near; b = a++)
                            near = dist2_to_segment(q.p[a], q.p[b], ux, uy) <= r2;
                        if (near)
                            break;
                    }
                    if (near)
                        ++outline;
                }
            }
            constexpr unsigned k_samples = k_ss * k_ss;
            const unsigned alpha = ((fill + outline) * 255u + k_samples / 2) / k_samples;
            const unsigned white = (outline * 255u + k_samples / 2) / k_samples; // premultiplied
            out[static_cast<std::size_t>(py) * size + px] =
                (alpha << 24) | (white << 16) | (white << 8) | white;
        }
    }
}

} // namespace

// ── public helpers ─────────────────────────────────────────────────────────

lx::compositor::cursor_shape lx::compositor::shape_for_edges(unsigned edges) {
    constexpr unsigned top = 1, bottom = 2, left = 4, right = 8;
    switch (edges) {
    case top: return cursor_shape::n_resize;
    case bottom: return cursor_shape::s_resize;
    case left: return cursor_shape::w_resize;
    case right: return cursor_shape::e_resize;
    case top | left: return cursor_shape::nw_resize;
    case top | right: return cursor_shape::ne_resize;
    case bottom | left: return cursor_shape::sw_resize;
    case bottom | right: return cursor_shape::se_resize;
    default: return cursor_shape::move;
    }
}

const char* lx::compositor::cursor_shape_name(cursor_shape shape) {
    const auto i = static_cast<unsigned>(shape);
    if (i == 0 || i >= k_cursor_shape_count)
        return "none";
    return k_names[i].names[0];
}

namespace {

constexpr std::size_t k_file_header = 16;
constexpr std::size_t k_toc_entry = 12;
constexpr std::size_t k_chunk_header = 36;

struct xcursor_file {
    const unsigned char* data;
    std::size_t len;
    unsigned header = 0;
    unsigned ntoc = 0;
    unsigned nominal = 0;

    [[nodiscard]] const unsigned char* toc(unsigned i) const {
        return data + header + static_cast<std::size_t>(i) * k_toc_entry;
    }

    [[nodiscard]] bool select(unsigned want_size) {
        constexpr unsigned k_max_toc = 1024;
        if (!data || len < k_file_header || std::memcmp(data, "Xcur", 4) != 0)
            return false;
        header = le32(data + 4);
        ntoc = le32(data + 12);
        if (header < k_file_header || ntoc == 0 || ntoc > k_max_toc ||
            header + static_cast<std::size_t>(ntoc) * k_toc_entry > len)
            return false;
        unsigned best_dist = ~0u;
        bool any = false;
        for (unsigned i = 0; i < ntoc; ++i) {
            const unsigned char* e = toc(i);
            if (le32(e) != k_image_chunk)
                continue;
            const unsigned n = le32(e + 4);
            const unsigned dist = n > want_size ? n - want_size : want_size - n;
            if (!any || dist < best_dist || (dist == best_dist && n > nominal)) {
                nominal = n;
                best_dist = dist;
                any = true;
            }
        }
        return any;
    }

    [[nodiscard]] bool matches(const unsigned char* e) const {
        return le32(e) == k_image_chunk && le32(e + 4) == nominal;
    }
};

struct xcursor_chunk {
    const unsigned char* pixels = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned hot_x = 0;
    unsigned hot_y = 0;
    unsigned delay_ms = 0;
};

[[nodiscard]] xcursor_chunk read_chunk(const xcursor_file& file, const unsigned char* toc,
                                       bool sequence = false) {
    const std::size_t pos = le32(toc + 8);
    if (pos > file.len || file.len - pos < k_chunk_header)
        return {};
    const unsigned char* c = file.data + pos;
    const unsigned header = le32(c);
    if (le32(c + 4) != k_image_chunk || header < k_chunk_header)
        return {};
    const unsigned w = le32(c + 16);
    const unsigned h = le32(c + 20);
    const unsigned xhot = le32(c + 24);
    const unsigned yhot = le32(c + 28);
    const unsigned delay = le32(c + 32);
    if (w == 0 || h == 0 || w > k_cursor_max_px || h > k_cursor_max_px || xhot > w || yhot > h)
        return {};
    const std::size_t bytes = static_cast<std::size_t>(w) * h * 4u;
    if (file.len - pos < header || file.len - pos - header < bytes)
        return {};
    if (sequence && (le32(c + 8) != file.nominal || le32(c + 12) != 1 || xhot == w || yhot == h ||
                     delay == 0 || delay > 1000 || pos < file.header + file.ntoc * k_toc_entry))
        return {};
    return {c + header, w, h, std::min(xhot, w - 1), std::min(yhot, h - 1), delay};
}

void decode_pixels(const unsigned char* src, std::span<std::uint32_t> out) {
    for (std::uint32_t& px : out) {
        px = le32(src);
        src += 4;
    }
}

[[nodiscard]] bool read_first(const xcursor_file& file, std::vector<std::uint32_t>& out,
                              unsigned& width, unsigned& height, int& hot_x, int& hot_y) {
    for (unsigned i = 0; i < file.ntoc; ++i) {
        const unsigned char* e = file.toc(i);
        if (!file.matches(e))
            continue;
        const xcursor_chunk c = read_chunk(file, e);
        if (!c.pixels)
            return false;
        out.resize(static_cast<std::size_t>(c.width) * c.height);
        decode_pixels(c.pixels, out);
        width = c.width;
        height = c.height;
        hot_x = static_cast<int>(c.hot_x);
        hot_y = static_cast<int>(c.hot_y);
        return true;
    }
    return false;
}

[[nodiscard]] std::shared_ptr<const lx::compositor::xcursor_action>
read_action(const xcursor_file& file,
            std::shared_ptr<const lx::compositor::xcursor_action> previous) {
    std::inplace_vector<xcursor_chunk, k_max_action_frames> frames;
    unsigned duration = 0;
    for (unsigned i = 0; i < file.ntoc; ++i) {
        const unsigned char* e = file.toc(i);
        if (!file.matches(e))
            continue;
        const xcursor_chunk c = read_chunk(file, e, true);
        if (!c.pixels || frames.size() == frames.capacity())
            return {};
        if (!frames.empty()) {
            const auto& first = frames.front();
            if (c.width != first.width || c.height != first.height || c.hot_x != first.hot_x ||
                c.hot_y != first.hot_y)
                return {};
        }
        duration += c.delay_ms;
        if (duration > 10'000)
            return {};
        frames.push_back(c);
    }
    if (frames.size() < 2)
        return {};
    const auto& first = frames.front();
    const auto count = static_cast<std::size_t>(first.width) * first.height;
    if (frames.size() * count > k_max_action_pixels)
        return {};
    // A variant may be loaded after a package replacement. Share only if the freshly
    // read sequence has identical delays, geometry and pixel bytes for every frame.
    // This compares just the consumed sequence; unrelated TOCs/padding are immaterial.
    if (previous && previous->width == first.width && previous->height == first.height &&
        previous->hot_x == static_cast<int>(first.hot_x) &&
        previous->hot_y == static_cast<int>(first.hot_y) &&
        previous->ends_ms.size() == frames.size() &&
        previous->pixels.size() == frames.size() * count) {
        unsigned end = 0;
        bool identical = true;
        for (std::size_t i = 0; i < frames.size() && identical; ++i) {
            end += frames[i].delay_ms;
            identical = end == previous->ends_ms[i];
            const auto* words = previous->pixels.data() + i * count;
            if constexpr (std::endian::native == std::endian::little) {
                identical = identical && std::memcmp(frames[i].pixels, words, count * 4) == 0;
            } else {
                for (std::size_t j = 0; j < count && identical; ++j)
                    identical = le32(frames[i].pixels + j * 4) == words[j];
            }
        }
        if (identical)
            return previous;
    }
    auto out = std::make_shared<lx::compositor::xcursor_action>();
    out->width = first.width;
    out->height = first.height;
    out->hot_x = static_cast<int>(first.hot_x);
    out->hot_y = static_cast<int>(first.hot_y);
    out->pixels.resize(frames.size() * count);
    out->ends_ms.reserve(frames.size());
    unsigned end = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        end += frames[i].delay_ms;
        out->ends_ms.push_back(end);
        decode_pixels(frames[i].pixels, std::span{out->pixels}.subspan(i * count, count));
    }
    return out;
}

[[nodiscard]] const char* cursor_theme_name(const char* theme) {
    if (theme && *theme)
        return theme;
    const char* env = std::getenv("XCURSOR_THEME");
    return env && *env ? env : "default";
}

} // namespace

unsigned lx::compositor::cursor_logical_size(const char* theme, unsigned size) {
    if (size != 0)
        return std::min(size, k_cursor_max_px);
    if (const char* env = std::getenv("XCURSOR_SIZE")) {
        char* end = nullptr;
        const long parsed = std::strtol(env, &end, 10);
        if (end != env && *end == '\0' && parsed > 0 && parsed <= k_cursor_max_px)
            return static_cast<unsigned>(parsed);
    }
    return cursor_theme_name(theme) == k_enlightenment ? k_action_nominal : 24u;
}

unsigned lx::compositor::cursor_device_size(unsigned logical_size, unsigned scale120) {
    const auto px = (static_cast<std::uint64_t>(logical_size) * scale120 + 60) / 120;
    return static_cast<unsigned>(std::clamp<std::uint64_t>(px, 1, k_cursor_max_px));
}

bool lx::compositor::parse_xcursor(const unsigned char* data, std::size_t len, unsigned want_size,
                                   std::vector<std::uint32_t>& out, unsigned& width,
                                   unsigned& height, int& hot_x, int& hot_y) {
    xcursor_file file{data, len};
    return file.select(want_size) && read_first(file, out, width, height, hot_x, hot_y);
}

std::shared_ptr<const lx::compositor::xcursor_action>
lx::compositor::parse_xcursor_action(const unsigned char* data, std::size_t len, unsigned want_size,
                                     std::shared_ptr<const xcursor_action> previous) {
    xcursor_file file{data, len};
    return file.select(want_size) ? read_action(file, std::move(previous)) : nullptr;
}

lx::compositor::cursor_image_view lx::compositor::xcursor_action::frame(unsigned index) const {
    if (index >= ends_ms.size())
        return {};
    return {pixels.data() + static_cast<std::size_t>(index) * width * height,
            width,
            height,
            width,
            hot_x,
            hot_y};
}

void lx::compositor::resample_cursor(const cursor_image_view& view, std::uint32_t* out, unsigned dw,
                                     unsigned dh) {
    const auto* src = view.pixels;
    const unsigned sw = view.width;
    const unsigned sh = view.height;
    const unsigned stride = view.stride_px;
    const double kx = static_cast<double>(sw) / dw;
    const double ky = static_cast<double>(sh) / dh;
    for (unsigned y = 0; y < dh; ++y) {
        double fy = (y + 0.5) * ky - 0.5;
        if (fy < 0.0)
            fy = 0.0;
        const unsigned y0 = static_cast<unsigned>(fy);
        const unsigned y1 = y0 + 1 < sh ? y0 + 1 : y0;
        const unsigned wy = static_cast<unsigned>((fy - y0) * 256.0);
        for (unsigned x = 0; x < dw; ++x) {
            double fx = (x + 0.5) * kx - 0.5;
            if (fx < 0.0)
                fx = 0.0;
            const unsigned x0 = static_cast<unsigned>(fx);
            const unsigned x1 = x0 + 1 < sw ? x0 + 1 : x0;
            const unsigned wx = static_cast<unsigned>((fx - x0) * 256.0);
            const std::uint32_t p00 = src[static_cast<std::size_t>(y0) * stride + x0];
            const std::uint32_t p10 = src[static_cast<std::size_t>(y0) * stride + x1];
            const std::uint32_t p01 = src[static_cast<std::size_t>(y1) * stride + x0];
            const std::uint32_t p11 = src[static_cast<std::size_t>(y1) * stride + x1];
            std::uint32_t pixel = 0;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                const unsigned c = (((p00 >> shift) & 0xFFu) * (256u - wx) * (256u - wy) +
                                    ((p10 >> shift) & 0xFFu) * wx * (256u - wy) +
                                    ((p01 >> shift) & 0xFFu) * (256u - wx) * wy +
                                    ((p11 >> shift) & 0xFFu) * wx * wy + 32768u) >>
                                   16;
                pixel |= (c > 255u ? 255u : c) << shift;
            }
            out[static_cast<std::size_t>(y) * dw + x] = pixel;
        }
    }
}

void lx::compositor::rasterize_builtin(cursor_shape shape, unsigned size,
                                       std::vector<std::uint32_t>& out, unsigned& width,
                                       unsigned& height, int& hot_x, int& hot_y) {
    if (size < 8)
        size = 8;
    if (size > k_cursor_max_px)
        size = k_cursor_max_px;
    const vector_shape s = make_shape(builtin_for(shape));
    rasterize(s, size, out);
    width = size;
    height = size;
    const float scale = static_cast<float>(size) / 32.f;
    hot_x = static_cast<int>(s.hot.x * scale);
    hot_y = static_cast<int>(s.hot.y * scale);
    if (hot_x >= static_cast<int>(size))
        hot_x = static_cast<int>(size) - 1;
    if (hot_y >= static_cast<int>(size))
        hot_y = static_cast<int>(size) - 1;
}

bool lx::compositor::load_cursor_asset(const char* theme_name, const char* file_name,
                                       unsigned want_size, std::vector<std::uint32_t>& out,
                                       unsigned& width, unsigned& height, int& hot_x, int& hot_y) {
    std::vector<std::string> dirs;
    bundled_search_path(dirs);
    if (const char* env = std::getenv("XCURSOR_PATH"); env && *env)
        split_colon_list(env, dirs);
    else
        default_search_path(dirs);

    std::vector<unsigned char> file;
    for (const auto& dir : dirs) {
        if (!read_file(dir + "/" + theme_name + "/" + file_name, file))
            continue;
        if (parse_xcursor(file.data(), file.size(), want_size, out, width, height, hot_x, hot_y))
            return true;
    }
    return false;
}

// ── xcursor_theme ──────────────────────────────────────────────────────────

void lx::compositor::xcursor_theme::set_search_path(const char* colon_list) {
    search_path_override_ = colon_list ? colon_list : "";
}

void lx::compositor::xcursor_theme::load(const char* theme, unsigned size,
                                         const xcursor_theme* action_source) {
    name_ = cursor_theme_name(theme);
    size_ = cursor_logical_size(name_.c_str(), size);
    from_theme_ = 0;
    builtin_ = 0;
    max_dimension_ = 0;

    std::vector<std::string> bundled_dirs;
    bundled_search_path(bundled_dirs);
    std::vector<std::string> dirs;
    if (!search_path_override_.empty()) {
        split_colon_list(search_path_override_.c_str(), dirs);
    } else if (const char* env = std::getenv("XCURSOR_PATH"); env && *env) {
        split_colon_list(env, dirs);
    } else {
        dirs = bundled_dirs;
        default_search_path(dirs);
    }
    std::vector<std::string> chain;
    build_theme_chain(dirs, name_, 0, chain);

    std::vector<unsigned char> file;
    std::vector<std::uint32_t> native;
    for (unsigned i = 1; i < k_cursor_shape_count; ++i) {
        entry& e = entries_[i];
        e.action.reset();
        const auto shape = static_cast<cursor_shape>(i);
        bool found = false;
        for (unsigned n = 0; !found && n < 5 && k_names[i].names[n]; ++n) {
            const char* role = k_names[i].names[n];
            for (const auto& t : chain) {
                for (const auto& dir : dirs) {
                    const std::string path = dir + "/" + t + "/cursors/" + role;
                    if (!read_file(path, file))
                        continue;
                    xcursor_file xc{file.data(), file.size()};
                    if (!xc.select(size_) ||
                        !read_first(xc, e.pixels, e.width, e.height, e.hot_x, e.hot_y))
                        continue;
                    found = true;
                    // Only the named package and its intended files opt into playback.
                    // Inherited files, personal themes, and unrelated aliases stay static.
                    if (name_ == k_enlightenment && t == name_ && xc.nominal == k_action_nominal &&
                        is_action_role(shape, role) && std::ranges::contains(bundled_dirs, dir)) {
                        e.action = read_action(xc, action_source && action_source != this
                                                       ? action_source->entries_[i].action
                                                       : nullptr);
                    }
                    // Xcursor nominal size is a design scale, not necessarily the image
                    // dimensions. Keep every exact hit bit-exact; don't fit to a plane.
                    if (xc.nominal != 0 && xc.nominal != size_) {
                        unsigned numerator = size_;
                        unsigned denominator = xc.nominal;
                        const unsigned largest = std::max(e.width, e.height);
                        // Cap the ratio, not each dimension: even a non-square asset
                        // and its hotspot stay in proportion when the pixel limit binds.
                        if (largest * numerator >
                            static_cast<std::uint64_t>(k_cursor_max_px) * denominator) {
                            numerator = k_cursor_max_px;
                            denominator = largest;
                        }
                        const auto project = [&](unsigned v) {
                            const auto product = static_cast<std::uint64_t>(v) * numerator;
                            return static_cast<unsigned>((product + denominator / 2) / denominator);
                        };
                        const unsigned w = std::max(1u, project(e.width));
                        const unsigned h = std::max(1u, project(e.height));
                        e.hot_x = static_cast<int>(
                            std::min(project(static_cast<unsigned>(e.hot_x)), w - 1));
                        e.hot_y = static_cast<int>(
                            std::min(project(static_cast<unsigned>(e.hot_y)), h - 1));
                        if (w != e.width || h != e.height) {
                            e.pixels.swap(native);
                            e.pixels.resize(static_cast<std::size_t>(w) * h);
                            resample_cursor({native.data(), e.width, e.height, e.width},
                                            e.pixels.data(), w, h);
                            e.width = w;
                            e.height = h;
                        }
                    }
                    break;
                }
                if (found)
                    break;
            }
        }
        if (found) {
            ++from_theme_;
        } else {
            rasterize_builtin(shape, size_, e.pixels, e.width, e.height, e.hot_x, e.hot_y);
            ++builtin_;
        }
        max_dimension_ = std::max({max_dimension_, e.width, e.height});
    }
}

const lx::compositor::xcursor_action*
lx::compositor::xcursor_theme::action(cursor_shape shape) const {
    const unsigned i = std::to_underlying(shape);
    return i < k_cursor_shape_count ? entries_[i].action.get() : nullptr;
}

lx::compositor::cursor_image_view lx::compositor::xcursor_theme::image(cursor_shape shape) const {
    unsigned i = static_cast<unsigned>(shape);
    if (i == 0 || i >= k_cursor_shape_count)
        i = std::to_underlying(cursor_shape::default_);
    const entry& e = entries_[i];
    cursor_image_view v{};
    v.pixels = e.pixels.empty() ? nullptr : e.pixels.data();
    v.width = e.width;
    v.height = e.height;
    v.stride_px = e.width;
    v.hot_x = e.hot_x;
    v.hot_y = e.hot_y;
    return v;
}
