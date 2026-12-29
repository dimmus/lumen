#include "lumen_test.hpp"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

import std;
import lx.foundation;
import lx.runtime;
import lx.scene;
import lx.compositor;

using lx::compositor::cursor_shape;

namespace {
std::atomic<unsigned> cursor_allocations{0};
}

void* operator new(std::size_t n) {
    cursor_allocations.fetch_add(1, std::memory_order_relaxed);
    if (auto* p = std::malloc(n ? n : 1))
        return p;
    std::abort();
}

void* operator new[](std::size_t n) {
    return ::operator new(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

void put32(std::vector<unsigned char>& v, std::uint32_t x) {
    v.push_back(static_cast<unsigned char>(x));
    v.push_back(static_cast<unsigned char>(x >> 8));
    v.push_back(static_cast<unsigned char>(x >> 16));
    v.push_back(static_cast<unsigned char>(x >> 24));
}

struct image_spec {
    std::uint32_t nominal;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t xhot;
    std::uint32_t yhot;
    std::uint32_t fill;
    std::uint32_t delay_ms = 50;
};

/// A well-formed Xcursor file with one image chunk per spec.
std::vector<unsigned char> make_xcursor(const std::vector<image_spec>& images) {
    std::vector<unsigned char> f;
    f.insert(f.end(), {'X', 'c', 'u', 'r'});
    put32(f, 16);
    put32(f, 0x10000);
    put32(f, static_cast<std::uint32_t>(images.size()));
    std::uint32_t pos = 16 + 12 * static_cast<std::uint32_t>(images.size());
    for (const auto& im : images) {
        put32(f, 0xfffd0002u);
        put32(f, im.nominal);
        put32(f, pos);
        pos += 36 + im.width * im.height * 4;
    }
    for (const auto& im : images) {
        put32(f, 36);
        put32(f, 0xfffd0002u);
        put32(f, im.nominal);
        put32(f, 1);
        put32(f, im.width);
        put32(f, im.height);
        put32(f, im.xhot);
        put32(f, im.yhot);
        put32(f, im.delay_ms);
        for (std::uint32_t i = 0; i < im.width * im.height; ++i)
            put32(f, im.fill);
    }
    return f;
}

bool write_file(const std::string& path, const std::vector<unsigned char>& data) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f)
        return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    return ok;
}

bool write_text(const std::string& path, const char* text) {
    const std::string s{text};
    return write_file(path, std::vector<unsigned char>(s.begin(), s.end()));
}

} // namespace

LUMEN_TEST(xcursor_picks_the_nearest_size_and_the_larger_on_a_tie) {
    const auto file = make_xcursor({{24, 24, 24, 3, 4, 0xFF112233u}, {48, 48, 48, 6, 8, 0xFF445566u}});
    std::vector<std::uint32_t> px;
    unsigned w = 0, h = 0;
    int hx = 0, hy = 0;
    LUMEN_CHECK(lx::compositor::parse_xcursor(file.data(), file.size(), 30, px, w, h, hx, hy));
    LUMEN_CHECK(w == 24 && h == 24 && hx == 3 && hy == 4);
    LUMEN_CHECK(px.size() == 24u * 24u && px[0] == 0xFF112233u && px.back() == 0xFF112233u);

    // 36 is 12 away from both: the larger wins.
    LUMEN_CHECK(lx::compositor::parse_xcursor(file.data(), file.size(), 36, px, w, h, hx, hy));
    LUMEN_CHECK(w == 48 && hx == 6 && hy == 8 && px[100] == 0xFF445566u);
}

LUMEN_TEST(xcursor_rejects_truncated_and_hostile_files) {
    const auto good = make_xcursor({{24, 24, 24, 0, 0, 0xFFFFFFFFu}});
    std::vector<std::uint32_t> px;
    unsigned w = 0, h = 0;
    int hx = 0, hy = 0;
    // Every truncation fails cleanly — including inside the pixel data.
    for (std::size_t len = 0; len < good.size(); len += 7)
        LUMEN_CHECK(!lx::compositor::parse_xcursor(good.data(), len, 24, px, w, h, hx, hy));

    auto bad_magic = good;
    bad_magic[0] = 'Y';
    LUMEN_CHECK(!lx::compositor::parse_xcursor(bad_magic.data(), bad_magic.size(), 24, px, w, h, hx, hy));

    // Oversized image (the 256 px cap) and a hotspot outside the image.
    const auto huge = make_xcursor({{24, 300, 2, 0, 0, 0}});
    LUMEN_CHECK(!lx::compositor::parse_xcursor(huge.data(), huge.size(), 24, px, w, h, hx, hy));
    const auto bad_hot = make_xcursor({{24, 8, 8, 9, 0, 0}});
    LUMEN_CHECK(!lx::compositor::parse_xcursor(bad_hot.data(), bad_hot.size(), 24, px, w, h, hx, hy));

    // A table of contents claiming more entries than the file holds.
    auto lying_toc = good;
    lying_toc[12] = 0xFF;
    lying_toc[13] = 0xFF;
    LUMEN_CHECK(!lx::compositor::parse_xcursor(lying_toc.data(), lying_toc.size(), 24, px, w, h, hx, hy));

    // A chunk offset pointing past the end.
    auto far_chunk = good;
    far_chunk[16 + 8] = 0xFF;
    far_chunk[16 + 9] = 0xFF;
    LUMEN_CHECK(!lx::compositor::parse_xcursor(far_chunk.data(), far_chunk.size(), 24, px, w, h, hx, hy));
}

