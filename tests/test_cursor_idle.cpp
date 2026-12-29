// Cursor idle show/hide ([cursor] idle-hide-ms): the deadline, the fade-and-scale animation
// toward the hotspot, the wake, and what must never move it (a held button, a grab override,
// a client-hidden pointer, idle_hide_ms = 0). cursor_manager keeps no clock — the tests drive
// time synthetically through on_tick.

#include "lumen_test.hpp"

import std;
import lx.foundation;
import lx.runtime;
import lx.scene;
import lx.compositor;

using lx::compositor::cursor_frame_mailbox;
using lx::compositor::cursor_image_mailbox;
using lx::compositor::cursor_manager;
using lx::compositor::cursor_shape;
using lx::compositor::xcursor_theme;

namespace {

using clock_ns = lx::runtime::clock_time;

constexpr clock_ns operator""_ms(unsigned long long ms) {
    return static_cast<clock_ns>(ms * 1'000'000ull);
}

/// What the software path staged, one entry per in-place texture update.
struct staged_image {
    std::vector<std::uint32_t> pixels{};
    unsigned width = 0;
    unsigned height = 0;
};

bool record_stage(void* user, unsigned, const std::uint32_t* argb, unsigned width, unsigned height,
                  unsigned stride_px, unsigned, unsigned) {
    auto& log = *static_cast<std::vector<staged_image>*>(user);
    staged_image& s = log.emplace_back();
    s.width = width;
    s.height = height;
    s.pixels.resize(static_cast<std::size_t>(width) * height);
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(s.pixels.data() + static_cast<std::size_t>(y) * width,
                    argb + static_cast<std::size_t>(y) * stride_px,
                    static_cast<std::size_t>(width) * 4u);
    return true;
}

/// A cursor_manager over the built-in 24 px theme. `hardware` decides which animation path
/// the frames take: the plane images (and the image mailbox) or the software scratch.
/// `with_glow` hands the manager a glow asset: a flat premultiplied blue that fills its
/// whole 24x24 rect, so a composed image shows it wherever the built-in arrow has no
/// pixels — (20, 20) is pure glow there.
struct rig {
    xcursor_theme theme;
    cursor_frame_mailbox frames;
    cursor_image_mailbox images;
    std::vector<staged_image> staged;
    lx::scene::scene_graph scene;
    std::vector<std::uint32_t> glow_pixels{};
    lx::compositor::cursor_image_view glow_view{};
    cursor_manager m;

    explicit rig(bool hardware, bool with_glow = false) {
        theme.load("lumen-test-no-such-theme", 24); // not found: the built-ins
        cursor_manager::setup s{};
        s.themes[0] = &theme;
        s.theme_scale120[0] = 120;
        s.theme_count = 1;
        s.frames = &frames;
        s.images = &images;
        s.scene = &scene;
        s.overlay = &scene.root();
        s.hardware = hardware;
        s.plane_size = {64, 64};
        if (with_glow) {
            glow_pixels.assign(24u * 24u, 0x80000080u); // a=128, b=128 (premultiplied)
            glow_view = {glow_pixels.data(), 24, 24, 24, 0, 0};
            s.glow = &glow_view;
        }
        if (!hardware)
            m.set_texture_ops({&record_stage, nullptr, &staged});
        m.init(s);
        m.set_anim_taste(800.0, 1.0); // the [animations] defaults
    }

    /// Ticks 16 ms at a time (≤ `limit` of them), collecting every published frame's
    /// visibility and image generation, and each frame's image width at scale 120.
    void run_frames(clock_ns& t, std::vector<bool>& visible, std::vector<unsigned>& generations,
                    std::vector<unsigned>& widths, int limit = 40) {
        for (int i = 0; i < limit; ++i) {
            t += 16_ms;
            m.on_tick(t);
            while (frames.take()) {
                visible.push_back(frames.front().visible);
                generations.push_back(frames.front().image_generation);
            }
            if (images.take()) {
                const lx::compositor::cursor_plane_image* img = images.front().for_scale(120);
                widths.push_back(img ? img->width : 0);
            }
        }
    }

