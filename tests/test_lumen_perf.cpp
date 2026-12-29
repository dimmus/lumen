// lumen-perf's pure half (lumen.perf.core) against EFL's elementary_perf at 7e1359b1aa: the six
// tests, the motion equations, the FPS accounting, the stdout lines and the argument loop.
//
// The golden numbers below were not derived from the functions under test: they are the output
// of the VERBATIM bodies of perf.c (anim_tick, render_post, all_tests) and of every
// perf_test_01.c … perf_test_06.c (tick), compiled as C with a settable clock and run on the
// very event sequences the tests replay here. A change to the port that drifts from EFL fails
// against EFL's own arithmetic.

#include "lumen_test.hpp"

import lx.foundation;
import lx.ui.host;
import lumen.perf.core;
import lumen.perf.ui;

namespace {

using lumen::perf::accounting;
using lumen::perf::cli_action;
using lumen::perf::k_test_count;
using lumen::perf::k_tests;
using lumen::perf::object_geometry;
using lumen::perf::test_result;

constexpr double k_default_run_time = lumen::perf::k_default_run_time;

// Within a few ulps: the same IEEE operations in the same order as the C oracle.
bool near(double got, double want) {
    return std::fabs(got - want) <= 1e-12 * std::max({1.0, std::fabs(got), std::fabs(want)});
}

bool same(lx::rect2i r, int x, int y, int w, int h) {
    return r.x == x && r.y == y && r.width == w && r.height == h;
}

// The oracle's run of one finished test, replayed for a `test_result`.
struct oracle_result {
    double fps;
    int frames;
    double load;
    int ticks;
    double tick_delta_total; // Σ(tick deltas), the tick rate's denominator
    double tick_hz;
};

void check_result(const test_result& got, const oracle_result& want) {
    LUMEN_CHECK(got.measured);
    LUMEN_CHECK(near(got.fps, want.fps));
    LUMEN_CHECK(got.frames == want.frames);
    LUMEN_CHECK(near(got.load, want.load));
    LUMEN_CHECK(got.ticks == want.ticks);
    LUMEN_CHECK(near(got.tick_hz, want.tick_hz));
}

lumen::perf::cli_result parse(std::span<const std::string_view> args) {
    std::vector<std::string> owned;
    std::vector<char*> argv;
    for (const std::string_view a : args)
        owned.emplace_back(a);
    for (std::string& s : owned)
        argv.push_back(s.data());
    argv.push_back(nullptr);
    return lumen::perf::parse_args(static_cast<int>(owned.size()), argv.data());
}

lumen::perf::cli_result parse(std::initializer_list<std::string_view> args) {
    return parse(std::span<const std::string_view>{args.begin(), args.size()});
}

const std::string_view k_usage = "Usage:\n"
                                 "  -h              : This help\n"
                                 "  -l              : List all tests\n"
                                 "  -t N            : Run test number N\n"
                                 "  -r N            : Run each test for N seconds\n"
                                 "  -d N            : Initial spin-up delay\n"
                                 "\n";

const std::string_view k_list = "    0 | Rectangles (Few)\n"
                                "    1 | Rectangles (Few) - Solid\n"
                                "    2 | Rectangles\n"
                                "    3 | Rectangles - Solid\n"
                                "    4 | Rectangles (Many)\n"
                                "    5 | Rectangles (Many) - Solid\n";

// perf.c's rule: 80 dashes and a newline.
constexpr char k_dashes[] =
    "--------------------------------------------------------------------------------\n";
constexpr std::string_view k_rule{k_dashes};

} // namespace

// ── the six tests ────────────────────────────────────────────────────────────────────────