LUMEN_TEST(xcursor_timed_sequences_use_same_nominal_toc_order_and_reject_unstable_frames) {
    using lx::compositor::parse_xcursor_action;
    const auto file = make_xcursor({{32, 3, 2, 1, 1, 0x80200000, 33},
                                    {64, 4, 4, 0, 0, 0xFF000000, 0},
                                    {32, 3, 2, 1, 1, 0x80400000, 34},
                                    {32, 3, 2, 1, 1, 0x80600000, 33}});
    const auto cue = parse_xcursor_action(file.data(), file.size(), 31);
    LUMEN_CHECK(cue && cue->ends_ms.size() == 3);
    LUMEN_CHECK(cue->ends_ms[0] == 33 && cue->ends_ms[1] == 67 && cue->ends_ms[2] == 100);
    LUMEN_CHECK(cue->frame(0).pixels[5] == 0x80200000 && cue->frame(1).pixels[0] == 0x80400000 &&
                cue->frame(2).pixels[0] == 0x80600000);
    LUMEN_CHECK(cue->frame(2).hot_x == 1 && cue->frame(2).hot_y == 1);
    LUMEN_CHECK(cue->frame(3).empty());
    LUMEN_CHECK(parse_xcursor_action(file.data(), file.size(), 32, cue) == cue);
    auto replacement = file;
    replacement.back() = 0x70; // last frame's pixels change; same size, offsets and delays
    const auto fresh = parse_xcursor_action(replacement.data(), replacement.size(), 32, cue);
    LUMEN_CHECK(fresh && fresh != cue && fresh->frame(2).pixels[5] == 0x70600000);
    LUMEN_CHECK(!parse_xcursor_action(file.data(), file.size(), 64));
    LUMEN_CHECK(!parse_xcursor_action(file.data(), file.size() - 1, 32));
    for (const image_spec last :
         {image_spec{32, 3, 2, 1, 1, 0, 0}, image_spec{32, 3, 2, 1, 1, 0, 1001},
          image_spec{32, 3, 2, 2, 1, 0}, image_spec{32, 4, 2, 1, 1, 0}}) {
        const auto invalid = make_xcursor({{32, 3, 2, 1, 1, 0x80200000}, last});
        LUMEN_CHECK(!parse_xcursor_action(invalid.data(), invalid.size(), 32));
        std::vector<std::uint32_t> px;
        unsigned w = 0, h = 0;
        int hx = 0, hy = 0;
        LUMEN_CHECK(
            lx::compositor::parse_xcursor(invalid.data(), invalid.size(), 32, px, w, h, hx, hy));
        LUMEN_CHECK(px[0] == 0x80200000 && w == 3 && h == 2 && hx == 1 && hy == 1);
    }
    const auto too_many = make_xcursor(std::vector<image_spec>(129, {32, 1, 1, 0, 0, 0}));
    LUMEN_CHECK(!parse_xcursor_action(too_many.data(), too_many.size(), 32));
    const auto too_large = make_xcursor(std::vector<image_spec>(3, {32, 256, 256, 0, 0, 0}));
    LUMEN_CHECK(!parse_xcursor_action(too_large.data(), too_large.size(), 32));
}

LUMEN_TEST(xcursor_size_precedence_and_device_rounding) {
    using lx::compositor::cursor_device_size;
    using lx::compositor::cursor_logical_size;
    const char* old = std::getenv("XCURSOR_SIZE");
    const std::string previous = old ? old : "";
    const bool had_size = old != nullptr;
    ::unsetenv("XCURSOR_SIZE");
    LUMEN_CHECK(cursor_logical_size("Enlightenment", 0) == 32);
    LUMEN_CHECK(cursor_logical_size("other", 0) == 24);
    ::setenv("XCURSOR_SIZE", "48", 1);
    LUMEN_CHECK(cursor_logical_size("Enlightenment", 0) == 48);
    LUMEN_CHECK(cursor_logical_size("Enlightenment", 24) == 24);
    ::setenv("XCURSOR_SIZE", "24px", 1);
    LUMEN_CHECK(cursor_logical_size("Enlightenment", 0) == 32);
    if (had_size)
        ::setenv("XCURSOR_SIZE", previous.c_str(), 1);
    else
        ::unsetenv("XCURSOR_SIZE");
    LUMEN_CHECK(cursor_device_size(24, 150) == 30);
    LUMEN_CHECK(cursor_device_size(32, 150) == 40);
    LUMEN_CHECK(cursor_device_size(48, 240) == 96);
    LUMEN_CHECK(cursor_device_size(256, 240) == 256);
}

LUMEN_TEST(xcursor_themed_projection_uses_premultiplied_pixels_and_the_nominal_ratio) {
    char path[] = "/tmp/lumen-xcursor-size-XXXXXX";
    LUMEN_CHECK(mkdtemp(path) != nullptr);
    const std::filesystem::path root = path;
    const auto dir = root / "Personal" / "cursors";
    std::filesystem::create_directories(dir);
    const auto file = dir / "pointer";
    // A bitmap whose width is not the nominal size. Only pixel zero
    // has color; at 64 px nominal the interior taps use exact quarter-pixel weights.
    auto pixels = make_xcursor({{32, 2, 2, 1, 1, 0}, {32, 2, 2, 1, 1, 0}});
    constexpr unsigned first = 16 + 12 * 2 + 36;
    pixels[first + 2] = 0x40;
    pixels[first + 3] = 0x80;
    LUMEN_CHECK(write_file(file.string(), pixels));
    lx::compositor::xcursor_theme theme;
    theme.set_search_path(path);
    theme.load("Personal", 32);
    auto img = theme.image(cursor_shape::pointer);
    LUMEN_CHECK(img.width == 2 && img.height == 2 && img.hot_x == 1 && img.hot_y == 1);
    LUMEN_CHECK(img.pixels[0] == 0x80400000 && img.pixels[1] == 0);
    LUMEN_CHECK(theme.action(cursor_shape::pointer) == nullptr);
    theme.load("Personal", 64);
    img = theme.image(cursor_shape::pointer);
    LUMEN_CHECK(img.width == 4 && img.height == 4 && img.hot_x == 2 && img.hot_y == 2);
    LUMEN_CHECK(img.pixels[0] == 0x80400000 && img.pixels[1] == 0x60300000);
    LUMEN_CHECK(img.pixels[5] == 0x48240000 && img.pixels[15] == 0);
    LUMEN_CHECK(write_file(file.string(), make_xcursor({{32, 251, 15, 249, 4, 0x80400000}})));
    theme.load("Personal", 48);
    img = theme.image(cursor_shape::pointer);
    LUMEN_CHECK(img.width == 256 && img.height == 15 && img.hot_x == 254 && img.hot_y == 4);
    std::filesystem::remove_all(root);
}