    /// The image the pointer shows right now (scale 120), null when none.
    [[nodiscard]] const lx::compositor::cursor_plane_image* shown_image() {
        (void)images.take();
        return images.front().for_scale(120);
    }
};

bool pixels_equal(const std::uint32_t* a, const std::uint32_t* b, unsigned w, unsigned h) {
    return std::memcmp(a, b, static_cast<std::size_t>(w) * h * 4u) == 0;
}

/// Animation frames bump the generation each time; the hidden gate's frame repeats the last
/// one (it carries no image), so strictness is required only across visible frames.
bool animation_generations_rise(const std::vector<bool>& visible,
                                const std::vector<unsigned>& gens) {
    for (std::size_t i = 1; i < gens.size(); ++i)
        if (visible[i - 1] && visible[i] && gens[i] <= gens[i - 1])
            return false;
    return true;
}

/// Drives a full idle hide (with the wake first when the pointer is idle-hidden) and checks
/// the exit's frames: generations rising across the visible frames, ending on the hidden
/// gate.
void hide_completely(rig& r, clock_ns& t) {
    r.m.note_activity(t);
    r.m.on_tick(t);
    r.m.set_idle_hide_ms(1000);
    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    t += 1100_ms;
    r.m.on_tick(t); // the deadline has passed; the exit arms
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && visible.front() && !visible.back());
    LUMEN_CHECK(animation_generations_rise(visible, gens));
    LUMEN_CHECK(gens.size() >= 3); // an animated exit, not a flip
}

} // namespace

// (a) Past the deadline the exit runs: animation frames in the mailbox (visible until the
// end, generation bumped per frame, image shrinking toward the hotspot), then a steady
// hidden state with no per-frame work.
LUMEN_TEST(cursor_idle_hides_with_animation_frames_after_the_deadline) {
    rig r(true);
    r.m.set_idle_hide_ms(1000);
    const clock_ns t0 = 1'000'000'000;
    r.m.note_activity(t0);
    r.m.on_tick(t0);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    const unsigned full_generation = r.frames.front().image_generation;

    r.m.on_tick(t0 + 1001_ms); // the deadline passes: the exit arms, no frame yet
    LUMEN_CHECK(!r.frames.fresh());

    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    clock_ns t = t0 + 1001_ms;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(visible.size() >= 3);
    LUMEN_CHECK(visible.front());
    LUMEN_CHECK(!visible.back());
    LUMEN_CHECK(gens.front() > full_generation); // animation frames carry new images
    LUMEN_CHECK(animation_generations_rise(visible, gens));
    // Each exit frame's image is non-empty and never larger than the one before it; the
    // hidden gate's frame publishes no image.
    LUMEN_CHECK(widths.size() ==
                static_cast<std::size_t>(std::count(visible.begin(), visible.end(), true)));
    for (std::size_t i = 0; i < widths.size(); ++i) {
        LUMEN_CHECK(widths[i] >= 1 && widths[i] <= 24);
        if (i != 0 && visible[i - 1])
            LUMEN_CHECK(widths[i] <= widths[i - 1]);
    }

    // Steady hidden: nothing further is published, images included.
    for (int i = 0; i < 5; ++i) {
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.frames.fresh() && !r.images.fresh());
    }
}

