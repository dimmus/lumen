// lumen-perf's window side: EFL perf.c's harness on the ADR-010 engine. The window is one
// retained node, the stage — the gray background rectangle, then every object of the test in
// flight as a `quad` primitive, read from a fixed table — and what drives it is perf.c's
// sequence as sources on the application's event loop: the spin-up idler, the timer that
// starts the first test and each next one, the exit timer, and the animator. The numbers are
// lumen.perf.core's; main.cpp's header documents the whole methodology.

module;

#include <stdio.h>

export module lumen.perf.ui;

import std;

import lx.foundation;
import lx.runtime;
import lx.ui;
import lx.ui.host;

import lumen.perf.core;

export namespace lumen::perf {

/// perf.c's `elm_main` from the idler on. Adds this run's sources to `loop` — the spin-up
/// idler, the timer that starts the first test `opts.spin_up_delay` seconds later and each
/// next one 0.5 s after the last, the exit timer, the animator — and returns. Call it before
/// the window of `surface` opens (`lx::app::window::host_surface` is that surface before its
/// `open`): the loop dispatches its sources in the order they were added, and the animator is
/// to tick before the surface's frame source draws, in the loop iteration a frame callback
/// arrives in — as EFL's animator runs before Evas renders. `surface::create` adds that frame
/// source when the window opens, so an open surface has it ahead already: `start` refuses one
/// (`invalid_argument`) rather than draw every tick's picture a frame late. The run ends in
/// `exit(user)` a second after the last average; `stop` takes the sources back off the loop.
/// UI thread.
[[nodiscard]] lx::result<void> start(lx::runtime::event_loop& loop, lx::ui::host::surface& surface,
                                     const options& opts, void (*exit)(void* user), void* user);
void stop() noexcept;

/// Where the record of frame `frame` (`frame < committed`) sits among the `kept` newest records
/// of a frame ring of `capacity` slots: the pairing the harness reads a frame's production time
/// through, as pure index arithmetic so a test can drive it with no surface. lx.ui.host counts
/// a frame in `stats().frames` and writes its record in the same commit, so the ring is in
/// step with the count exactly while `kept == min(committed, capacity)`; frame `frame` is then
/// `committed - 1 - frame` records behind the newest. No value: the ring is not kept, the
/// record is gone (the ring wrapped past it), the two are out of step — nothing is read from a
/// ring whose pairing would be a guess — or `frame >= committed`.
[[nodiscard]] constexpr std::optional<unsigned>
frame_record_index(std::uint64_t committed, std::uint64_t frame, unsigned kept, unsigned capacity) {
    if (frame >= committed || kept == 0)
        return std::nullopt;
    if (kept != static_cast<unsigned>(std::min(committed, std::uint64_t{capacity})))
        return std::nullopt;
    const std::uint64_t back = committed - 1 - frame;
    if (back >= kept)
        return std::nullopt;
    return static_cast<unsigned>(kept - 1 - back);
}

/// The window's `describe_fn`: the stage, placed by the root at the window.
lx::ui::child describe(lx::ui::build_context& ctx);

} // namespace lumen::perf

module : private;

namespace lumen::perf {

namespace {

/// Seconds to the loop's clock (CLOCK_MONOTONIC ns, the UI frame clock's base).
[[nodiscard]] constexpr lx::runtime::clock_time to_ns(double s) {
    return static_cast<lx::runtime::clock_time>(s * 1e9);
}

/// perf.c's file statics and its callbacks, as one object. A run's whole state is here: the
/// stage reads the object tables, the loop's sources call back into it.
class harness {
public:
    harness();
    ~harness();
    harness(const harness&) = delete;
    harness& operator=(const harness&) = delete;

    [[nodiscard]] lx::result<void> start(lx::runtime::event_loop& loop,
                                         lx::ui::host::surface& surface, const options& opts,
                                         void (*exit)(void* user), void* user);
    void stop() noexcept;