LUMEN_TEST(xcursor_theme_follows_inherits_and_falls_back_to_builtins) {
    char tmpl[] = "/tmp/lumen-xcursor-XXXXXX";
    const char* root = mkdtemp(tmpl);
    LUMEN_CHECK(root != nullptr);
    const std::string dir{root};
    LUMEN_CHECK(mkdir((dir + "/child").c_str(), 0700) == 0);
    LUMEN_CHECK(mkdir((dir + "/parent").c_str(), 0700) == 0);
    LUMEN_CHECK(mkdir((dir + "/parent/cursors").c_str(), 0700) == 0);
    // A cycle back to the child must not loop.
    LUMEN_CHECK(write_text(dir + "/child/index.theme", "[Icon Theme]\nInherits=parent\n"));
    LUMEN_CHECK(write_text(dir + "/parent/index.theme", "[Icon Theme]\nInherits=child,missing\n"));
    // Found by its legacy X name.
    LUMEN_CHECK(write_file(dir + "/parent/cursors/left_ptr",
                           make_xcursor({{24, 20, 22, 1, 2, 0xFF00FF00u}})));

    lx::compositor::xcursor_theme theme;
    theme.set_search_path(dir.c_str());
    theme.load("child", 24);
    LUMEN_CHECK(theme.from_theme() == 1);
    LUMEN_CHECK(theme.builtin() == lx::compositor::k_cursor_shape_count - 2);

    const auto def = theme.image(cursor_shape::default_);
    LUMEN_CHECK(def.width == 20 && def.height == 22 && def.hot_x == 1 && def.hot_y == 2);
    LUMEN_CHECK(def.pixels[0] == 0xFF00FF00u);
    // Everything else is the built-in set, never empty.
    for (unsigned s = 1; s < lx::compositor::k_cursor_shape_count; ++s)
        LUMEN_CHECK(!theme.image(static_cast<cursor_shape>(s)).empty());
    LUMEN_CHECK(theme.max_dimension() >= 24);

    std::remove((dir + "/parent/cursors/left_ptr").c_str());
    std::remove((dir + "/parent/index.theme").c_str());
    std::remove((dir + "/child/index.theme").c_str());
    rmdir((dir + "/parent/cursors").c_str());
    rmdir((dir + "/parent").c_str());
    rmdir((dir + "/child").c_str());
    rmdir(dir.c_str());
}

// The packaged Enlightenment theme (assets/cursors/enlightenment, staged to
// <build>/icons by the build): E's 32x32 arrow is the default with the theme's
// swallow hotspot at (5, 5), the resize family and the other packaged shapes
// resolve, and a shape the package does not carry (wait) comes through
// Inherits=default — red if the package loses the arrow or the inheritance.
LUMEN_TEST(xcursor_enlightenment_package_pins_the_arrow_and_the_inheritance) {
#ifdef LUMEN_CURSOR_THEME_STAGE
    // A synthetic theme named "default" — what the package inherits and what
    // hosts carry — provides `wait`; its 24 px magenta mark cannot be confused
    // with the built-in vector (32 px) the loader would draw without the chain.
    char tmpl[] = "/tmp/lumen-xcursor-enlightenment-XXXXXX";
    const char* root = mkdtemp(tmpl);
    LUMEN_CHECK(root != nullptr);
    const std::string dir{root};
    LUMEN_CHECK(mkdir((dir + "/default").c_str(), 0700) == 0);
    LUMEN_CHECK(mkdir((dir + "/default/cursors").c_str(), 0700) == 0);
    LUMEN_CHECK(write_text(dir + "/default/index.theme", "[Icon Theme]\nName=default\n"));
    LUMEN_CHECK(
        write_file(dir + "/default/cursors/wait", make_xcursor({{24, 24, 24, 1, 2, 0xFF00FF00u}})));

    lx::compositor::xcursor_theme theme;
    const std::string path = std::string{dir} + ":" + LUMEN_CURSOR_THEME_STAGE;
    theme.set_search_path(path.c_str());
    theme.load("Enlightenment", 32);

    // The arrow: 32x32, the swallow's (5/32, 5/32) of the base.
    const auto def = theme.image(cursor_shape::default_);
    LUMEN_CHECK(def.width == 32 && def.height == 32);
    LUMEN_CHECK(def.hot_x == 5 && def.hot_y == 5);
    LUMEN_CHECK(!def.empty());
    // The inherited shapes the package does not carry resolve through the chain
    // (the synthetic 24 px nominal projected to 32 — not the built-in vector).
    const auto wait = theme.image(cursor_shape::wait);
    LUMEN_CHECK(wait.width == 32 && wait.height == 32);
    LUMEN_CHECK(wait.hot_x == 1 && wait.hot_y == 3);
    LUMEN_CHECK(wait.pixels[0] == 0xFF00FF00u);
    // The packaged resize family keeps the same swallow hotspot, and the entry
    // shape's is the bar's centre.
    const auto se = theme.image(cursor_shape::se_resize);
    LUMEN_CHECK(se.width == 32 && se.hot_x == 5 && se.hot_y == 5);
    const auto text = theme.image(cursor_shape::text);
    LUMEN_CHECK(text.width == 32 && text.hot_x == 16 && text.hot_y == 16);
    // default, pointer, move, copy, text + the eight resizes come from the
    // package (the alias files serve the legacy names); wait from the parent.
    LUMEN_CHECK(theme.from_theme() >= 14);
    LUMEN_CHECK(theme.max_dimension() >= 32);

    std::remove((dir + "/default/cursors/wait").c_str());
    std::remove((dir + "/default/index.theme").c_str());
    rmdir((dir + "/default/cursors").c_str());
    rmdir((dir + "/default").c_str());
    rmdir(dir.c_str());
#else
    LUMEN_CHECK(false); // the build did not stage the theme
#endif
}

// The glow asset the package ships beside its cursors: found through the build tree's
// staged icons dir (lx.compositor's LUMEN_CURSOR_ICONS_BUILD — the same lookup the
// compositor's idle glow uses), parsed, premultiplied; a theme without the asset is
// no glow and no error.
LUMEN_TEST(xcursor_load_cursor_asset_finds_the_packaged_glow_and_misses_cleanly) {
#ifdef LUMEN_CURSOR_THEME_STAGE
    std::vector<std::uint32_t> px;
    unsigned w = 0, h = 0;
    int hx = 0, hy = 0;
    LUMEN_CHECK(lx::compositor::load_cursor_asset("Enlightenment", "pointer_glow.xcur", 32, px, w,
                                                  h, hx, hy));
    LUMEN_CHECK(w == 32 && h == 32 && hx == 5 && hy == 5);
    LUMEN_CHECK(px.size() == 32u * 32u);
    for (const auto p : px) { // premultiplied, ready for the compose
        const unsigned a = p >> 24;
        LUMEN_CHECK(((p >> 16) & 0xFF) <= a && ((p >> 8) & 0xFF) <= a && (p & 0xFF) <= a);
    }
    LUMEN_CHECK(!lx::compositor::load_cursor_asset("no-such-theme", "pointer_glow.xcur", 32, px, w,
                                                   h, hx, hy));
#else
    LUMEN_CHECK(false); // the build did not stage the theme
#endif
}