// (b) Motion after hidden: entrance frames back to the resolved state, landing bit-exactly
// on the full image; then steady again. The first entrance frame is not a full-size flash.
LUMEN_TEST(cursor_idle_wake_animates_back_and_lands_on_the_full_image) {
    rig r(true);
    clock_ns t = 1'000'000'000;
    hide_completely(r, t);

    const auto full = r.theme.image(cursor_shape::default_);
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.fresh()); // the entrance's first frame (fully faded)
    (void)r.frames.take();
    LUMEN_CHECK(r.frames.front().visible);
    const lx::compositor::cursor_plane_image* first = r.shown_image();
    LUMEN_CHECK(first != nullptr && first->width < full.width); // no wake flash

    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(visible.size() >= 2);
    LUMEN_CHECK(visible.front() && visible.back());
    LUMEN_CHECK(animation_generations_rise(visible, gens));
    // The landing is the resolved image, exactly.
    const lx::compositor::cursor_plane_image* img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->width == full.width && img->height == full.height);
    LUMEN_CHECK(img->hot_x == full.hot_x && img->hot_y == full.hot_y);
    LUMEN_CHECK(pixels_equal(img->pixels.data(), full.pixels, full.width, full.height));

    // Steady shown: no per-frame work, no further images.
    for (int i = 0; i < 5; ++i) {
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.frames.fresh() && !r.images.fresh());
    }
}

// (c) idle_hide_ms = 0 never hides, and lifts an idle hide at once — with the resolved
// image restaged (the plane must not keep the last animation frame).
LUMEN_TEST(cursor_idle_disabled_never_hides) {
    rig r(true);
    r.m.set_idle_hide_ms(1000);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    r.m.set_idle_hide_ms(0);
    r.m.on_tick(t); // applies: publishes once, nothing visually changed
    LUMEN_CHECK(r.frames.take());
    r.m.on_tick(t + 3'600'000_ms); // an hour of stillness
    LUMEN_CHECK(!r.frames.fresh());
    LUMEN_CHECK(r.frames.front().visible);

    hide_completely(r, t); // hidden again
    r.m.set_idle_hide_ms(0);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible); // the gate lifts at once
    const auto full = r.theme.image(cursor_shape::default_);
    const lx::compositor::cursor_plane_image* img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->width == full.width); // restaged, not the exit frame
    LUMEN_CHECK(pixels_equal(img->pixels.data(), full.pixels, full.width, full.height));
}

// (d) Activity resets the deadline: no hide while input keeps coming.
LUMEN_TEST(cursor_idle_activity_resets_the_deadline) {
    rig r(true);
    r.m.set_idle_hide_ms(100);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take());

    for (int i = 1; i <= 5; ++i) {
        t += 90_ms;
        r.m.note_activity(t); // a new input every 90 ms, always inside the deadline
        r.m.on_tick(t);
        LUMEN_CHECK(!r.frames.fresh());
        LUMEN_CHECK(r.frames.front().visible);
    }
    t += 150_ms; // now the deadline really passes
    r.m.on_tick(t);
    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && !visible.back());
}

// (e) A client-hidden pointer stays hidden through a wake; its own request wins.
LUMEN_TEST(cursor_idle_client_hidden_stays_hidden_through_wake) {
    rig r(true);
    r.m.set_idle_hide_ms(100);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);

    // The client hides its pointer (set_cursor null).
    r.m.set_client_surface(lx::surface_id{}, 0, 0);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && !r.frames.front().visible);

    r.m.note_activity(t + 50_ms); // the user moves — nothing to wake
    for (int i = 0; i < 10; ++i) {
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.frames.fresh());
    }
    LUMEN_CHECK(!r.frames.front().visible);

    // The client asks for a cursor again: it shows, idle logic or not.
    r.m.set_client_shape(cursor_shape::pointer);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
}