LUMEN_TEST(perf_table_is_efl_six_tests) {
    LUMEN_CHECK(k_test_count == 6);
    const char* const names[] = {"Rectangles (Few)",  "Rectangles (Few) - Solid",
                                 "Rectangles",        "Rectangles - Solid",
                                 "Rectangles (Many)", "Rectangles (Many) - Solid"};
    const int counts[] = {8, 8, 64, 64, 1024, 1024};
    const int alphas[] = {0x80, 0xff, 0x80, 0xff, 0x80, 0xff};
    const double weights[] = {0.2, 0.4, 1.0, 2.0, 1.0, 2.0};
    for (unsigned i = 0; i < k_test_count; ++i) {
        const lumen::perf::test_spec& t = k_tests[i];
        LUMEN_CHECK(std::string_view{t.name} == names[i]);
        LUMEN_CHECK(t.count == counts[i]);
        LUMEN_CHECK(t.alpha == alphas[i]);
        // rnd() & 0x7f for the translucent tests, rnd() & 0xff for the solid ones.
        LUMEN_CHECK(t.channel_mask == (alphas[i] == 0x80 ? 0x7f : 0xff));
        LUMEN_CHECK(t.weight == weights[i]);
        // perf_test_01–03.c cast the offset to Evas_Coord; 04–06 add it in double.
        LUMEN_CHECK(t.offsets == (i < 3 ? lumen::perf::offset_form::truncated_offset
                                        : lumen::perf::offset_form::truncated_sum));
    }
    LUMEN_CHECK(lumen::perf::k_num_few == 8);
    LUMEN_CHECK(lumen::perf::k_num == 64);
    LUMEN_CHECK(lumen::perf::k_num_many == 1024);
    LUMEN_CHECK(lumen::perf::k_max_objects == 1024);
    LUMEN_CHECK(k_default_run_time == 5.0);
    LUMEN_CHECK(lumen::perf::k_default_spin_up_delay == 2.0);
    LUMEN_CHECK(lumen::perf::k_between_tests_s == 0.5);
    LUMEN_CHECK(lumen::perf::k_exit_delay_s == 1.0);
    LUMEN_CHECK(lumen::perf::k_window_size == 800);
    LUMEN_CHECK(std::string_view{lumen::perf::k_window_title} == "Elementary Performance Test");
}

// ── motion ───────────────────────────────────────────────────────────────────────────────

LUMEN_TEST(perf_geometry_is_perf_test_tick_verbatim) {
    // The six files' ticks, each compiled as C (cc -O0 -std=c11, Evas_Coord an int): f ∈ {0.0,
    // 0.5, 1.0}, i ∈ {0, 3, 7, 63, 1023}, 800 × 800. Files 01–03 add the truncated offset and
    // 04–06 the offset itself, so where the two differ each has its own number here; a file is
    // asked only for the objects it has (8 / 8 / 64 / 64 / 1024 / 1024).
    struct golden {
        double f;
        int i;
        int x, y, w, h;
    };
    // perf_test_01.c … 03.c: i = 63 is 03's alone, and none of the three has 1024 objects.
    const golden offset_first[]{
        {0.0, 0, 158, 338, 485, 245},  {0.0, 3, 316, 186, 282, 349}, {0.0, 7, 208, 194, 396, 453},
        {0.0, 63, 340, 284, 218, 232}, {0.5, 0, 362, 116, 62, 464},  {0.5, 3, 270, 215, 371, 484},
        {0.5, 7, 410, 190, 8, 438},    {0.5, 63, 398, 361, 110, 20}, {1.0, 0, 244, 220, 282, 423},
        {1.0, 3, 443, 174, 16, 336},   {1.0, 7, 196, 266, 451, 194}, {1.0, 63, 218, 413, 476, 74},
    };
    // perf_test_04.c … 06.c: i = 1023 is 05's and 06's.
    const golden sum_first[]{
        {0.0, 0, 158, 338, 485, 245},    {0.0, 3, 316, 185, 282, 349},
        {0.0, 7, 208, 194, 396, 453},    {0.0, 63, 340, 283, 218, 232},
        {0.0, 1023, 175, 304, 379, 253}, {0.5, 0, 361, 115, 62, 464},
        {0.5, 3, 270, 215, 371, 484},    {0.5, 7, 410, 190, 8, 438},
        {0.5, 63, 398, 360, 110, 20},    {0.5, 1023, 364, 334, 13, 29},
        {1.0, 0, 243, 220, 282, 423},    {1.0, 3, 443, 173, 16, 336},
        {1.0, 7, 196, 265, 451, 194},    {1.0, 63, 218, 413, 476, 74},
        {1.0, 1023, 148, 429, 461, 60},
    };
    const std::span<const golden> files[]{offset_first, offset_first, offset_first,
                                          sum_first,    sum_first,    sum_first};
    for (unsigned t = 0; t < k_test_count; ++t) {
        for (const golden& c : files[t]) {
            if (c.i >= k_tests[t].count)
                continue;
            const lx::rect2i got = object_geometry(k_tests[t], c.f, c.i, 800, 800);
            LUMEN_CHECK(same(got, c.x, c.y, c.w, c.h));
        }
    }
    // A non-square window: the width and the height are used, each for its axis — and the two
    // forms differ here too (perf_test_03.c, then perf_test_05.c).
    LUMEN_CHECK(same(object_geometry(k_tests[2], 0.5, 63, 1000, 600), 498, 261, 110, 20));
    LUMEN_CHECK(same(object_geometry(k_tests[4], 0.5, 63, 1000, 600), 498, 260, 110, 20));
}

