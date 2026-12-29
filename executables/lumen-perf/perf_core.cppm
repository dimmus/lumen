// lumen-perf's pure half: EFL elementary_perf's test table, motion equations, colour
// masking, FPS accounting and command line, with no clock, no window and no output stream of
// its own. The app (lumen.perf.ui, main.cpp) feeds it events and prints what it hands back,
// and tests/test_lumen_perf.cpp feeds it synthetic events through this same code — so the
// test exercises the shipped accounting, never a copy of it. main.cpp's header documents the
// methodology; every counter below is perf.c's, in perf.c's order.
//
// Provenance: EFL at 7e1359b1aa — src/bin/elementary/perf.c (the harness), perf.h (the
// counts), perf_test_01.c … perf_test_06.c (the tests), perf_rnd.c (the colour table).

export module lumen.perf.core;

import std;

import lx.foundation;

export namespace lumen::perf {

// ── the tests ────────────────────────────────────────────────────────────────────────────

/// perf.h's counts.
inline constexpr int k_num_few = 8;
inline constexpr int k_num = 64;
inline constexpr int k_num_many = 1024;
/// The largest test: the capacity of every per-object table.
inline constexpr int k_max_objects = k_num_many;

/// How a test's `tick` moves the centred rectangle by its two offsets (perf_test_XX.c:39, :41).
enum class offset_form : std::uint8_t {
    /// `x += (Evas_Coord)(sin(…) * (w0 / 2.0))`: the offset truncates toward zero, then adds
    /// — perf_test_01.c, 02.c, 03.c.
    truncated_offset,
    /// `x += sin(…) * (w0 / 2.0)`: the offset is added in double and the sum truncates —
    /// perf_test_04.c, 05.c, 06.c. A pixel from the other form on either axis, here and there.
    truncated_sum,
};

/// One row of perf.c's `tests[]`, with what the test's `init` and `tick` do (perf_test_XX.c).
struct test_spec {
    const char* name;          ///< `desc`: the list line and the result line
    int count;                 ///< objects (`NUM_FEW`, `NUM`, `NUM_MANY`)
    std::uint8_t alpha;        ///< 0x80 blends, 0xff is opaque
    std::uint8_t channel_mask; ///< each colour channel is `rnd() & mask`
    double weight;             ///< the weighted average's weight
    offset_form offsets;       ///< how `tick` adds the two offsets
};

inline constexpr test_spec k_tests[]{
    {"Rectangles (Few)", k_num_few, 0x80, 0x7f, 0.2, offset_form::truncated_offset},
    {"Rectangles (Few) - Solid", k_num_few, 0xff, 0xff, 0.4, offset_form::truncated_offset},
    {"Rectangles", k_num, 0x80, 0x7f, 1.0, offset_form::truncated_offset},
    {"Rectangles - Solid", k_num, 0xff, 0xff, 2.0, offset_form::truncated_sum},
    {"Rectangles (Many)", k_num_many, 0x80, 0x7f, 1.0, offset_form::truncated_sum},
    {"Rectangles (Many) - Solid", k_num_many, 0xff, 0xff, 2.0, offset_form::truncated_sum},
};
inline constexpr unsigned k_test_count = std::size(k_tests);

/// perf.c's `run_time` and `spin_up_delay`, and its two fixed delays.
inline constexpr double k_default_run_time = 5.0;
inline constexpr double k_default_spin_up_delay = 2.0;
/// `ecore_timer_add(0.5, next_test_delay)`: the pause between two tests.
inline constexpr double k_between_tests_s = 0.5;
/// `ecore_timer_add(1.0, exit_delay)`: the last average stays on screen this long.
inline constexpr double k_exit_delay_s = 1.0;
/// `evas_object_resize(win, 800, 800)`, logical px.
inline constexpr int k_window_size = 800;
/// The window title (`elm_win_title_set`).
inline constexpr char k_window_title[] = "Elementary Performance Test";

// ── motion ───────────────────────────────────────────────────────────────────────────────

/// perf_test_XX.c's `tick` for object `i` at the test's position `f` (elapsed / run_time), in
/// a window of `win_w` × `win_h` logical px, the offsets as `test`'s own file adds them. Evas
/// coordinates are integers: `w` and `h` truncate toward zero where EFL assigns them to an
/// `Evas_Coord`, and so do `x` and `y` — the offset first or the sum, as `test.offsets` says;
/// the divisions `win_w / 2` and `w / 2` are integer divisions there too.
[[nodiscard]] inline lx::rect2i object_geometry(const test_spec& test, double f, int i, int win_w,
                                                int win_h) {
    constexpr int w0 = 120;
    constexpr int h0 = 120;
    const int w = static_cast<int>(5 + (1.0 + std::cos((f * 30.0) + (i * 10))) * w0 * 2);
    const int h = static_cast<int>(5 + (1.0 + std::sin((f * 40.0) + (i * 19))) * h0 * 2);
    // Each offset is rounded to a double on its own, and the sum below is its own expression:
    // no contraction may move a truncation.
    const double dx = std::sin((f * 50.0) + (i * 13)) * (w0 / 2.0);
    const double dy = std::cos((f * 45.0) + (i * 28)) * (h0 / 2.0);
    int x = (win_w / 2) - (w / 2);
    int y = (win_h / 2) - (h / 2);
    if (test.offsets == offset_form::truncated_offset) {
        x += static_cast<int>(dx);
        y += static_cast<int>(dy);
    } else {
        x = static_cast<int>(x + dx);
        y = static_cast<int>(y + dy);
    }
    return {x, y, w, h};
}

// ── colours ──────────────────────────────────────────────────────────────────────────────

/// `evas_object_color_set`'s four channels, 0 … 255, straight alpha.
struct object_color {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;