    // ── what the loop's sources ask of it ──
    /// The animator has a tick to run: a test is in flight and a frame callback arrived since
    /// the last tick.
    [[nodiscard]] bool tick_due() const {
        return running_ && surface_->stats().frame_callbacks != callbacks_seen_;
    }
    /// perf.c `anim_tick`.
    void anim_tick();
    /// The spin-up idler's callback: keep the loop from ever blocking.
    void on_spin();
    /// perf.c `all_tests_delay` / `next_test_delay`: the next test, or the end of the run.
    void all_tests();
    /// perf.c `exit_delay`.
    void exit() const { exit_fn_(user_); }

    // ── the stage ──
    /// The stage's `emit`: the background rectangle, then every object of the test in flight.
    void draw(lx::ui::draw_scope& out, lx::rect2i bounds) const;

private:
    struct sources;

    /// perf.c `anim_tick`'s `f >= 1.0` block.
    void finish_test();
    /// perf.c `render_post` for every frame committed since the last call.
    void account_frames();
    /// The test in flight: `all_tests` has not moved past it until `finish_test`.
    [[nodiscard]] const test_spec& in_flight() const {
        return k_tests[opts_.tests_to_do[test_pos_] - 1];
    }
    /// perf_test_XX.c `tick`: every object at the test's position `f`, its file's offsets.
    void position(const test_spec& test, double f);
    /// perf_test_XX.c `init`: `srnd()`, then one rectangle per object, with its colour.
    void init_objects(const test_spec& spec);

    [[nodiscard]] static double now_s() { return static_cast<double>(lx::ui::ui_now_ns()) * 1e-9; }

    lx::runtime::event_loop* loop_ = nullptr;
    lx::ui::host::surface* surface_ = nullptr;
    std::unique_ptr<sources> sources_;
    accounting acc_{k_default_run_time};
    options opts_{};
    void (*exit_fn_)(void* user) = nullptr;
    void* user_ = nullptr;
    unsigned test_pos_ = 0;
    bool running_ = false;
    /// The surface's frame-callback counter at the last tick (the animator's trigger).
    std::uint64_t callbacks_seen_ = 0;
    /// The surface's frame count as far as the frames were last accounted.
    std::uint64_t frames_seen_ = 0;
    int object_count_ = 0;
    color_source rnd_{};
    lx::ui::packed_quad_style background_{};
    /// perf_test_XX.c's `objs[]`: each object's geometry (what `tick` writes) and its colour
    /// packed once at `init` (what `emit` copies). Fixed capacity: nothing allocates between
    /// tests or between frames.
    std::array<lx::rect2i, k_max_objects> rects_{};
    std::array<lx::ui::packed_quad_style, k_max_objects> styles_{};
};

/// EFL's `ecore_animator` as a loop source: `anim_tick` once per compositor frame event,
/// before the frame is drawn. Its trigger is the surface's frame-callback counter — not
/// `frame_due()`, which the frame source consumes — so a loop that dispatched it after the
/// frame source would draw each tick's picture one frame late, never stall the run.
struct animator final : lx::runtime::event_source {
    explicit animator(harness& h) : h_(h) {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        const bool due = h_.tick_due();
        timeout = due ? 0 : -1;
        return due;
    }
    bool check() override { return h_.tick_due(); }
    bool dispatch() override {
        h_.anim_tick();
        return true;
    }
    harness& h_;
};

/// The stage's props: the harness its `emit` draws from.
struct perf_harness_ptr {
    const harness* harness;
};

/// The stage: the whole window tree. Placed by the root, so it never measures; a leaf, so
/// `hit_test` is the default `pass` — the objects and the background take no input, EFL's
/// `evas_object_pass_events_set`.
class stage_node final : public lx::ui::ui_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }

    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "perf_stage"; }
    /// Nothing layout reads ever changes: false leaves the node clean.
    bool apply(const perf_harness_ptr& props) {
        harness_ = props.harness;
        return false;
    }
    void emit(lx::ui::draw_scope& out) const override {
        if (harness_)
            harness_->draw(out, bounds());
    }