LUMEN_TEST(perf_geometry_keeps_the_envelope_for_every_object) {
    // w = 5 + (1 + cos)·240 ∈ [5, 485] and likewise h; the centre wanders ±60 px (w0 / 2) about
    // the window's, so an 800 × 800 window holds every object at every f — under either offset
    // form: the 1024-test's, and as many objects as a file of the other form has (64).
    for (const double f : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
        for (const lumen::perf::test_spec* test : {&k_tests[2], &k_tests[4]}) {
            for (int i = 0; i < test->count; ++i) {
                const lx::rect2i r = object_geometry(*test, f, i, 800, 800);
                LUMEN_CHECK(r.width >= 5 && r.width <= 485);
                LUMEN_CHECK(r.height >= 5 && r.height <= 485);
                LUMEN_CHECK(r.x >= 400 - r.width / 2 - 60 && r.x <= 400 - r.width / 2 + 60);
                LUMEN_CHECK(r.y >= 400 - r.height / 2 - 60 && r.y <= 400 - r.height / 2 + 60);
                LUMEN_CHECK(r.x >= 0 && r.y >= 0 && r.x + r.width <= 800 && r.y + r.height <= 800);
            }
        }
    }
}

LUMEN_TEST(perf_colours_follow_the_efl_mask_and_alpha) {
    lumen::perf::color_source rnd{};
    lumen::perf::object_color first{};
    bool varies = false;
    for (int i = 0; i < lumen::perf::k_num_many; ++i) {
        const lumen::perf::object_color t = rnd.next(0x7f, 0x80);
        const lumen::perf::object_color s = rnd.next(0xff, 0xff);
        // rnd() & 0x7f, alpha 0x80: the blending tests.
        LUMEN_CHECK(t.r <= 0x7f && t.g <= 0x7f && t.b <= 0x7f && t.a == 0x80);
        // rnd() & 0xff, alpha 0xff: the solid tests.
        LUMEN_CHECK(s.a == 0xff);
        if (i == 0)
            first = t;
        else if (t.r != first.r || t.g != first.g || t.b != first.b)
            varies = true;
    }
    LUMEN_CHECK(varies);

    // srnd(): a rewound source draws the test's first colour again, every time.
    rnd.seed();
    const lumen::perf::object_color first_solid = rnd.next(0x7f, 0x80);
    for (int i = 0; i < lumen::perf::k_num_few; ++i) {
        rnd.seed();
        const lumen::perf::object_color again = rnd.next(0x7f, 0x80);
        LUMEN_CHECK(again.r == first_solid.r && again.g == first_solid.g &&
                    again.b == first_solid.b && again.a == first_solid.a);
    }
    // 128, 128, 128, 255 is the background's gray, straight alpha, as float channels.
    constexpr lumen::perf::object_color gray{128, 128, 128, 255};
    constexpr lx::color c = gray.to_lx();
    LUMEN_CHECK(c.r == 128.f / 255.f && c.g == 128.f / 255.f && c.b == 128.f / 255.f);
    LUMEN_CHECK(c.a == 1.f);
}