    /// As `draw_scope` takes a colour: 0 … 1, sRGB, straight alpha.
    [[nodiscard]] constexpr lx::color to_lx() const {
        return lx::color::rgb(r / 255.f, g / 255.f, b / 255.f, a / 255.f);
    }
};

/// EFL draws its colours from a 65 536-entry table (perf_rnd.c) that `srnd` rewinds, through
/// `rnd() & 0x7f` for the translucent tests and `rnd() & 0xff` for the solid ones. The order
/// C evaluates the three `rnd()` calls in is itself unspecified, so the sequence is not what
/// the tests measure: any deterministic generator rewound per test, masked the same way, is
/// equivalent. A 32-bit xorshift, seeded afresh by `seed`.
struct color_source {
    /// srnd(): every run of a test draws the same colours.
    void seed() { state_ = k_seed; }

    /// One object's colour for a test: `rnd() & mask` per channel, the test's alpha.
    [[nodiscard]] object_color next(std::uint8_t mask, std::uint8_t alpha) {
        object_color c{};
        c.r = static_cast<std::uint8_t>(rnd() & mask);
        c.g = static_cast<std::uint8_t>(rnd() & mask);
        c.b = static_cast<std::uint8_t>(rnd() & mask);
        c.a = alpha;
        return c;
    }

private:
    static constexpr std::uint32_t k_seed = 0x2545'f491u;

    [[nodiscard]] std::uint32_t rnd() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }

    std::uint32_t state_ = k_seed;
};

// ── FPS accounting ───────────────────────────────────────────────────────────────────────

/// One finished test: what perf.c prints on its result line.
struct test_result {
    const test_spec* spec = nullptr;
    /// False: perf.c printed `?? | name` — load, the tick deltas or `run_time` was not
    /// positive, and the test counts in neither sum of the average.
    bool measured = false;
    double fps = 0.0;     ///< `(frames - 2) / (load * run_time)`
    int frames = 0;       ///< `total_frames - 2`: produced and committed buffers after the drop
    double load = 0.0;    ///< Σ production time of the counted frames / the test's wall time
    int ticks = 0;        ///< `anim_tick_total - 2`
    double tick_hz = 0.0; ///< `ticks` / Σ tick deltas
};

/// perf.c's counters — `total_time`, `total_frames`, `time_start`, `anim_tick_total`,
/// `anim_tick_delta_total`, `anim_tick`'s static `pf`, and the run's `tests_fps` and
/// `tests_weights` — as a value type. The caller feeds it perf.c's three events in perf.c's
/// order; nothing here reads a clock. One instance serves a whole run: `total_frames` and
/// `total_time` are reset where perf.c resets them (at a test's end, not its start), which is
/// what makes a test inherit the previous test's trailing frame.
class accounting {
public:
    /// What one animator tick comes back with.
    struct tick {
        /// Elapsed / `run_time`: the test's position, what the objects are placed at.
        double f = 0.0;
        /// `f >= 1.0`: the test is over and `result()` is its line.
        bool ended = false;
    };

    explicit accounting(double run_time = k_default_run_time) : run_time_(run_time) {}

    /// `all_tests` for one test: it runs from `now_s`, its objects placed at f = 0 first.
    void begin(const test_spec& spec, double now_s) {
        spec_ = &spec;
        time_start_ = now_s;
        anim_tick_delta_total_ = 0.0;
        anim_tick_total_ = 0;
    }