private:
    const harness* harness_ = nullptr;
};

harness& the() {
    // Never destroyed: the stage in the window's tree holds its address, and a retained tree
    // may outlive any static of main's.
    static harness* const run = new harness{};
    return *run;
}

} // namespace

lx::result<void> start(lx::runtime::event_loop& loop, lx::ui::host::surface& surface,
                       const options& opts, void (*exit)(void* user), void* user) {
    return the().start(loop, surface, opts, exit, user);
}

void stop() noexcept {
    the().stop();
}

lx::ui::child describe(lx::ui::build_context& ctx) {
    (void)ctx;
    return lx::ui::describe<stage_node, perf_harness_ptr>(perf_harness_ptr{&the()});
}

namespace {

/// The run's sources on the loop, in the order `start` adds them.
struct harness::sources {
    explicit sources(harness& h)
        : spin(1'000'000, lx::runtime::task{[h = &h] { h->on_spin(); }}, true),
          tests_timer(0, lx::runtime::task{[h = &h] { h->all_tests(); }}, false),
          exit_timer(0, lx::runtime::task{[h = &h] { h->exit(); }}, false),
          anim(h) {
        // A one-shot timer is born armed for now: only `schedule_at` may fire these.
        tests_timer.set_enabled(false);
        exit_timer.set_enabled(false);
    }