// (f) A held button never triggers a hide; the release re-arms the deadline as the activity
// it is. A grab override (interactive move/resize, dnd) pauses hiding and releases cleanly.
LUMEN_TEST(cursor_idle_held_button_and_grab_pause_the_deadline) {
    rig r(true);
    r.m.set_idle_hide_ms(1000);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.note_pointer_button(true);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);

    r.m.on_tick(t + 10'000_ms); // ten seconds into a held button
    LUMEN_CHECK(!r.frames.fresh());
    LUMEN_CHECK(r.frames.front().visible);

    r.m.note_pointer_button(false);
    r.m.note_activity(t + 10'000_ms); // the release is the user's input
    r.m.on_tick(t + 11'001_ms);       // the deadline, counted from the release
    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && !visible.back());

    hide_completely(r, t); // hidden again
    r.m.set_override(cursor_shape::move);
    r.m.note_activity(t); // the wake runs under the grab override
    r.m.on_tick(t);
    r.run_frames(t, visible, gens, widths, 20);
    LUMEN_CHECK(visible.back());
    r.m.on_tick(t + 10'000_ms); // the grab holds the deadline off
    LUMEN_CHECK(!r.frames.fresh());
    LUMEN_CHECK(r.frames.front().visible);
    r.m.clear_override();
    r.m.on_tick(t + 11'001_ms); // released: the elapsed deadline fires
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && !visible.back());
}

// The software path: the animation resamples into the preallocated scratch and stages each
// frame in place; the wake stages no full-size frame before its first entrance frame, and
// the landing is the full image.
LUMEN_TEST(cursor_idle_software_path_stages_the_animation_frames) {
    rig r(false);
    r.m.set_idle_hide_ms(1000);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.staged.size() == 1); // the resolved image, staged once

    t += 1100_ms;
    r.m.on_tick(t); // the exit arms
    const clock_ns armed = t;
    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && visible.front() && !visible.back());
    LUMEN_CHECK(armed < t);
    LUMEN_CHECK(animation_generations_rise(visible, gens));
    // Exit frames shrank in place.
    bool shrank = false;
    for (std::size_t i = 1; i < r.staged.size(); ++i)
        shrank = shrank || r.staged[i].width < r.staged[i - 1].width;
    LUMEN_CHECK(shrank);

    const auto full = r.theme.image(cursor_shape::default_);
    const std::size_t hidden_stages = r.staged.size();
    r.m.note_activity(t);
    r.m.on_tick(t); // the entrance's first frame
    LUMEN_CHECK(r.staged.size() == hidden_stages + 1);
    LUMEN_CHECK(r.staged.back().width < full.width); // no wake flash
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(visible.back());
    // The landing is the full image, exactly.
    const staged_image& last = r.staged.back();
    LUMEN_CHECK(last.width == full.width && last.height == full.height);
    LUMEN_CHECK(pixels_equal(last.pixels.data(), full.pixels, full.width, full.height));
}

// Capture's view of the idle animation: while the exit runs, image_for_scale serves the
// settled image — a capture session's buffer keeps the steady size (the screen keeps the
// animation through the plane and the software paths) — and the idle-hidden gate shows
// nothing.
LUMEN_TEST(cursor_idle_capture_sees_the_settled_image_during_the_animation) {
    rig r(true);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    lx::compositor::cursor_image_view steady{};
    unsigned generation = 0;
    LUMEN_CHECK(r.m.image_for_scale(120, steady, generation));
    LUMEN_CHECK(!steady.empty());

    // The exit arms, then its animation frames render: capture still sees the steady width
    // and height, not the animation's resized frame. (The springs start at the first sample
    // after the launch, so the resize appears from the second animation frame on.)
    r.m.set_idle_hide_ms(1000);
    r.m.on_tick(t + 1001_ms); // the deadline passes: the exit arms, no frame yet
    t += 16_ms;
    r.m.on_tick(t); // the exit's first animation frame (full-size: the springs start here)
    t += 16_ms;
    r.m.on_tick(t); // the second: the image is resampled below the steady size
    lx::compositor::cursor_image_view during{};
    unsigned during_generation = 0;
    LUMEN_CHECK(r.m.image_for_scale(120, during, during_generation));
    LUMEN_CHECK(during.width == steady.width && during.height == steady.height);

    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths); // the rest of the exit; it lands
    LUMEN_CHECK(!visible.empty() && !visible.back());
    lx::compositor::cursor_image_view hidden{};
    unsigned hidden_generation = 0;
    LUMEN_CHECK(!r.m.image_for_scale(120, hidden, hidden_generation)); // nothing when hidden
}