// ── FPS accounting ───────────────────────────────────────────────────────────────────────

// The oracle's first scenario: test 0, run_time 5 s. A frame at f = 0 is drawn before the first
// tick (all_tests' pre-tick), then tick and frame alternate:
//
//   begin 10.000 · frame 0.010 · tick 10.010 · frame 0.020 · tick 10.030 · frame 0.030
//   · tick 10.040 · frame 0.040 · tick 10.050 · frame 0.050 · tick 15.010 (f = 1.0, the end)
//
// perf.c: 25.00 (fr=3 load=0.02400 tick=3@0.60Hz) | 0.20 Rectangles (Few)
LUMEN_TEST(perf_accounting_first_test_drops_two_frames_and_two_ticks) {
    accounting acc{k_default_run_time};
    acc.begin(k_tests[0], 10.000);
    acc.on_frame(0.010);
    LUMEN_CHECK(!acc.on_tick(10.010).ended);
    acc.on_frame(0.020);
    LUMEN_CHECK(!acc.on_tick(10.030).ended);
    acc.on_frame(0.030);
    LUMEN_CHECK(!acc.on_tick(10.040).ended);
    acc.on_frame(0.040);
    LUMEN_CHECK(!acc.on_tick(10.050).ended);
    acc.on_frame(0.050);
    LUMEN_CHECK(acc.on_tick(15.010).ended);

    // Five frames came, three count: the first two after begin are the spin-up guard.
    // load = (0.030 + 0.040 + 0.050) / 5.000 — the two dropped frames' time is gone too.
    // FPS = 3 / (0.024 × 5). The clock restarted on the tick that found one frame rendered
    // (10.010), so the wall time is 15.010 − 10.010, and Σ(tick deltas) runs from the second
    // tick to the last: 5.000 − 0.020.
    check_result(acc.result(), {25.0, 3, 0.024, 3, 4.980, 3.0 / 4.980});
    LUMEN_CHECK(acc.tick_delta_total() == 4.980);
    LUMEN_CHECK(near(acc.weighted_average(), 25.0));
    LUMEN_CHECK(acc.result().spec == &k_tests[0]);

    // The line, as perf.c prints it.
    LUMEN_CHECK(lumen::perf::result_line(acc.result()).view() ==
                "25.00 (fr=3 load=0.02400 tick=3@0.60Hz) | 0.20 Rectangles (Few)\n");
    LUMEN_CHECK(lumen::perf::average_line(acc.weighted_average()).view() ==
                "Average weighted FPS: 25.00\n");
}