    /// `render_post`: a buffer was produced and committed, `production_s` after `render_pre`.
    /// The first two frames after the last reset add nothing to the time.
    void on_frame(double production_s) {
        if (total_frames_ == 2)
            total_time_ = 0.0;
        total_time_ += production_s;
        ++total_frames_;
    }

    /// `anim_tick` at `now_s`: one animator tick of the test in flight. Positions come from
    /// `tick::f`; the frame the caller draws after it is the next `on_frame`.
    [[nodiscard]] tick on_tick(double now_s) {
        double f = now_s - time_start_;
        // The clock restarts on the first tick that finds exactly one frame rendered since the
        // last reset: the test's wall time runs from that frame's presentation, not from begin.
        if (total_frames_ == 1)
            time_start_ = now_s;
        if (anim_tick_total_ == 1) {
            anim_tick_delta_total_ = 0.0;
            pf_ = f;
        } else {
            anim_tick_delta_total_ += f - pf_;
        }
        ++anim_tick_total_;
        pf_ = f;
        f = f / run_time_;
        if (!(f >= 1.0))
            return {f, false};

        const double time_spent = now_s - time_start_;
        const double load = total_time_ / time_spent;
        // Only one frame? Eek. Just assume we got two.
        if (total_frames_ < 2)
            total_frames_ = 2;
        if (anim_tick_total_ < 2)
            anim_tick_total_ = 2;
        result_ = test_result{.spec = spec_};
        if (load <= 0.0 || anim_tick_delta_total_ <= 0.0 || run_time_ <= 0.0) {
            // `?? | name`
        } else {
            const double fps = static_cast<double>(total_frames_ - 2) / (load * run_time_);
            result_.measured = true;
            result_.fps = fps;
            result_.frames = total_frames_ - 2;
            result_.load = load;
            result_.ticks = anim_tick_total_ - 2;
            result_.tick_hz = static_cast<double>(anim_tick_total_ - 2) / anim_tick_delta_total_;
            tests_fps_ += fps * spec_->weight;
            tests_weights_ += spec_->weight;
        }
        total_frames_ = 0;
        total_time_ = 0.0;
        return {f, true};
    }

    /// The test the last `on_tick` ended.
    [[nodiscard]] const test_result& result() const { return result_; }

    /// `Average weighted FPS`: Σ(FPS_i × weight_i) / Σ(weight_i) over the measured tests.
    [[nodiscard]] double weighted_average() const { return tests_fps_ / tests_weights_; }

    /// Σ(tick deltas) of the last ended test, the denominator of its tick rate.
    [[nodiscard]] double tick_delta_total() const { return anim_tick_delta_total_; }

private:
    double run_time_;
    const test_spec* spec_ = nullptr;
    double total_time_ = 0.0;
    int total_frames_ = 0;
    double time_start_ = 0.0;
    double anim_tick_delta_total_ = 0.0;
    int anim_tick_total_ = 0;
    /// perf.c's file-static `pf`: the last tick's elapsed time, across tests.
    double pf_ = 0.0;
    double tests_fps_ = 0.0;
    double tests_weights_ = 0.0;
    test_result result_{};
};

// ── stdout ────────────────────────────────────────────────────────────────────────────────

/// Text built in fixed storage with `std::format_to_n`: no allocation on the path that prints.
template <std::size_t k_capacity>
struct text {
    std::array<char, k_capacity> chars{};
    std::size_t size = 0;

    [[nodiscard]] std::string_view view() const { return {chars.data(), size}; }
    [[nodiscard]] bool empty() const { return size == 0; }

    void append(std::string_view s) {
        const std::size_t n = std::min(s.size(), chars.size() - size);
        s.copy(chars.data() + size, n);
        size += n;
    }

    template <class... Args>
    void append(std::format_string<Args...> fmt, Args&&... args) {
        const auto out = std::format_to_n(chars.begin() + static_cast<std::ptrdiff_t>(size),
                                          static_cast<std::ptrdiff_t>(chars.size() - size), fmt,
                                          std::forward<Args>(args)...);
        size = std::min(size + static_cast<std::size_t>(out.size), chars.size());
    }
};

/// One line of the result: long enough for the longest result line.
using line = text<160>;

/// The 80-dash rule that opens the header and closes the run.
inline constexpr std::string_view k_separator =
    "--------------------------------------------------------------------------------\n";

/// `Performance Test Engine: %s`.
[[nodiscard]] inline line header_line(std::string_view engine) {
    line l{};
    l.append("Performance Test Engine: {}\n", engine);
    return l;
}