// ── the idle glow ([cursor] idle-glow) ──
//
// The glow asset is a flat premultiplied blue over the whole 24x24 rect, so pixel
// (20, 20) — outside the built-in arrow — is pure glow in a composed image and
// exactly 0 in the plain one: every assertion below reads that pixel.

// The glow arms after 2/5 of the hide timeout, composes under the resolved image
// (one generation per quantized step — a handful of rebuilds per second, never one
// per frame), and stops dead on input. Counting stops before the hide deadline so
// only glow steps are counted.
LUMEN_TEST(cursor_glow_breathes_in_quantized_steps_after_the_delay_and_dies_on_input) {
    rig r(true, true);
    r.m.set_idle_hide_ms(1000); // glow delay 400 ms; hide deadline 1000 ms
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    (void)r.images.take();

    // Before the delay: no glow, no images.
    for (int i = 0; i < 24; ++i) { // 384 ms of ticks, still short of 400 ms
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.images.fresh());
    }

    // Past the delay the glow is there: composed under the arrow, (20, 20) is the glow.
    t += 32_ms; // 416 ms
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());
    const lx::compositor::cursor_plane_image* img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->width == 24);
    const std::size_t probe = 20u * 24u + 20u;
    LUMEN_CHECK(img->pixels[probe] != 0u);
    const unsigned first_alpha = img->pixels[probe] >> 24;
    LUMEN_CHECK(first_alpha > 0 && first_alpha <= 128); // faded, breathing upward

    // The brighten phase, up to just before the hide deadline: quantized steps — a
    // few images over 544 ms, not one per tick (34 ticks).
    unsigned publishes = 0;
    const clock_ns count_end = t + 544_ms;
    while (t < count_end) {
        t += 16_ms;
        r.m.on_tick(t);
        if (r.images.take())
            ++publishes;
    }
    LUMEN_CHECK(publishes >= 3);  // it breathes — the alpha really changes
    LUMEN_CHECK(publishes <= 12); // quantized, never one image per frame

    // Any input kills it at once: the very next image is the plain resolved one.
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());
    img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->pixels[probe] == 0u);
    // And nothing breathes while the input keeps coming.
    for (int i = 0; i < 20; ++i) {
        t += 16_ms;
        r.m.note_activity(t);
        r.m.on_tick(t);
        LUMEN_CHECK(!r.images.fresh());
    }
}

// Capture reads the composed image while the glow breathes (it rides image_for_scale
// like the plane and the software paths do), and the exit fade carries the glow: the
// first exit frame is the last bake, and it fades to the hidden gate.
LUMEN_TEST(cursor_glow_rides_capture_and_the_exit_fade) {
    rig r(true, true);
    r.m.set_idle_hide_ms(1000);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take());
    (void)r.images.take();
    t += 500_ms; // well past the glow delay
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());

    lx::compositor::cursor_image_view capture{};
    unsigned generation = 0;
    LUMEN_CHECK(r.m.image_for_scale(120, capture, generation));
    LUMEN_CHECK(!capture.empty() && capture.pixels[20u * 24u + 20u] != 0u); // the glow
    unsigned glow_generation = generation;

    // The exit arms and renders: the first animation frame is the glow's bake, full
    // size and full alpha (springs start at rest), then it fades away like any exit.
    t += 600_ms;
    r.m.on_tick(t); // the deadline has passed; the exit arms
    t += 16_ms;
    r.m.on_tick(t); // the exit's first frame
    LUMEN_CHECK(r.images.take());
    const lx::compositor::cursor_plane_image* first = r.shown_image();
    LUMEN_CHECK(first != nullptr && first->width == 24);
    LUMEN_CHECK(first->pixels[20u * 24u + 20u] == capture.pixels[20u * 24u + 20u]);
    LUMEN_CHECK(r.frames.take() && r.frames.front().image_generation > glow_generation);

    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && visible.front() && !visible.back());
    lx::compositor::cursor_image_view hidden{};
    LUMEN_CHECK(!r.m.image_for_scale(120, hidden, generation));
}

