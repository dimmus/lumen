module;

// Master-stack tiling (ADR 012): the layout a workspace may use instead of stacking, as a
// pure function of the area and the window count. The window manager applies it
// (`window_manager::flush_tiling`); which window is where in the order lives in its records
// (`toplevel_record::tile_order`), the layout's parameters in the workspace's record. Pure and
// Wayland-free; no allocation. The bodies are at the end of this unit.

export module lx.compositor:tiling;

import lx.foundation;

import std;

export namespace lx::compositor {

/// How a workspace arranges its windows (T1): stacking, or dwm's `tile`.
enum class workspace_layout : unsigned char { floating, master_stack };

/// config.toml [tiling] (T8).
struct tiling_config {
    /// The layout every workspace starts with.
    workspace_layout layout = workspace_layout::floating;
    double master_ratio = 0.55;
    unsigned master_count = 1;
    /// Logical px around the tiles and between them.
    int gaps = 8;
};

inline constexpr double k_master_ratio_min = 0.1;
inline constexpr double k_master_ratio_max = 0.9;
inline constexpr double k_master_ratio_step = 0.05;
inline constexpr unsigned k_master_count_max = 16;

/// The frame rects of `out.size()` windows laid out master-stack in `area` (T1, T5): the
/// first `master_count` split the master column, which takes `ratio` of the width less the
/// gap between the columns; the rest split the stack column. With no stack windows the
/// masters take the whole width, with no masters the stack does. `gaps` is the margin and
/// the space between tiles; a column's height is split with no pixel lost. Every rect is at
/// least 1x1.
void master_stack_layout(lx::rect2i area, unsigned master_count, double ratio, int gaps,
                         std::span<lx::rect2i> out);

[[nodiscard]] const char* layout_name(workspace_layout l);

} // namespace lx::compositor

namespace lx::compositor {

namespace {

/// Splits `column` (a rect) into `k` tiles stacked vertically, `gap` apart, into `out`.
void split_column(lx::rect2i column, unsigned k, int gap, lx::rect2i* out) {
    if (k == 0)
        return;
    const long long room =
        std::max<long long>(column.height - static_cast<long long>(gap) * (k - 1), k);
    for (unsigned i = 0; i < k; ++i) {
        const long long top = room * i / k;
        const long long bottom = room * (i + 1) / k;
        out[i] = {column.x, column.y + static_cast<int>(top) + gap * static_cast<int>(i),
                  std::max(column.width, 1), std::max(static_cast<int>(bottom - top), 1)};
    }
}

} // namespace

void master_stack_layout(lx::rect2i area, unsigned master_count, double ratio, int gaps,
                         std::span<lx::rect2i> out) {
    const auto n = static_cast<unsigned>(out.size());
    if (n == 0)
        return;
    gaps = std::max(gaps, 0);
    // The margin, kept only while it leaves something to lay out.
    lx::rect2i inner{area.x + gaps, area.y + gaps, area.width - 2 * gaps, area.height - 2 * gaps};
    if (inner.width < 1 || inner.height < 1)
        inner = area;
    const unsigned masters = std::min(master_count, n);
    const unsigned stack = n - masters;
    if (masters == 0 || stack == 0) {
        split_column(inner, n, gaps, out.data());
        return;
    }
    ratio = std::clamp(ratio, k_master_ratio_min, k_master_ratio_max);
    const int room = std::max(inner.width - gaps, 2);
    const int master_w = std::clamp(static_cast<int>(std::lround(room * ratio)), 1, room - 1);
    const lx::rect2i master{inner.x, inner.y, master_w, inner.height};
    const lx::rect2i rest{inner.x + master_w + gaps, inner.y, room - master_w, inner.height};
    split_column(master, masters, gaps, out.data());
    split_column(rest, stack, gaps, out.data() + masters);
}

const char* layout_name(workspace_layout l) {
    return l == workspace_layout::master_stack ? "master-stack" : "floating";
}

} // namespace lx::compositor
