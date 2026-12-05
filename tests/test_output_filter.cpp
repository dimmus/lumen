// The whole-output filters (lx::gfx::output_filter) and their configuration rules: the
// grayscale projection and the night-light's Bradford re-referencing (matrix properties),
// and the [[output]] `filter` rules' resolution in the output manager — match precedence,
// the packed value the render tick reads, and a generation that moves only on a change.
#include "lumen_test.hpp"

import std;
import lx.foundation;
import lx.gfx;
import lx.compositor;

namespace {

constexpr double k_luma_r = 0.2126;
constexpr double k_luma_g = 0.7152;
constexpr double k_luma_b = 0.0722;

/// The Rec.709 luma of `M · (r, g, b)` for a row-major matrix.
[[nodiscard]] double luma_of(const float m[9], double r, double g, double b) {
    const double out[3] = {m[0] * r + m[1] * g + m[2] * b, m[3] * r + m[4] * g + m[5] * b,
                           m[6] * r + m[7] * g + m[8] * b};
    return k_luma_r * out[0] + k_luma_g * out[1] + k_luma_b * out[2];
}

[[nodiscard]] bool near(double a, double b, double eps) {
    return std::fabs(a - b) <= eps;
}

void set_rule(lx::compositor::output_filter_rule& r, const char* match, int kind, unsigned kelvin) {
    *std::format_to_n(r.match, sizeof(r.match) - 1, "{}", match).out = '\0';
    r.kind = kind;
    r.kelvin = kelvin;
}

} // namespace

LUMEN_TEST(grayscale_projects_onto_rec709_luma) {
    const lx::gfx::output_filter f = lx::gfx::grayscale_output_filter();
    LUMEN_CHECK(f.kind == lx::gfx::output_filter_kind::grayscale);
    const auto* m = f.matrix;
    LUMEN_CHECK(near(m[0], k_luma_r, 1e-6) && near(m[1], k_luma_g, 1e-6) &&
                near(m[2], k_luma_b, 1e-6));
    // Pure channels land on their own luma as a grey; white stays white (the weights sum
    // to one).
    LUMEN_CHECK(near(luma_of(m, 1, 0, 0), k_luma_r, 1e-6));
    LUMEN_CHECK(near(luma_of(m, 0, 1, 0), k_luma_g, 1e-6));
    LUMEN_CHECK(near(luma_of(m, 0, 0, 1), k_luma_b, 1e-6));
    LUMEN_CHECK(near(luma_of(m, 1, 1, 1), 1.0, 1e-6));
}

LUMEN_TEST(night_light_identity_from_6500k_and_invalid) {
    lx::gfx::output_filter f{};
    LUMEN_CHECK(lx::gfx::night_light_output_filter(6500.0, f));
    LUMEN_CHECK(f == lx::gfx::output_filter{});
    LUMEN_CHECK(lx::gfx::night_light_output_filter(9500.0, f));
    LUMEN_CHECK(f == lx::gfx::output_filter{});
    LUMEN_CHECK(!lx::gfx::night_light_output_filter(std::numeric_limits<double>::quiet_NaN(), f));
    LUMEN_CHECK(f == lx::gfx::output_filter{});
}

LUMEN_TEST(night_light_keeps_luma_and_warms_monotonically) {
    lx::gfx::output_filter f{};
    for (const double kelvin : {1500.0, 2000.0, 2700.0, 3400.0, 5000.0}) {
        LUMEN_CHECK(lx::gfx::night_light_output_filter(kelvin, f));
        // White keeps its luma: the screen's brightness does not move with the filter,
        // even at the warm extreme where the clamp drops negative entries first.
        LUMEN_CHECK(near(luma_of(f.matrix, 1, 1, 1), 1.0, 1e-6));
    }
    // Warmer is bluer-starved, and monotonically so; night light takes blue out, never
    // adds it.
    lx::gfx::output_filter warm{};
    lx::gfx::output_filter cooler{};
    LUMEN_CHECK(lx::gfx::night_light_output_filter(2000.0, warm));
    LUMEN_CHECK(lx::gfx::night_light_output_filter(5000.0, cooler));
    LUMEN_CHECK(warm.matrix[8] < cooler.matrix[8]);
    LUMEN_CHECK(cooler.matrix[8] < 1.0f);
    // Out of range clamps: 100 K behaves like 1500 K.
    lx::gfx::output_filter below{};
    lx::gfx::output_filter floor_{};
    LUMEN_CHECK(lx::gfx::night_light_output_filter(100.0, below));
    LUMEN_CHECK(lx::gfx::night_light_output_filter(1500.0, floor_));
    LUMEN_CHECK(below == floor_);
}

LUMEN_TEST(filter_rules_resolve_by_specificity) {
    lx::compositor::output_manager m;
    lx::compositor::output_desc d{};
    d.name = "DP-1";
    d.mode = {1920, 1080};
    LUMEN_CHECK(m.add_output(d) == 0);
    LUMEN_CHECK(m.filter_packed(0) == 0);

    lx::compositor::output_filter_rule rules[2]{};
    set_rule(rules[0], "*", 2, 3400);
    set_rule(rules[1], "DP-1", 1, 0);
    const unsigned before = m.generation();
    m.set_filter_rules(rules, 2);
    // The exact connector beats the wildcard; kind packs low, kelvin above it.
    LUMEN_CHECK(m.filter_packed(0) == 1u);
    LUMEN_CHECK(m.generation() != before);

    set_rule(rules[0], "connector:DP-1", 2, 2700);
    m.set_filter_rules(rules, 2);
    LUMEN_CHECK(m.filter_packed(0) == (2u | (2700u << 8)));
    // Nothing moved: the generation stays.
    const unsigned after = m.generation();
    m.set_filter_rules(rules, 2);
    LUMEN_CHECK(m.generation() == after);

    // A newly added output resolves the rules as it appears (the wildcard here).
    lx::compositor::output_manager m2;
    set_rule(rules[0], "*", 2, 2700);
    m2.set_filter_rules(rules, 2);
    lx::compositor::output_desc v{};
    v.name = "HEADLESS-1";
    v.mode = {1280, 720};
    LUMEN_CHECK(m2.add_output(v) == 0);
    LUMEN_CHECK(m2.filter_packed(0) == (2u | (2700u << 8)));
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