// idle_hide_ms = 0: E's fixed 10 s delay, then the glow breathes indefinitely — the
// pointer never hides, and the breath stays quantized.
LUMEN_TEST(cursor_glow_with_no_timeout_breathes_indefinitely_after_tens_seconds) {
    rig r(true, true);
    r.m.set_idle_hide_ms(0); // never hides; glow delay is E's 10 s
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    (void)r.images.take();

    t += 9'000_ms;
    r.m.on_tick(t);
    LUMEN_CHECK(!r.images.fresh()); // still inside the delay

    unsigned publishes = 0;
    std::vector<unsigned> alphas;
    for (int i = 0; i < 188; ++i) { // one full breath (3000 ms), ticked at 16 ms
        t += 16_ms;
        r.m.on_tick(t);
        if (r.images.take()) {
            ++publishes;
            const lx::compositor::cursor_plane_image* im = r.shown_image();
            if (im != nullptr)
                alphas.push_back(im->pixels[20u * 24u + 20u] >> 24);
        }
        LUMEN_CHECK(r.frames.front().visible); // never hides
    }
    LUMEN_CHECK(publishes >= 8 && publishes <= 20); // quantized, a handful per second
    // The breath stays inside its band: faded (the glow asset's own alpha at the
    // 128 floor ≈ 65 at this pixel) up to visible (its full 128 at the 255 peak) —
    // it never dips toward invisible and never falls outside faded..visible.
    LUMEN_CHECK(!alphas.empty());
    for (const unsigned a : alphas)
        LUMEN_CHECK(a >= 60 && a <= 130);
    LUMEN_CHECK(*std::ranges::max_element(alphas) >= 120); // it really reaches visible
    for (int i = 0; i < 62; ++i) { // another second: still breathing, visible
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(r.frames.front().visible);
    }
}

// The switch is live: off ends the glow at once (back to the plain image, one
// rebuild) and stays off; on revives it past the delay. Without an asset there is
// no glow either way, and nothing ever publishes for it.
LUMEN_TEST(cursor_glow_switch_is_live_and_a_missing_asset_means_no_glow) {
    rig r(true, true);
    r.m.set_idle_hide_ms(1000);
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take());
    (void)r.images.take();
    t += 500_ms;
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take()); // glowing

    r.m.set_glow_enabled(false);
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take()); // the plain image goes back out
    const lx::compositor::cursor_plane_image* img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->pixels[20u * 24u + 20u] == 0u);
    for (int i = 0; i < 20; ++i) { // off stays off
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.images.fresh());
    }

    r.m.set_glow_enabled(true);
    r.m.on_tick(t); // still idle past the delay: it composes again
    LUMEN_CHECK(r.images.take());
    img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->pixels[20u * 24u + 20u] != 0u);

    // No asset, no glow: identical ticks publish nothing.
    rig bare(false);
    bare.m.set_idle_hide_ms(1000);
    t = 1'000'000'000;
    bare.m.note_activity(t);
    bare.m.on_tick(t);
    LUMEN_CHECK(bare.staged.size() == 1); // the resolved image, staged once
    LUMEN_CHECK(bare.frames.take() && bare.frames.front().visible);
    t += 5'000_ms;
    bare.m.on_tick(t); // the hide arms (no glow ever stepped in between)
    LUMEN_CHECK(!bare.frames.fresh());
}