// The oracle's second scenario, on the same counters. The frame that cleared test 0's objects
// away came after its reset, so test 1 inherits it as its first frame:
//
//   frame 0.015 (trailing) · begin 15.020 · tick 15.030 · frame 0.025 · tick 15.040 · frame 0.050
//   · tick 15.050 · frame 0.075 · tick 20.030 (f = 1.0, the end)
//
// perf.c: 16.00 (fr=2 load=0.02500 tick=2@0.40Hz) | 0.40 Rectangles (Few) - Solid
//         Average weighted FPS: 19.00   (= (25 × 0.2 + 16 × 0.4) / (0.2 + 0.4))
LUMEN_TEST(perf_accounting_next_test_inherits_the_trailing_frame_and_averages) {
    accounting acc{k_default_run_time};
    acc.begin(k_tests[0], 10.000);
    acc.on_frame(0.010);
    (void)acc.on_tick(10.010);
    acc.on_frame(0.020);
    (void)acc.on_tick(10.030);
    acc.on_frame(0.030);
    (void)acc.on_tick(10.040);
    acc.on_frame(0.040);
    (void)acc.on_tick(10.050);
    acc.on_frame(0.050);
    LUMEN_CHECK(acc.on_tick(15.010).ended);

    acc.on_frame(0.015);
    acc.begin(k_tests[1], 15.020);
    LUMEN_CHECK(!acc.on_tick(15.030).ended);
    acc.on_frame(0.025);
    LUMEN_CHECK(!acc.on_tick(15.040).ended);
    acc.on_frame(0.050);
    LUMEN_CHECK(!acc.on_tick(15.050).ended);
    acc.on_frame(0.075);
    LUMEN_CHECK(acc.on_tick(20.030).ended);

    // Four frames since the reset (the trailing one included), two count:
    // load = (0.050 + 0.075) / 5.000, FPS = 2 / (0.025 × 5); Σ(tick deltas) = 4.990 here —
    // the clock restarted on this test's first tick, which found that one frame.
    check_result(acc.result(), {16.0, 2, 0.025, 2, 4.990, 2.0 / 4.990});
    LUMEN_CHECK(near(acc.tick_delta_total(), 4.990));
    LUMEN_CHECK(acc.result().spec == &k_tests[1]);
    LUMEN_CHECK(near(acc.weighted_average(), 19.0));
    LUMEN_CHECK(lumen::perf::result_line(acc.result()).view() ==
                "16.00 (fr=2 load=0.02500 tick=2@0.40Hz) | 0.40 Rectangles (Few) - Solid\n");
    LUMEN_CHECK(lumen::perf::average_line(acc.weighted_average()).view() ==
                "Average weighted FPS: 19.00\n");
}

// The oracle's third scenario, and the two other ways perf.c prints `??`.
LUMEN_TEST(perf_accounting_unmeasurable_tests_print_question_marks) {
    accounting acc{k_default_run_time};
    // No frame at all: load = 0.
    acc.begin(k_tests[2], 21.030);
    LUMEN_CHECK(acc.on_tick(26.030).ended);
    LUMEN_CHECK(!acc.result().measured);
    LUMEN_CHECK(acc.result().spec == &k_tests[2]);
    LUMEN_CHECK(lumen::perf::result_line(acc.result()).view() == "?? | Rectangles\n");
    // Neither sum of the average moved: it is perf.c's 0 / 0.
    LUMEN_CHECK(acc.weighted_average() != acc.weighted_average());

    // run_time <= 0 (-r 0): frames and deltas are fine, the rate is not defined.
    accounting zero{0.0};
    zero.begin(k_tests[0], 10.000);
    for (int i = 0; i < 3; ++i)
        zero.on_frame(0.010);
    LUMEN_CHECK(zero.on_tick(10.010).ended);
    LUMEN_CHECK(!zero.result().measured);
    LUMEN_CHECK(lumen::perf::result_line(zero.result()).view() == "?? | Rectangles (Few)\n");

    // Σ(tick deltas) <= 0: perf.c's `pf` is a file static, so a test that ends on its first
    // tick sums that tick's elapsed time minus the previous test's last. A first test whose
    // single tick leaves pf = 15, then one that ends 1 ms in with frames behind it: load is
    // 10, the deltas −14.999.
    accounting one{0.001};
    one.begin(k_tests[3], 100.000);
    LUMEN_CHECK(one.on_tick(115.000).ended);
    LUMEN_CHECK(!one.result().measured);
    one.begin(k_tests[3], 200.000);
    for (int i = 0; i < 3; ++i)
        one.on_frame(0.010);
    LUMEN_CHECK(one.on_tick(200.001).ended);
    LUMEN_CHECK(near(one.tick_delta_total(), 0.001 - 15.000));
    LUMEN_CHECK(!one.result().measured);
    LUMEN_CHECK(lumen::perf::result_line(one.result()).view() == "?? | Rectangles - Solid\n");
}

