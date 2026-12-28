// lumen-perf — EFL's elementary_perf on Lumen's own UI stack: a Wayland client on lx.app and
// lx.ui.host whose six animated-rectangle workloads, their motion, their pacing and their FPS
// accounting are EFL's, workload for workload and measurement for measurement — so that the
// FPS elementary_perf prints on Enlightenment and the FPS lumen-perf prints on Lumen compare
// directly. Reference: EFL at commit 7e1359b1aa, /home/dimmus/efl/src/bin/elementary/perf.c (the
// harness), with perf.h, perf_test_01.c … perf_test_06.c (the tests) and perf_rnd.c (the
// colours) beside it.
//
// A window titled "Elementary Performance Test", 800 × 800 logical px, opaque gray
// RGB(128,128,128). After a CPU spin-up delay each selected test creates its rectangles and
// animates them for `run_time` seconds, a 0.5 s pause between tests; the weighted average
// follows the last one, and the process exits about a second after.
//
//   lumen-perf [-h | -help | --help] [-l] [-t N]... [-r N] [-d N]
//
//     -h              : This help (exit status 1, as elementary_perf)
//     -l              : List all tests (exit status 1)
//     -t N            : Run test number N (repeatable; default: all six, in order)
//     -r N            : Run each test for N seconds (default 5.0)
//     -d N            : Initial spin-up delay (default 2.0)
//
// The six tests — 8 / 8 / 64 / 64 / 1024 / 1024 rectangles, alpha 0x80 (blending) or 0xff
// (opaque), weights 0.2 / 0.4 / 1.0 / 2.0 / 1.0 / 2.0:
//
//     0 | Rectangles (Few)              3 | Rectangles - Solid
//     1 | Rectangles (Few) - Solid      4 | Rectangles (Many)
//     2 | Rectangles                    5 | Rectangles (Many) - Solid
//
// Every object i moves by the same equations (f = elapsed / run_time, w0 = h0 = 120; Evas
// coordinates are integers, so each result truncates toward zero where EFL assigns it — for
// x and y tests 1–3 truncate the offset first and tests 4–6 the sum, as their files differ):
//
//     w = 5 + (1 + cos(f*30 + i*10)) * w0 * 2      x = win_w/2 - w/2 + sin(f*50 + i*13) * w0/2
//     h = 5 + (1 + sin(f*40 + i*19)) * h0 * 2      y = win_h/2 - h/2 + cos(f*45 + i*28) * h0/2
//
// stdout, line for line elementary_perf's (the engine line names the UI pixel tier in use):
//
//   --------------------------------------------------------------------------------
//   Performance Test Engine: lumen vulkan
//   --------------------------------------------------------------------------------
//     0 | Rectangles (Few)                         (-l alone prints the list, nothing else)
//   1532.45 (fr=298 load=0.03896 tick=297@59.40Hz) | 0.20 Rectangles (Few)
//   ?? | Rectangles                                (a test that could not be measured)
//   --------------------------------------------------------------------------------
//   Average weighted FPS: 1234.56
//   --------------------------------------------------------------------------------
//
// Methodology — what the numbers mean, all of it perf.c's:
//   - A frame is one produced and committed buffer. Its production time is the UI thread's
//     frame time as lx.ui.host records it per frame, frame start to wl_surface.commit: the
//     input flush, the UI tick (layout, emit — the draw list), the render into the image, the
//     present and the commit — the counterpart of Evas RENDER_PRE → RENDER_FLUSH_POST. The
//     animator tick that places the objects runs before that window opens, as EFL's animator
//     runs before Evas renders: the trigonometry is in the test's wall time, never in its load.
//   - load = Σ(production time of the counted frames) / the test's wall time.
//   - The first two frames after the last reset add nothing to the sum and are dropped from
//     the count (`total_frames - 2`), and likewise the first two animator ticks
//     (`anim_tick_total - 2`): the spin-up guard.
//   - FPS = (frames - 2) / (load × run_time): frames per second of busy frame production.
//   - tick = ticks - 2, at (ticks - 2) / Σ(tick deltas) Hz.
//   - Average weighted FPS = Σ(FPS_i × weight_i) / Σ(weight_i) over the measured tests. A test
//     whose load, tick deltas or run_time is not positive prints `?? | name` and counts in
//     neither sum.
//   - Kept as perf.c has them, because the numbers have to add up the same way: the clock
//     restarts on the first tick that finds exactly one frame rendered since the last reset
//     (the wall time runs from that frame's presentation, not from the test's start); the
//     counters are reset at a test's end, not its start, so the frame that clears the objects
//     away after a test is the next test's first dropped frame; `pf` carries between tests.
//     At some 300 frames a test, each of these moves a result by about one frame.
//   - Pacing is the compositor's: one frame per frame callback through lx.ui.host's frame
//     loop, never a timer. The spin-up idler is EFL's too — it is never removed, so the loop
//     never blocks and the core stays busy, and at frequency, for the whole run.
//
// Deliberately not perf.c: a `-t N` outside 1 … 6 is refused (exit status 2) where EFL
// indexes past its table; the pre-tick at f = 0 takes the window's width and height where
// perf.c passes the height twice (a square window never showed it); the colours come from a
// 32-bit xorshift rather than EFL's 65 536-entry table (the same masking — perf.c does not
// fix the order of its three rnd() calls either).
//
// The pure half — the test table, the equations, the accounting, the lines and the argument
// loop — is lumen.perf.core (perf_core.cppm), which tests/test_lumen_perf.cpp drives with
// goldens generated from the verbatim C of perf.c and perf_test_01.c … perf_test_06.c. The
// window side is lumen.perf.ui (perf_ui.cppm); its one piece of arithmetic, the pairing of the
// surface's frame count with its frame ring, is that test's too.