// A grab override (interactive move/resize, dnd) appearing mid-breath ends the glow at
// once: idle_glow_tick wants `override_ == none`, so glow_stop runs and the overridden
// shape goes out plain — exactly the theme's image, no bake. Nothing breathes while the
// grab holds (it pauses the hide deadline too), and released, still idle past the delay,
// the glow arms again.
LUMEN_TEST(cursor_glow_stops_when_a_grab_override_appears_during_a_breath) {
    rig r(true, true);
    r.m.set_idle_hide_ms(1000); // glow delay 400 ms; hide deadline 1000 ms
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    (void)r.images.take();

    t += 500_ms; // past the delay: breathing
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());
    const std::size_t probe = 20u * 24u + 20u;
    const lx::compositor::cursor_plane_image* img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->pixels[probe] != 0u);

    // The override resolves to its own shape and glow_stop runs on the same tick: what
    // goes out is the theme's move image, no glow under it.
    r.m.set_override(cursor_shape::move);
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());
    img = r.shown_image();
    const auto plain = r.theme.image(cursor_shape::move);
    LUMEN_CHECK(img != nullptr && img->width == plain.width && img->height == plain.height);
    LUMEN_CHECK(pixels_equal(img->pixels.data(), plain.pixels, plain.width, plain.height));

    // Nothing breathes while the grab holds (and the pointer stays: the grab pauses the
    // hide deadline).
    for (int i = 0; i < 20; ++i) {
        t += 16_ms;
        r.m.on_tick(t);
        LUMEN_CHECK(!r.images.fresh());
        LUMEN_CHECK(r.frames.front().visible);
    }

    // Released: still idle and past the delay — the glow arms again.
    r.m.clear_override();
    r.m.on_tick(t);
    LUMEN_CHECK(r.images.take());
    img = r.shown_image();
    LUMEN_CHECK(img != nullptr && img->pixels[probe] != 0u);
}

// The software path composes the glow through the same branches the plane path has,
// staging instead of publishing: the breath bakes into the scratch in place
// (`update_software` reads the bake view), input kills it (the plain image is staged
// once), and the exit fade composes it while shrinking (`idle_render_frame`'s scratch
// branch) until the hidden gate stops everything.
LUMEN_TEST(cursor_glow_composes_through_the_software_path) {
    rig r(false, true);         // software: every stage lands in `r.staged`
    r.m.set_idle_hide_ms(1000); // glow delay 400 ms; hide deadline 1000 ms
    clock_ns t = 1'000'000'000;
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.frames.take() && r.frames.front().visible);
    LUMEN_CHECK(r.staged.size() == 1); // the resolved image, staged once — no glow yet
    const std::size_t probe = 20u * 24u + 20u;
    LUMEN_CHECK(r.staged.back().pixels[probe] == 0u);

    // Past the delay the bake is staged in place: full size, glow under the arrow.
    t += 416_ms;
    r.m.on_tick(t);
    LUMEN_CHECK(r.staged.size() == 2);
    const staged_image& bake = r.staged.back();
    LUMEN_CHECK(bake.width == 24 && bake.height == 24);
    LUMEN_CHECK(bake.pixels[probe] != 0u);

    // The breath stays quantized on the software path too: a handful of stages over
    // 544 ms (just before the hide deadline), never one per tick.
    const std::size_t breath_start = r.staged.size();
    const clock_ns count_end = t + 544_ms;
    while (t < count_end) {
        t += 16_ms;
        r.m.on_tick(t);
    }
    const std::size_t breath_stages = r.staged.size() - breath_start;
    LUMEN_CHECK(breath_stages >= 3 && breath_stages <= 12);

    // Input kills it: the very next stage is the plain resolved image again.
    r.m.note_activity(t);
    r.m.on_tick(t);
    LUMEN_CHECK(r.staged.size() == breath_start + breath_stages + 1);
    const auto full = r.theme.image(cursor_shape::default_);
    const staged_image& plain = r.staged.back();
    LUMEN_CHECK(plain.width == full.width && plain.height == full.height);
    LUMEN_CHECK(pixels_equal(plain.pixels.data(), full.pixels, full.width, full.height));

    // Idle again past the delay: the glow re-arms; then the hide deadline passes and the
    // exit fade carries the glow (the arm tick itself stages nothing).
    t += 500_ms;
    r.m.on_tick(t);
    LUMEN_CHECK(r.staged.size() == breath_start + breath_stages + 2);
    LUMEN_CHECK(r.staged.back().width == 24 && r.staged.back().pixels[probe] != 0u);
    t += 600_ms;
    r.m.on_tick(t); // the deadline has passed; the exit arms
    const std::size_t exit_start = r.staged.size();
    std::vector<bool> visible;
    std::vector<unsigned> gens;
    std::vector<unsigned> widths;
    r.run_frames(t, visible, gens, widths);
    LUMEN_CHECK(!visible.empty() && visible.front() && !visible.back());
    LUMEN_CHECK(r.staged.size() >= exit_start + 3); // an animated exit, not a flip
    const staged_image& first_fade = r.staged[exit_start];
    LUMEN_CHECK(first_fade.width == 24 && first_fade.pixels[probe] != 0u); // the glow rides
    bool shrank = false;
    for (std::size_t i = exit_start + 1; i < r.staged.size(); ++i)
        shrank = shrank || r.staged[i].width < r.staged[i - 1].width;
    LUMEN_CHECK(shrank);

    // Steady hidden: nothing further is staged.
    const std::size_t landed = r.staged.size();
    for (int i = 0; i < 5; ++i) {
        t += 16_ms;
        r.m.on_tick(t);
    }
    LUMEN_CHECK(r.staged.size() == landed);
}