// A steady run, the shape the real app produces: the frame at f = 0, then a frame after every
// tick, 60 ticks a second, 2 ms of production each. The oracle's numbers for this sequence
// (302 ticks; the 301st lands a few ulps short of f = 1):
//
//   perf.c: 501.67 (fr=300 load=0.11960 tick=300@60.00Hz) | 1.00 Rectangles (Many)
//
// The rate is frames per second of busy frame production: 300 over 0.598 s, whatever the
// pacing — 501.67 rather than 500 because the last tick's wall time has no frame after it.
LUMEN_TEST(perf_accounting_steady_run_is_frames_per_busy_second) {
    accounting acc{k_default_run_time};
    acc.begin(k_tests[4], 0.0);
    double now = 0.0;
    constexpr double k_frame_s = 1.0 / 60.0;
    constexpr double k_production_s = 0.002;
    acc.on_frame(k_production_s); // the frame drawn at f = 0, before the first tick
    bool ended = false;
    while (!ended) {
        now += k_frame_s;
        ended = acc.on_tick(now).ended;
        acc.on_frame(k_production_s);
    }
    check_result(acc.result(), {501.66666666666504, 300, 0.11960132890365487, 300, 5.0, 60.0});
    LUMEN_CHECK(acc.result().spec == &k_tests[4]);
    LUMEN_CHECK(near(acc.weighted_average(), acc.result().fps)); // one test: the average is its FPS
    LUMEN_CHECK(lumen::perf::result_line(acc.result()).view() ==
                "501.67 (fr=300 load=0.11960 tick=300@60.00Hz) | 1.00 Rectangles (Many)\n");
}

// ── stdout ───────────────────────────────────────────────────────────────────────────────

LUMEN_TEST(perf_lines_are_perf_c_s) {
    LUMEN_CHECK(lumen::perf::k_separator == k_rule);
    LUMEN_CHECK(lumen::perf::k_separator.ends_with('\n'));
    LUMEN_CHECK(lumen::perf::header_line("lumen vulkan").view() ==
                "Performance Test Engine: lumen vulkan\n");
    std::string list;
    for (unsigned j = 0; j < k_test_count; ++j)
        list += lumen::perf::list_line(j).view();
    LUMEN_CHECK(list == k_list);

    // The other weights, as `%1.2f` prints them, and every field at its printf width.
    test_result r{};
    r.spec = &k_tests[5];
    r.measured = true;
    r.fps = 1234.567;
    r.frames = 1023;
    r.load = 0.5;
    r.ticks = 1021;
    r.tick_hz = 59.996;
    LUMEN_CHECK(lumen::perf::result_line(r).view() ==
                "1234.57 (fr=1023 load=0.50000 tick=1021@60.00Hz) | 2.00 Rectangles (Many) - "
                "Solid\n");
    r.spec = &k_tests[2];
    LUMEN_CHECK(lumen::perf::result_line(r).view() ==
                "1234.57 (fr=1023 load=0.50000 tick=1021@60.00Hz) | 1.00 Rectangles\n");

    // A line is bounded: a text that does not fit is cut, never overflowed.
    lumen::perf::line l{};
    for (int i = 0; i < 100; ++i)
        l.append("0123456789");
    LUMEN_CHECK(l.size == l.chars.size());
    LUMEN_CHECK(l.view().size() == l.chars.size());
}

// ── the argument loop ────────────────────────────────────────────────────────────────────