// The default search path serves the packaged theme on a non-installed build: with no
// set_search_path and no XCURSOR_PATH, load() consults the compiled-in build dir
// (lx.compositor's LUMEN_CURSOR_ICONS_BUILD — the staged tree the glow lookup above
// uses) ahead of the system dirs. The theme default is "Enlightenment" (task 2), so a
// loader that only knew the override/env/system paths warned "cursor theme ... was not
// found" on every config reload of a dev build.
LUMEN_TEST(xcursor_default_search_path_finds_the_staged_theme) {
#ifdef LUMEN_CURSOR_THEME_STAGE
    ::unsetenv("XCURSOR_PATH"); // the default path is the leg under test

    lx::compositor::xcursor_theme theme;
    theme.load("Enlightenment", 32);

    // The staged package, not the built-in vector: the swallow arrow and the packaged
    // text bar resolve, and the theme (not builtins) fills the entry count — the
    // inherited `wait` stays builtin here, the synthetic parent of the override-path pin
    // above is not on the default path.
    const auto def = theme.image(cursor_shape::default_);
    LUMEN_CHECK(def.width == 32 && def.height == 32);
    LUMEN_CHECK(def.hot_x == 5 && def.hot_y == 5);
    const auto text = theme.image(cursor_shape::text);
    LUMEN_CHECK(text.width == 32 && text.hot_x == 16 && text.hot_y == 16);
    LUMEN_CHECK(theme.from_theme() >= 14);
#else
    LUMEN_CHECK(false); // the build did not stage the theme
#endif
}

LUMEN_TEST(xcursor_builtins_are_crisp_at_every_size) {
    for (unsigned s = 1; s < lx::compositor::k_cursor_shape_count; ++s) {
        std::vector<std::uint32_t> small, large;
        unsigned w = 0, h = 0, W = 0, H = 0;
        int hx = 0, hy = 0, HX = 0, HY = 0;
        lx::compositor::rasterize_builtin(static_cast<cursor_shape>(s), 24, small, w, h, hx, hy);
        lx::compositor::rasterize_builtin(static_cast<cursor_shape>(s), 48, large, W, H, HX, HY);
        LUMEN_CHECK(w == 24 && h == 24 && W == 48 && H == 48);
        LUMEN_CHECK(hx >= 0 && hy >= 0 && hx < 24 && hy < 24);
        LUMEN_CHECK(HX >= 0 && HY >= 0 && HX < 48 && HY < 48);
        // Rasterized, not scaled: the 48 px hotspot is twice the 24 px one (±1 rounding).
        LUMEN_CHECK(HX - 2 * hx <= 1 && 2 * hx - HX <= 1);
        unsigned opaque_black = 0, opaque_white = 0;
        for (const auto p : small) {
            // Premultiplied: no channel exceeds alpha.
            const unsigned a = p >> 24;
            LUMEN_CHECK(((p >> 16) & 0xFF) <= a && ((p >> 8) & 0xFF) <= a && (p & 0xFF) <= a);
            if (p == 0xFF000000u)
                ++opaque_black;
            if (p == 0xFFFFFFFFu)
                ++opaque_white;
        }
        LUMEN_CHECK(opaque_black > 0); // a solid interior
        LUMEN_CHECK(opaque_white > 0); // and an outline that shows on dark content
    }
}

LUMEN_TEST(xcursor_resize_edges_map_to_their_shapes) {
    using lx::compositor::shape_for_edges;
    LUMEN_CHECK(shape_for_edges(0) == cursor_shape::move);
    LUMEN_CHECK(shape_for_edges(1) == cursor_shape::n_resize);
    LUMEN_CHECK(shape_for_edges(2) == cursor_shape::s_resize);
    LUMEN_CHECK(shape_for_edges(4) == cursor_shape::w_resize);
    LUMEN_CHECK(shape_for_edges(8) == cursor_shape::e_resize);
    LUMEN_CHECK(shape_for_edges(5) == cursor_shape::nw_resize);
    LUMEN_CHECK(shape_for_edges(9) == cursor_shape::ne_resize);
    LUMEN_CHECK(shape_for_edges(6) == cursor_shape::sw_resize);
    LUMEN_CHECK(shape_for_edges(10) == cursor_shape::se_resize);
}