#include <stdio.h>

import std;

import lx.app;
import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.trace;
import lx.ui;
import lx.ui.host;

import lumen.perf.core;
import lumen.perf.ui;

namespace {

constexpr lx::trace::category log_perf{"perf"};

// A toplevel close request ends the run, as elm_win_autodel_set does.
void on_close(void* user, lx::app::window&) {
    static_cast<lx::application*>(user)->quit(0);
}

// exit_delay's elm_exit().
void exit_run(void* user) {
    static_cast<lx::application*>(user)->quit(0);
}

} // namespace

int main(int argc, char* argv[]) {
    // perf.c's argument loop comes first: -h and -l print and exit 1 without a display.
    const lumen::perf::cli_result cli = lumen::perf::parse_args(argc, argv);
    if (cli.action != lumen::perf::cli_action::run) {
        std::print("{}", cli.out.view());
        std::fflush(stdout);
        if (!cli.error.empty())
            log_perf.error("{}", cli.error);
        return cli.exit_code;
    }

    lx::application app{argc, argv};
    if (auto started = app.start(); !started) {
        log_perf.error(started.get_error());
        return 1;
    }
    app.set_close_handler(&on_close, &app);

    lx::app::window window;
    // Before the window opens: the animator joins the loop ahead of the window's frame source
    // (lumen.perf.ui's `start` says why — and refuses a window that is open).
    if (auto harnessed =
            lumen::perf::start(app.event_loop(), window.host_surface(), cli.opts, &exit_run, &app);
        !harnessed) {
        log_perf.error(harnessed.get_error());
        return 1;
    }

    lx::app::window_options options{};
    options.title = lumen::perf::k_window_title;
    options.app_id = "org.lumen.perf";
    options.size = {lumen::perf::k_window_size, lumen::perf::k_window_size};
    options.describe = &lumen::perf::describe;
    if (auto opened = window.open(app, options); !opened) {
        log_perf.error(opened.get_error());
        lumen::perf::stop();
        return 1;
    }

    std::print(
        "{}{}{}", lumen::perf::k_separator,
        lumen::perf::header_line(std::format("lumen {}", lx::gfx::client_tier_name(window.tier())))
            .view(),
        lumen::perf::k_separator);
    std::fflush(stdout);

    const int result = app.run();
    lumen::perf::stop();
    return result;
}