    /// EFL's spin-up idler (`_spincpu_up_idler`) returns EINA_TRUE for the whole run: the loop
    /// never blocks, so the core never idles between frames. `idle_source` fires once, so a
    /// timer re-armed to now inside its own callback is the equivalent — `prepare` then always
    /// reports a due timer and the loop iterates without waiting.
    lx::runtime::timer_source spin;
    /// `ecore_timer_add(spin_up_delay, all_tests_delay)`, then the 0.5 s `next_test_delay`.
    lx::runtime::timer_source tests_timer;
    /// `ecore_timer_add(1.0, exit_delay)`.
    lx::runtime::timer_source exit_timer;
    animator anim;
};

harness::harness() {
    // elm_win's resize object: a rectangle at 128, 128, 128, 255.
    lx::ui::quad_style bg{};
    bg.background = lx::color::rgb(128.f / 255.f, 128.f / 255.f, 128.f / 255.f);
    background_ = lx::ui::pack_quad_style(bg);
}

// Out of line: `sources` is complete only here.
harness::~harness() = default;

lx::result<void> harness::start(lx::runtime::event_loop& loop, lx::ui::host::surface& surface,
                                const options& opts, void (*exit)(void* user), void* user) {
    // Its frame source joined the loop when the surface was created, ahead of this animator:
    // from behind it every tick's picture would be a frame late.
    if (surface.valid())
        return lx::invalid_argument("lumen::perf::start: the surface is open already");
    loop_ = &loop;
    surface_ = &surface;
    opts_ = opts;
    acc_ = accounting{opts.run_time};
    exit_fn_ = exit;
    user_ = user;
    callbacks_seen_ = surface.stats().frame_callbacks;
    frames_seen_ = surface.stats().frames;
    sources_ = std::make_unique<sources>(*this);
    loop.add_source(&sources_->spin);
    loop.add_source(&sources_->tests_timer);
    loop.add_source(&sources_->exit_timer);
    loop.add_source(&sources_->anim);
    sources_->tests_timer.schedule_at(loop.now() + to_ns(opts.spin_up_delay));
    return {};
}

void harness::stop() noexcept {
    if (!sources_)
        return;
    lx::runtime::event_source* const list[] = {&sources_->spin, &sources_->tests_timer,
                                               &sources_->exit_timer, &sources_->anim};
    for (lx::runtime::event_source* s : list)
        loop_->remove_source(s);
    sources_.reset();
    surface_ = nullptr;
    loop_ = nullptr;
}

void harness::on_spin() {
    sources_->spin.schedule_at(loop_->now());
}

void harness::all_tests() {
    if (test_pos_ >= opts_.tests_to_do.size()) {
        std::print("{}{}{}", k_separator, average_line(acc_.weighted_average()).view(),
                   k_separator);
        std::fflush(stdout);
        sources_->exit_timer.schedule_at(loop_->now() + to_ns(k_exit_delay_s));
        return;
    }
    const test_spec& spec = in_flight();
    init_objects(spec);
    // The first tick places the objects before timing starts.
    position(spec, 0.0);
    acc_.begin(spec, now_s());
    callbacks_seen_ = surface_->stats().frame_callbacks;
    running_ = true;
    // ecore_animator_add: a frame per compositor frame callback from here to the test's end.
    surface_->set_continuous(true);
}

void harness::anim_tick() {
    // The frames committed since the last tick had their render_post in between.
    account_frames();
    const accounting::tick t = acc_.on_tick(now_s());
    position(in_flight(), t.f);
    callbacks_seen_ = surface_->stats().frame_callbacks;
    if (t.ended)
        finish_test();
}

void harness::finish_test() {
    std::print("{}", result_line(acc_.result()).view());
    std::fflush(stdout);
    // EINA_LIST_FREE(cleanup_list, o) evas_object_del(o)
    object_count_ = 0;
    ++test_pos_;
    running_ = false;
    // ecore_animator_del
    surface_->set_continuous(false);
    // Evas renders the canvas the deleted objects left dirty before the loop goes on: the
    // frame source draws the emptied stage in this same iteration, and that frame is the next
    // test's first dropped one — perf.c's counters are only reset here.
    surface_->root().damage().add(surface_->root().bounds());
    // ecore_timer_add(0.5, next_test_delay)
    sources_->tests_timer.schedule_at(loop_->now() + to_ns(k_between_tests_s));
}

void harness::account_frames() {
    const std::uint64_t committed = surface_->stats().frames;
    const unsigned kept = surface_->frame_count();
    while (frames_seen_ < committed) {
        double production = 0.0;
        // A frame whose record the ring wrapped past still counts, with no time.
        if (const auto slot =
                frame_record_index(committed, frames_seen_, kept, lx::ui::host::k_frame_ring)) {
            const lx::ui::host::frame_record& r = surface_->frame_at(*slot);
            if (r.commit_ns >= r.start_ns)
                production = static_cast<double>(r.commit_ns - r.start_ns) * 1e-9;
        }
        acc_.on_frame(production);
        ++frames_seen_;
    }
}

void harness::position(const test_spec& test, double f) {
    // evas_output_viewport_get: the window as it is now, logical px.
    const lx::size2i win = surface_->logical_size();
    for (int i = 0; i < object_count_; ++i)
        rects_[static_cast<std::size_t>(i)] = object_geometry(test, f, i, win.width, win.height);
}

void harness::init_objects(const test_spec& spec) {
    rnd_.seed(); // srnd()
    object_count_ = spec.count;
    for (int i = 0; i < spec.count; ++i) {
        lx::ui::quad_style style{};
        style.background = rnd_.next(spec.channel_mask, spec.alpha).to_lx();
        styles_[static_cast<std::size_t>(i)] = lx::ui::pack_quad_style(style);
    }
}

void harness::draw(lx::ui::draw_scope& out, lx::rect2i bounds) const {
    if (out.clip_empty())
        return;
    out.quad(bounds, background_);
    for (int i = 0; i < object_count_; ++i)
        out.quad(rects_[static_cast<std::size_t>(i)], styles_[static_cast<std::size_t>(i)]);
}

} // namespace

} // namespace lumen::perf