LUMEN_TEST(cursor_repaint_does_not_consume_or_rephase_a_future_client_target) {
    using lx::compositor::cursor_frame_clocks;
    using lx::compositor::cursor_repaint;
    constexpr lx::runtime::clock_time ms = 1'000'000;
    cursor_frame_clocks clocks;
    clocks.set_live(0, true, 16 * ms);
    clocks.set_live(1, true, 16 * ms);
    clocks.set_dark(1, true);
    clocks.on_present(0, 16 * ms, 16 * ms);
    LUMEN_CHECK(clocks.request_at(0, 2'000 * ms, 0, 100 * ms));
    const auto start = clocks.start_of(0);
    const cursor_repaint cue{133 * ms, clocks.live_mask() & ~clocks.dark_mask()};
    LUMEN_CHECK(cue.wake_at(clocks.next_wakeup()) == cue.deadline && cue.deadline < start);
    LUMEN_CHECK(cue.due(cue.deadline - 1) == 0 && cue.due(cue.deadline) == 1);
    LUMEN_CHECK(clocks.take_due(cue.deadline) == 0); // repaint only the cursor's lit output
    clocks.on_present(0, 144 * ms, 145 * ms);        // opportunistic cursor repaint landed
    LUMEN_CHECK(clocks.clock(0).has_presented() && clocks.next_wakeup() == start);
    const auto reservation = clocks.reservation(0);
    const auto previous = reservation.target - reservation.period;
    LUMEN_CHECK(previous < start && start < reservation.target);
    for (auto at :
         {previous - 1, previous, start - 1, start, reservation.target - 1, reservation.target}) {
        const bool same = at >= previous && at < reservation.target;
        LUMEN_CHECK(reservation.blocks(at) == same);
        LUMEN_CHECK(reservation.sample_for(at) == (same ? reservation.target - 1 : 0));
        cursor_repaint plan{};
        plan.offer(0, at, at, reservation);
        LUMEN_CHECK(plan.due(at) == (same ? 0u : 1u));
        LUMEN_CHECK(plan.wake_at(start) == std::min(start, same ? reservation.target : at));
    }
    cursor_repaint late{};
    late.offer(0, previous - 1, previous, reservation);
    LUMEN_CHECK(late.due(previous) == 0);     // an early cue waking late must not steal the flip
    LUMEN_CHECK(clocks.take_due(start) == 1); // the reserved repaint remains independently due
    LUMEN_CHECK(clocks.reservation(0).blocks(start)); // guards render during the UI tick
    clocks.on_present(0, 2'000 * ms, 2'001 * ms);
    LUMEN_CHECK(clocks.next_wakeup() > start);
}

LUMEN_TEST(cursor_reservation_rephases_to_the_first_vblank_at_or_after_the_client_bound) {
    using lx::compositor::cursor_frame_clocks;
    using lx::compositor::cursor_repaint;
    constexpr lx::runtime::clock_time ms = 1'000'000;
    for (const auto target : {99 * ms + ms / 2, 100 * ms}) {
        cursor_frame_clocks clocks;
        clocks.set_live(0, true, 16 * ms);
        clocks.on_present(0, 4 * ms, 4 * ms);
        LUMEN_CHECK(clocks.request_at(0, target, ms / 2, 70 * ms));
        const auto original = clocks.reservation(0);
        LUMEN_CHECK(original.target == 100 * ms && !original.blocks(83 * ms + ms / 2));

        // A cue's earlier flip lands one millisecond ahead of the old phase.
        clocks.on_present(0, 83 * ms, 83 * ms);
        const auto shifted = clocks.reservation(0);
        const auto expected = target == 100 * ms ? 115 * ms : 99 * ms;
        LUMEN_CHECK(shifted.target == expected);
        LUMEN_CHECK(clocks.clock(0).next_deadline(clocks.start_of(0)) == expected);
        LUMEN_CHECK(!shifted.blocks(expected - 16 * ms - 1));
        LUMEN_CHECK(shifted.blocks(expected - 16 * ms));
        LUMEN_CHECK(shifted.blocks(83 * ms + ms / 2) == (expected == 99 * ms));
        cursor_repaint cue{};
        cue.offer(0, 83 * ms + ms / 2, 83 * ms, shifted);
        LUMEN_CHECK(cue.deadline == (expected == 99 * ms ? expected : 83 * ms + ms / 2));
    }
}

LUMEN_TEST(cursor_dropped_publish_restarts_a_stopped_output_without_replacing_a_timed_start) {
    using lx::compositor::cursor_frame_clocks;
    using lx::compositor::cursor_repaint;
    constexpr lx::runtime::clock_time ms = 1'000'000;
    cursor_frame_clocks clocks;
    for (unsigned slot : {0u, 1u, 2u})
        clocks.set_live(slot, true, 16 * ms);
    clocks.set_dark(2, true);
    LUMEN_CHECK(clocks.request_at(1, 2'000 * ms, 0, 100 * ms));
    const auto timed_start = clocks.start_of(1);
    const auto lit = clocks.live_mask() & ~clocks.dark_mask();
    // The independent cue tick served the stopped output, but its scene publish dropped.
    LUMEN_CHECK(cursor_repaint::pending_after_tick(0b111, 0b111, 0, lit, false) == 0);
    LUMEN_CHECK(cursor_repaint::pending_after_tick(0b111, 0b111, 0b111, lit, true) == 0);
    const auto retry = cursor_repaint::pending_after_tick(0b111, 0b111, 0b111, lit, false);
    LUMEN_CHECK(retry == 0b011);
    LUMEN_CHECK(clocks.request(retry, 133 * ms) == 0b001);
    LUMEN_CHECK(clocks.next_wakeup() < timed_start && clocks.start_of(1) == timed_start);
}

LUMEN_TEST(cursor_reservation_tracks_a_refresh_only_mode_change) {
    using lx::compositor::cursor_frame_clocks;
    constexpr lx::runtime::clock_time ms = 1'000'000;
    cursor_frame_clocks clocks;
    clocks.set_live(0, true, 16 * ms);
    LUMEN_CHECK(clocks.request_at(0, 2'000 * ms, 0, 100 * ms));
    const auto original = clocks.reservation(0);
    const auto start = clocks.start_of(0);
    LUMEN_CHECK(original.blocks(original.target - 10 * ms));

    clocks.set_refresh_period(0, 8 * ms);
    const auto updated = clocks.reservation(0);
    LUMEN_CHECK(updated.target == original.target && clocks.start_of(0) == start);
    LUMEN_CHECK(updated.period == 8 * ms && clocks.clock(0).refresh_period() == updated.period);
    LUMEN_CHECK(!updated.blocks(updated.target - 10 * ms));
    LUMEN_CHECK(updated.blocks(updated.target - 8 * ms));
    LUMEN_CHECK(!updated.blocks(updated.target));
}

LUMEN_TEST(cursor_primary_submission_retains_ordinary_damage_across_dropped_and_skipped_publishes) {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::scene::scene_graph scene;
    scene.set_output_view(0, {{0, 0, 300, 200}, {{0, 0}, 1.0, {300, 200}}});
    scene.set_snapshot_config(
        {.backpressure = lx::scene::backpressure_policy::drop_latest, .max_in_flight = 1});
    const auto read = [&](unsigned frame) {
        lx::runtime::set_current_affinity(lx::runtime::affinity::render);
        const auto& snap = scene.acquire_render_snapshot();
        const auto generation = snap.content_generation();
        const auto index = snap.frame_index();
        scene.release_render_frame(snap);
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        LUMEN_CHECK(index == frame);
        return generation;
    };
    LUMEN_CHECK(scene.commit_frame(1));
    const auto submitted = read(1); // initial modeset
    const lx::rect2i cue_rect{80, 80, 32, 32};
    const lx::compositor::cursor_vblank_reservation reserved{100, 16};
    scene.note_cursor_cue_damage(cue_rect);
    LUMEN_CHECK(scene.commit_frame(2));
    // A genuine change *inside* the cue rect must retain its provenance even if the
    // rectangles merge and backpressure refuses this publication.
    scene.note_damage({84, 84, 4, 4});
    LUMEN_CHECK(!scene.commit_frame(3));
    LUMEN_CHECK(read(2) == submitted);
    scene.note_cursor_cue_damage(cue_rect);
    LUMEN_CHECK(scene.commit_frame(4));
    scene.set_snapshot_config(
        {.backpressure = lx::scene::backpressure_policy::triple_buffer, .max_in_flight = 1});
    scene.note_cursor_cue_damage(cue_rect);
    LUMEN_CHECK(scene.commit_frame(5)); // render skips frame 4 (it included ordinary damage)
    const auto genuine = read(5);
    LUMEN_CHECK(genuine == submitted + 1);
    LUMEN_CHECK(reserved.retry_at(99, genuine == submitted) == 0); // submit genuine content
    scene.note_cursor_cue_damage(cue_rect);
    LUMEN_CHECK(scene.commit_frame(6));
    const auto cursor = read(6);
    LUMEN_CHECK(cursor == genuine);
    LUMEN_CHECK(reserved.retry_at(99, cursor == genuine) == reserved.target);
    LUMEN_CHECK(reserved.retry_at(reserved.target, cursor == genuine) == 0); // retry the same cue
}

LUMEN_TEST(cursor_mailbox_hands_over_only_the_newest_value) {
    lx::compositor::cursor_frame_mailbox box;
    LUMEN_CHECK(!box.take());
    for (int i = 1; i <= 3; ++i) {
        box.back().x = i;
        box.publish();
    }
    LUMEN_CHECK(box.take());
    LUMEN_CHECK(box.front().x == 3);
    LUMEN_CHECK(!box.take()); // nothing newer
    LUMEN_CHECK(box.front().x == 3);
    box.back().x = 4;
    box.publish();
    LUMEN_CHECK(box.take() && box.front().x == 4);
}

#ifdef LUMEN_CURSOR_THEME_STAGE
namespace {

using clock_ns = lx::runtime::clock_time;
constexpr clock_ns ns_per_ms = 1'000'000;

struct action_rig {
    lx::compositor::xcursor_theme theme[3];
    static constexpr unsigned scales[] = {120, 150, 240};
    lx::compositor::cursor_frame_mailbox frames;
    lx::compositor::cursor_image_mailbox images;
    lx::scene::scene_graph scene;
    lx::compositor::cursor_manager manager;
    unsigned stages = 0;
    unsigned stage_width = 0;
    std::uint64_t content_at_reset = 0;
    std::array<std::uint32_t, 96 * 96> staged{};

    explicit action_rig(bool hardware, unsigned logical = 32) {
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        lx::compositor::cursor_manager::setup setup{};
        for (unsigned i = 0; i < 3; ++i) {
            theme[i].set_search_path(LUMEN_CURSOR_THEME_STAGE);
            theme[i].load("Enlightenment", lx::compositor::cursor_device_size(logical, scales[i]),
                          i == 0 ? nullptr : &theme[0]);
            setup.themes[i] = &theme[i];
            setup.theme_scale120[i] = scales[i];
        }
        setup.theme_count = 3;
        setup.frames = &frames;
        setup.images = &images;
        setup.scene = &scene;
        setup.overlay = &scene.root();
        setup.hardware = hardware;
        setup.plane_size = {64, 64};
        scene.remove_output_view(0); // scene_graph otherwise starts with an unbounded view
        scene.set_output_view(1, {{0, 0, 250, 200}, {{0, 0}, 1.25, {313, 250}}});
        manager.init(setup);
        manager.set_texture_ops({&stage, nullptr, this});
        manager.on_motion(80, 80, 0, false);
    }

    static bool stage(void* data, unsigned, const std::uint32_t* pixels, unsigned w, unsigned h,
                      unsigned stride, unsigned, unsigned) {
        auto& self = *static_cast<action_rig*>(data);
        self.stages++;
        self.stage_width = w;
        if (w <= 96 && h <= 96)
            for (unsigned y = 0; y < h; ++y)
                std::ranges::copy(std::span{pixels + y * stride, w}, self.staged.begin() + y * w);
        return true;
    }

    void reset_damage() {
        LUMEN_CHECK(scene.commit_frame(1, 1));
        lx::runtime::set_current_affinity(lx::runtime::affinity::render);
        const auto& snap = scene.acquire_render_snapshot(1);
        content_at_reset = snap.content_generation();
        scene.release_render_frame(1, snap);
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        LUMEN_CHECK(scene.pending_damage_mask() == 0);
    }
};

} // namespace

LUMEN_TEST(xcursor_packaged_sizes_and_only_intended_roles_have_actions) {
    using lx::compositor::cursor_device_size;
    action_rig r(true, 24);
    for (unsigned i = 0; i < 3; ++i) {
        const auto check = [&](unsigned logical) {
            const unsigned size = cursor_device_size(logical, r.scales[i]);
            const auto img = r.theme[i].image(cursor_shape::default_);
            LUMEN_CHECK(img.width == size && img.height == size);
            LUMEN_CHECK(img.hot_x == static_cast<int>((5 * size + 16) / 32) &&
                        img.hot_y == img.hot_x);
            LUMEN_CHECK(std::ranges::any_of(std::span{img.pixels, size * size},
                                            [](auto p) { return p != 0; }));
        };
        check(24);
        for (unsigned logical : {32u, 48u}) {
            r.theme[i].load("Enlightenment", cursor_device_size(logical, r.scales[i]));
            check(logical);
        }
        for (const auto role :
             {cursor_shape::pointer, cursor_shape::move, cursor_shape::copy, cursor_shape::e_resize,
              cursor_shape::n_resize, cursor_shape::ne_resize, cursor_shape::nw_resize,
              cursor_shape::s_resize, cursor_shape::se_resize, cursor_shape::sw_resize,
              cursor_shape::w_resize}) {
            const auto* action = r.theme[i].action(role);
            LUMEN_CHECK(action && action->ends_ms.size() > 1 && action->ends_ms.size() <= 128);
            LUMEN_CHECK(action->width == 32 && action->height == 32);
        }
        for (const auto role :
             {cursor_shape::default_, cursor_shape::text, cursor_shape::all_scroll,
              cursor_shape::grabbing, cursor_shape::dnd_ask, cursor_shape::wait})
            LUMEN_CHECK(r.theme[i].action(role) == nullptr);
    }
}

LUMEN_TEST(cursor_action_stationary_deadline_motion_wrap_and_sources) {
    using lx::compositor::shape_for_edges;
    action_rig r(true);
    auto& m = r.manager;
    const auto role = shape_for_edges(0); // MOVE takes this override in the window manager
    const auto* cue = r.theme[0].action(role);
    LUMEN_CHECK(cue && r.theme[1].action(role) == cue && r.theme[2].action(role) == cue);
    const clock_ns start = 1000 * ns_per_ms;
    m.on_tick(start - 1);
    LUMEN_CHECK(m.action_deadline() == 0);
    m.set_override(role);
    const auto before_switch = cursor_allocations.load(std::memory_order_relaxed);
    m.on_tick(start);
    LUMEN_CHECK(cursor_allocations.load(std::memory_order_relaxed) == before_switch);
    LUMEN_CHECK(r.frames.take() && r.frames.front().hardware && m.shape() == cursor_shape::move);
    LUMEN_CHECK(r.images.take());
    const auto deadline = m.action_deadline();
    LUMEN_CHECK(deadline == start + cue->ends_ms[0] * ns_per_ms);
    LUMEN_CHECK(m.action_intersects({0, 0, 80, 200}, 1.0));
    LUMEN_CHECK(m.action_intersects({80, 0, 80, 200}, 1.25));
    LUMEN_CHECK(!m.action_intersects({160, 0, 80, 200}, 2.0));
    const auto generation = r.frames.front().image_generation;
    m.on_motion(81, 80, 1, true);
    m.set_override(role); // repeated requests do not change the effective source
    m.on_tick(deadline - 1);
    LUMEN_CHECK(m.action_deadline() == deadline && !r.images.fresh());
    const auto before = cursor_allocations.load(std::memory_order_relaxed);
    m.on_tick(deadline); // no input or intermediate output tick is needed
    const auto after = cursor_allocations.load(std::memory_order_relaxed);
    LUMEN_CHECK(before == after);
    LUMEN_CHECK(r.frames.take() && r.frames.front().image_generation > generation);
    LUMEN_CHECK(r.frames.front().input_time_us == 0 && r.images.take());
    for (unsigned i = 0; i < 3; ++i) {
        lx::compositor::cursor_image_view shown{};
        unsigned captured_generation = 0;
        LUMEN_CHECK(m.image_for_scale(r.scales[i], shown, captured_generation));
        LUMEN_CHECK(captured_generation == r.frames.front().image_generation);
        const auto* plane = r.images.front().for_scale(r.scales[i]);
        const auto still = r.theme[i].image(role);
        LUMEN_CHECK(shown.width == still.width && shown.height == still.height &&
                    shown.hot_x == still.hot_x && shown.hot_y == still.hot_y);
        LUMEN_CHECK(
            std::ranges::equal(std::span{shown.pixels, shown.width * shown.height},
                               std::span{plane->pixels.data(), plane->width * plane->height}));
        if (i == 0)
            LUMEN_CHECK(shown.pixels == cue->frame(1).pixels);
    }

    // Wake several cycles late, at the exact boundary of frame 1 again. No intermediate
    // images are staged, but the next deadline remains on the original absolute phase.
    const auto period = cue->ends_ms.back() * ns_per_ms;
    m.on_tick(deadline + 3 * period);
    LUMEN_CHECK(!r.frames.fresh() && !r.images.fresh());
    LUMEN_CHECK(m.action_deadline() == start + 3 * period + cue->ends_ms[1] * ns_per_ms);
    m.on_tick(start + 4 * period);
    LUMEN_CHECK(r.images.take());
    LUMEN_CHECK(r.images.front().for_scale(120)->pixels[0] == cue->frame(0).pixels[0]);

    // The same shape changes phase when its effective source changes (override to client).
    const auto t = start + 5 * period + 10;
    m.set_client_shape(role);
    m.clear_override();
    m.on_tick(t);
    LUMEN_CHECK(m.action_deadline() == t + cue->ends_ms[0] * ns_per_ms);
    const std::uint32_t pixel = 0x80402010;
    const lx::surface_id surface{1};
    m.set_client_surface(surface, 0, 0);
    m.on_client_surface_commit(surface, &pixel, 1, 1, 1, false, 0, 0);
    m.on_tick(t + 1);
    LUMEN_CHECK(m.action_deadline() == 0 && r.frames.take() && r.frames.front().visible);
    LUMEN_CHECK(r.images.take() && r.images.front().for_scale(120)->pixels[0] == pixel);
    m.set_client_surface({}, 0, 0);
    m.on_tick(t + 2);
    LUMEN_CHECK(m.action_deadline() == 0 && r.frames.take() && !r.frames.front().visible);
    m.set_client_shape(role);
    m.on_tick(t + 3);
    LUMEN_CHECK(m.action_deadline() == t + 3 + cue->ends_ms[0] * ns_per_ms);
    LUMEN_CHECK(r.images.take());
    lx::compositor::cursor_image_view shown{};
    unsigned g = 0;
    LUMEN_CHECK(m.image_for_scale(120, shown, g) && shown.pixels == cue->frame(0).pixels);
}

LUMEN_TEST(cursor_action_same_rect_software_damage_and_plane_fit_on_reload) {
    action_rig r(true, 24);
    auto& m = r.manager;
    const auto role = lx::compositor::shape_for_edges(0); // MOVE
    m.set_override(role);
    m.on_tick(1);
    LUMEN_CHECK(r.frames.take() && r.frames.front().hardware && r.images.take());
    LUMEN_CHECK(r.images.front().for_scale(240)->width == 48);
    // Reload up to 32 logical pixels still fits the already allocated 64 px plane;
    // 48 logical pixels at 2× needs 96, so it is shown unshrunk in software.
    const lx::compositor::xcursor_theme* themes[]{&r.theme[0], &r.theme[1], &r.theme[2]};
    for (unsigned logical : {32u, 48u}) {
        for (unsigned i = 0; i < 3; ++i)
            r.theme[i].load("Enlightenment",
                            lx::compositor::cursor_device_size(logical, r.scales[i]),
                            i == 0 ? nullptr : &r.theme[0]);
        m.set_themes(themes, r.scales, 3);
        m.on_tick(logical);
        LUMEN_CHECK(r.frames.take() && r.frames.front().hardware == (logical == 32));
        if (logical == 32)
            LUMEN_CHECK(r.images.take() && r.images.front().for_scale(240)->width == 64);
    }
    LUMEN_CHECK(r.stage_width == 96);
    r.reset_damage();
    const auto initial_pixels = r.staged;
    const unsigned stages = r.stages;
    const auto* cue = r.theme[0].action(role);
    LUMEN_CHECK(cue && cue->ends_ms.size() > 1);
    const auto next = m.action_deadline();
    // The final reload begins at frame zero; MOVE visibly changes at its first
    // deadline (33 ms into the bundled preview), without any intervening motion.
    LUMEN_CHECK(next == 48 + cue->ends_ms[0] * ns_per_ms);
    m.on_tick(next - 1);
    LUMEN_CHECK(r.stages == stages && r.scene.pending_damage_mask() == 0);
    const auto before = cursor_allocations.load(std::memory_order_relaxed);
    m.on_tick(next);
    const auto after = cursor_allocations.load(std::memory_order_relaxed);
    LUMEN_CHECK(before == after && r.stages == stages + 1 && !r.images.fresh());
    LUMEN_CHECK(r.stage_width == 96 && r.staged != initial_pixels);
    LUMEN_CHECK(r.scene.pending_damage_mask() == (1u << 1) && !r.scene.pending_damage(1).full);
    LUMEN_CHECK(r.scene.commit_frame(1, 2));
    lx::runtime::set_current_affinity(lx::runtime::affinity::render);
    const auto& cue_snapshot = r.scene.acquire_render_snapshot(1);
    const auto cue_content = cue_snapshot.content_generation();
    r.scene.release_render_frame(1, cue_snapshot);
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    LUMEN_CHECK(cue_content == r.content_at_reset); // no new ordinary damage for stationary MOVE
    lx::compositor::cursor_image_view shown{};
    unsigned g = 0;
    LUMEN_CHECK(m.image_for_scale(240, shown, g) && shown.width == 96);
    LUMEN_CHECK(std::ranges::equal(std::span{shown.pixels, 96 * 96}, r.staged));
    lx::scene::draw_list list{};
    r.scene.build_draw_list_into(list, 1);
    LUMEN_CHECK(list.size() == 1);
    const auto& dst = list.data()[0].dst;
    LUMEN_CHECK(dst.width == std::lround(shown.width * 0.625) &&
                dst.x == 100 - std::lround(shown.hot_x * 0.625) &&
                dst.y == 100 - std::lround(shown.hot_y * 0.625));

    m.on_motion(96, 80, 1, true);
    m.on_tick(m.action_deadline());
    LUMEN_CHECK(r.scene.commit_frame(1, 3));
    lx::runtime::set_current_affinity(lx::runtime::affinity::render);
    const auto& moved_snapshot = r.scene.acquire_render_snapshot(1);
    const auto moved_content = moved_snapshot.content_generation();
    r.scene.release_render_frame(1, moved_snapshot);
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    LUMEN_CHECK(moved_content == cue_content + 1);
}
LUMEN_TEST(cursor_software_projects_the_staged_native_variant_hotspot) {
    char path[] = "/tmp/lumen-xcursor-hotspot-XXXXXX";
    LUMEN_CHECK(mkdtemp(path) != nullptr);
    const std::filesystem::path root = path;
    const auto dir = root / "Personal" / "cursors";
    std::filesystem::create_directories(dir);
    const auto file = dir / "default";
    LUMEN_CHECK(write_file(file.string(), make_xcursor({{24, 20, 22, 1, 2, 0xFFAA0000},
                                                        {48, 48, 48, 22, 18, 0xFF0000BB}})));
    action_rig r(false);
    for (unsigned i : {0u, 2u}) {
        r.theme[i].set_search_path(path);
        r.theme[i].load("Personal", i == 0 ? 24 : 48);
    }
    const lx::compositor::xcursor_theme* themes[]{&r.theme[0], &r.theme[2]};
    const unsigned scales[]{120, 240};
    r.manager.set_themes(themes, scales, 2);
    r.scene.set_output_view(1, {{0, 0, 250, 200}, {{0, 0}, 1.0, {250, 200}}});
    r.manager.on_tick(1);
    LUMEN_CHECK(r.stage_width == 48 && r.staged[0] == 0xFF0000BB);
    lx::scene::draw_list list{};
    r.scene.build_draw_list_into(list, 1);
    LUMEN_CHECK(list.size() == 1);
    const auto& dst = list.data()[0].dst;
    LUMEN_CHECK(dst.x == 80 - 9 && dst.y == 80 - 8 && dst.width == 20 && dst.height == 22);

    // Both scale variants hit the physical cap at a 256 logical-pixel request.
    LUMEN_CHECK(write_file(file.string(), make_xcursor({{256, 256, 256, 64, 32, 0xFF0000BB}})));
    r.theme[0].load("Personal", lx::compositor::cursor_device_size(256, 120));
    r.theme[2].load("Personal", lx::compositor::cursor_device_size(256, 240));
    r.manager.set_themes(themes, scales, 2);
    r.manager.on_tick(2);
    LUMEN_CHECK(r.stage_width == 256);
    for (double scale : {1.0, 2.0}) {
        const int pixels = static_cast<int>(400 * scale);
        r.scene.set_output_view(1, {{0, 0, 400, 400}, {{0, 0}, scale, {pixels, pixels}}});
        r.scene.build_draw_list_into(list, 1);
        LUMEN_CHECK(list.size() == 1);
        const auto& capped = list.data()[0].dst;
        LUMEN_CHECK(capped.width == 256 && capped.height == 256);
        const int cursor = static_cast<int>(80 * scale);
        LUMEN_CHECK(capped.x == cursor - 64 && capped.y == cursor - 32);
    }
    std::filesystem::remove_all(root);
}
#endif

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