LUMEN_TEST(perf_cli_help_and_list_exit_one_with_perf_c_s_text) {
    for (const std::string_view flag : {"-h", "-help", "--help"}) {
        const lumen::perf::cli_result r = parse({"lumen-perf", flag});
        LUMEN_CHECK(r.action == cli_action::help);
        LUMEN_CHECK(r.exit_code == 1);
        LUMEN_CHECK(r.out.view() == k_usage);
    }
    // -h behind other arguments still wins, in argument order.
    const lumen::perf::cli_result late = parse({"lumen-perf", "-r", "3", "-l"});
    LUMEN_CHECK(late.action == cli_action::list);
    LUMEN_CHECK(late.exit_code == 1);
    LUMEN_CHECK(late.out.view() == k_list);
}

LUMEN_TEST(perf_cli_defaults_run_all_six_for_five_seconds_after_two) {
    const lumen::perf::cli_result r = parse({"lumen-perf"});
    LUMEN_CHECK(r.action == cli_action::run);
    LUMEN_CHECK(r.exit_code == 0);
    LUMEN_CHECK(r.out.empty());
    LUMEN_CHECK(r.opts.run_time == 5.0);
    LUMEN_CHECK(r.opts.spin_up_delay == 2.0);
    LUMEN_CHECK(r.opts.tests_to_do.size() == k_test_count);
    for (unsigned j = 0; j < k_test_count; ++j)
        LUMEN_CHECK(r.opts.tests_to_do[j] == j + 1);
}

LUMEN_TEST(perf_cli_selects_tests_in_the_order_asked) {
    const lumen::perf::cli_result r =
        parse({"lumen-perf", "-t", "3", "-t", "1", "-r", "3", "-d", "0.5"});
    LUMEN_CHECK(r.action == cli_action::run);
    LUMEN_CHECK(r.opts.tests_to_do.size() == 2);
    LUMEN_CHECK(r.opts.tests_to_do[0] == 3);
    LUMEN_CHECK(r.opts.tests_to_do[1] == 1);
    LUMEN_CHECK(r.opts.run_time == 3.0);
    LUMEN_CHECK(r.opts.spin_up_delay == 0.5);

    // What perf.c ignores, it ignores: unknown arguments, and an `-r` with no argument left
    // to take. A flag's value is whatever follows it, so -t 2abc is test 2 (atoi's answer)
    // and -t -r is no test at all (atoi's 0) — refused here where perf.c runs off its table.
    const lumen::perf::cli_result odd = parse({"lumen-perf", "--verbose", "-t", "2abc", "-r"});
    LUMEN_CHECK(odd.action == cli_action::run);
    LUMEN_CHECK(odd.opts.tests_to_do.size() == 1);
    LUMEN_CHECK(odd.opts.tests_to_do[0] == 2);
    LUMEN_CHECK(odd.opts.run_time == 5.0); // -r last: no value, untouched
    LUMEN_CHECK(parse({"lumen-perf", "-t", "-r"}).action == cli_action::bad_test);
    // -r takes strtod's answer, 0.0 for text, as eina_convert_strtod_c does.
    LUMEN_CHECK(parse({"lumen-perf", "-r", "abc"}).opts.run_time == 0.0);

    // As many as `-t` names, as perf.c's `tests_to_do` grows: the six, three times over, run
    // eighteen — no cap to refuse a seventeenth.
    constexpr std::string_view one_to_six[]{"1", "2", "3", "4", "5", "6"};
    std::vector<std::string_view> repeated{"lumen-perf"};
    for (int round = 0; round < 3; ++round)
        for (const std::string_view n : one_to_six) {
            repeated.push_back("-t");
            repeated.push_back(n);
        }
    const lumen::perf::cli_result again = parse(repeated);
    LUMEN_CHECK(again.action == cli_action::run);
    LUMEN_CHECK(again.exit_code == 0);
    LUMEN_CHECK(again.opts.tests_to_do.size() == 18);
    for (std::size_t k = 0; k < again.opts.tests_to_do.size(); ++k)
        LUMEN_CHECK(again.opts.tests_to_do[k] == k % 6 + 1);
}