/// `  %3i | %s`: row `index` of `-l`.
[[nodiscard]] inline line list_line(unsigned index) {
    line l{};
    l.append("  {:3} | {}\n", index, k_tests[index].name);
    return l;
}

/// The result line of a finished test: `%1.2f (fr=%i load=%1.5f tick=%i@%1.2fHz) | %1.2f %s`,
/// or `?? | %s` for one that could not be measured.
[[nodiscard]] inline line result_line(const test_result& r) {
    line l{};
    if (!r.measured) {
        l.append("?? | {}\n", r.spec->name);
        return l;
    }
    l.append("{:.2f} (fr={} load={:.5f} tick={}@{:.2f}Hz) | {:.2f} {}\n", r.fps, r.frames, r.load,
             r.ticks, r.tick_hz, r.spec->weight, r.spec->name);
    return l;
}

/// `Average weighted FPS: %1.2f`.
[[nodiscard]] inline line average_line(double fps) {
    line l{};
    l.append("Average weighted FPS: {:.2f}\n", fps);
    return l;
}

// ── the command line ─────────────────────────────────────────────────────────────────────

/// What perf.c's argument loop leaves behind.
struct options {
    /// Seconds per test (`-r`).
    double run_time = k_default_run_time;
    /// The CPU spin before the first test (`-d`).
    double spin_up_delay = k_default_spin_up_delay;
    /// The tests to run, 1-based, in the order asked — as many as `-t` named, as perf.c's
    /// `tests_to_do` grows too; all six in order when `-t` named none.
    std::vector<unsigned> tests_to_do{};
};

enum class cli_action : std::uint8_t {
    /// Run the selected tests.
    run,
    /// `-h`, `-help`, `--help`: the usage text.
    help,
    /// `-l`: the test list.
    list,
    /// A `-t N` outside 1 … 6 (undefined in perf.c, which indexes `tests[N - 1]` unchecked).
    bad_test,
};

struct cli_result {
    cli_action action = cli_action::run;
    /// `help` and `list`: perf.c's `elm_main` returns 1. `bad_test`: 2, Lumen's own refusal.
    int exit_code = 0;
    /// The usage text or the list, for stdout.
    text<512> out{};
    /// What was wrong with the refused `-t`, for stderr.
    std::string_view error{};
    /// The run's options (`action == cli_action::run`).
    options opts{};
};

/// perf.c's argument loop: `-h` / `-help` / `--help` and `-l` are acted on at once, in
/// argument order; `-t N` repeats; `-r` and `-d` take a number (C `strtod`, as EFL's
/// `eina_convert_strtod_c`); anything else is ignored, as there. Without `-t`, all six tests
/// run in order.
[[nodiscard]] inline cli_result parse_args(int argc, char* argv[]) {
    cli_result r{};
    options& o = r.opts;
    const auto value = [&](int& i) -> const char* {
        if (i >= argc - 1)
            return nullptr;
        return argv[++i];
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view a{argv[i]};
        if (a == "--help" || a == "-help" || a == "-h") {
            r.action = cli_action::help;
            r.exit_code = 1;
            r.out.append("Usage:\n"
                         "  -h              : This help\n"
                         "  -l              : List all tests\n"
                         "  -t N            : Run test number N\n"
                         "  -r N            : Run each test for N seconds\n"
                         "  -d N            : Initial spin-up delay\n"
                         "\n");
            return r;
        }
        if (a == "-l") {
            r.action = cli_action::list;
            r.exit_code = 1;
            for (unsigned j = 0; j < k_test_count; ++j)
                r.out.append(list_line(j).view());
            return r;
        }
        if (a == "-t") {
            if (const char* v = value(i)) {
                const long n = std::atoi(v);
                if (n < 1 || n > static_cast<long>(k_test_count)) {
                    r.action = cli_action::bad_test;
                    r.exit_code = 2;
                    r.error = "-t takes a test number from 1 to 6";
                    return r;
                }
                o.tests_to_do.push_back(static_cast<unsigned>(n));
            }
        } else if (a == "-r") {
            if (const char* v = value(i))
                o.run_time = std::strtod(v, nullptr);
        } else if (a == "-d") {
            if (const char* v = value(i))
                o.spin_up_delay = std::strtod(v, nullptr);
        }
    }
    if (o.tests_to_do.empty())
        for (unsigned j = 1; j <= k_test_count; ++j)
            o.tests_to_do.push_back(j);
    return r;
}

} // namespace lumen::perf