LUMEN_TEST(cursor_same_size_theme_reload_restages_static_pixels) {
    rig r(true);
    r.m.on_tick(1);
    LUMEN_CHECK(r.frames.take() && r.frames.front().hardware);
    LUMEN_CHECK(r.shown_image() != nullptr);
    const unsigned g = r.frames.front().image_generation;
    const auto old = r.theme.image(cursor_shape::default_);
    r.theme.load("lumen-test-no-such-theme", 24);
    const auto fresh = r.theme.image(cursor_shape::default_);
    LUMEN_CHECK(old.pixels == fresh.pixels && fresh.width == old.width);
    const xcursor_theme* themes[]{&r.theme};
    const unsigned scales[]{120};
    r.m.set_themes(themes, scales, 1);
    r.m.on_tick(2);
    LUMEN_CHECK(r.frames.take() && r.frames.front().hardware &&
                r.frames.front().image_generation > g);
    LUMEN_CHECK(r.images.fresh() &&
                r.shown_image()->generation == r.frames.front().image_generation);
    LUMEN_CHECK(r.m.action_deadline() == 0);
}

LUMEN_TEST(cursor_client_surface_bilinear_and_unclamped_logical_hotspot_are_unchanged) {
    rig r(true);
    const lx::surface_id surface{1};
    const std::uint32_t pixels[]{0x00400000, 0, 0, 0};
    r.m.set_client_surface(surface, 3, -2);
    r.m.on_client_surface_commit(surface, pixels, 2, 2, 2, true, 1, 1, 3, 3);
    r.m.on_tick(1);
    LUMEN_CHECK(r.frames.take() && r.frames.front().hardware);
    const auto* img = r.shown_image();
    LUMEN_CHECK(img && img->width == 3 && img->height == 3);
    LUMEN_CHECK(img->hot_x == 2 && img->hot_y == -3);
    LUMEN_CHECK(img->pixels[0] == 0xFF400000 && img->pixels[1] == 0xFF200000 &&
                img->pixels[4] == 0xFF100000 && img->pixels[8] == 0xFF000000);
    LUMEN_CHECK(r.m.action_deadline() == 0);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