LUMEN_TEST(perf_cli_refuses_a_test_number_perf_c_indexes_past_its_table) {
    for (const std::string_view bad : {"0", "7", "-1", "abc"}) {
        const lumen::perf::cli_result r = parse({"lumen-perf", "-t", bad});
        LUMEN_CHECK(r.action == cli_action::bad_test);
        LUMEN_CHECK(r.exit_code == 2);
        LUMEN_CHECK(!r.error.empty());
    }
    // The last test is the sixth.
    const lumen::perf::cli_result last = parse({"lumen-perf", "-t", "6"});
    LUMEN_CHECK(last.action == cli_action::run);
    LUMEN_CHECK(last.opts.tests_to_do.size() == 1 && last.opts.tests_to_do[0] == 6);
}

// ── the window side: the frame ring ──────────────────────────────────────────────────────

// The harness reads each frame's production time through lumen.perf.ui's frame_record_index.
// The ring here is lx.ui.host's (surface_impl.cc): every committed frame writes its record
// into `ring[frame % capacity]`, and `frame_at(i)` reads the newest `min(frames, capacity)` of
// them oldest first — the lockstep the pairing is made for.
LUMEN_TEST(perf_ui_pairs_the_frame_count_with_the_frame_ring) {
    using lumen::perf::frame_record_index;
    // A tick that has seen `seen` frames finds `committed` of them: the frames whose records
    // it reads, oldest first, through the shipped arithmetic.
    const auto drained = [](unsigned capacity, std::uint64_t seen, std::uint64_t committed) {
        std::vector<unsigned> ring(capacity);
        for (std::uint64_t frame = 0; frame < committed; ++frame)
            ring[frame % capacity] = static_cast<unsigned>(frame);
        const unsigned kept = static_cast<unsigned>(std::min(committed, std::uint64_t{capacity}));
        std::vector<unsigned> found;
        for (std::uint64_t frame = seen; frame < committed; ++frame)
            if (const auto slot = frame_record_index(committed, frame, kept, capacity))
                found.push_back(ring[(*slot + committed - kept) % capacity]);
        return found;
    };
    // Steady state: a tick two frames behind reads both, the older first; the first tick of
    // all, five frames back; nothing new, nothing read.
    LUMEN_CHECK(drained(256, 998, 1000) == std::vector<unsigned>({998, 999}));
    LUMEN_CHECK(drained(256, 0, 5) == std::vector<unsigned>({0, 1, 2, 3, 4}));
    LUMEN_CHECK(drained(256, 300, 300).empty());
    // A tick that comes late finds the newest `capacity` records; the frames before them are
    // gone, and count with no time.
    std::vector<unsigned> newest;
    for (unsigned frame = 600 - 256; frame < 600; ++frame)
        newest.push_back(frame);
    LUMEN_CHECK(drained(256, 0, 600) == newest);
    LUMEN_CHECK(drained(8, 3, 11) == std::vector<unsigned>({3, 4, 5, 6, 7, 8, 9, 10}));
    LUMEN_CHECK(drained(8, 3, 20) == std::vector<unsigned>({12, 13, 14, 15, 16, 17, 18, 19}));

    // No record to read: a ring that is not kept, a frame the ring wrapped past, a frame never
    // committed — and a ring out of step with the count, whatever it holds.
    const std::optional<unsigned> none{};
    LUMEN_CHECK(frame_record_index(5, 0, 0, 256) == none);
    LUMEN_CHECK(frame_record_index(600, 0, 256, 256) == none);
    LUMEN_CHECK(frame_record_index(5, 5, 5, 256) == none);
    LUMEN_CHECK(frame_record_index(300, 299, 200, 256) == none);
    LUMEN_CHECK(frame_record_index(100, 99, 256, 256) == none);
    LUMEN_CHECK(frame_record_index(256, 0, 256, 8) == none);
    // The ring the harness pairs is lx.ui.host's own size.
    LUMEN_CHECK(lx::ui::host::k_frame_ring == 256);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
