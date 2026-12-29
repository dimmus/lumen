# The Enlightenment cursor theme

The Enlightenment look for Lumen's pointer. The arrow bitmap, entry and idle
halo retain Lumen's existing [EFL v1.25.0 artwork] (commit
`eedf6cb339db7af213f923d6a9edb1427ae97a2c`). Action geometry and timing follow the
desktop [pointer.edc] at EFL commit `7e1359b1aad956d247c29ffa25e7276cb2a51082`;
`pointer_plus.png` is the unmodified mask from that revision.

At both revisions, EFL's top-level COPYING ([v1.25.0 COPYING], [7e1359b1 COPYING])
explicitly includes `data/PROJECT` in the project license scope and assigns
`elementary` to `licenses/COPYING.LGPL`. The [v1.25.0 LGPL notice] and
[7e1359b1 LGPL notice] are byte-identical and specify LGPL version 2.1. One
[verbatim copy](LICENSE.EFL-LGPL-2.1) covers the bundled EFL artwork and
EFL-derived action data from both revisions. The [original BSD-2-Clause notice](LICENSE)
is retained for historical provenance only; no BSD exception for the bundled
Elementary PNGs has been identified. See also [EFL AUTHORS].

Lumen's Xcursor loader (`modules/lx.compositor/xcursor.cppm`) reads this package
like other Xcursor themes; it is the default `[cursor] theme`.

E's desktop theme is an Edje collection (`e/pointer/enlightenment/<group>/color`)
with one 32×32 group per pointer shape and an `e.swallow.hotspot` part. The action
files store each sampled image as a standard Xcursor chunk of nominal size 32,
with the same 32×32 canvas and (5, 5) hotspot and an individual delay. `default`,
`left_ptr`, `text` and `pointer_glow.xcur` are unchanged single-image files.

## Group → shape map and action geometry

Resize bounds below are `(left, top, right, bottom)` relative to the 32×32 canvas.
The generator interpolates relative edges and truncates them to half-open pixel
bounds. Edje also interpolates integer positions and sizes and adjusts pixel
rounding, so intermediate rectangle edges can differ by about one pixel from
Edje's live rasterization.

| E group | File(s) here | Hotspot | Geometry |
|---------|--------------|---------|----------|
| `default/color` | `default`, `left_ptr` | (5, 5) | `e.swallow.hotspot` at rel `(5/32, 5/32)` |
| `resize_tl/color` | `nw-resize` | (5, 5) | `(0.6, 0.6, 1, 1)` → `(0.3, 0.3, 1, 1)` |
| `resize_tr/color` | `ne-resize` | (5, 5) | `(0.3, 0.3, 0.7, 0.7)` → `(0.3, 0, 1, 0.7)` |
| `resize_br/color` | `se-resize` | (5, 5) | `(0.3, 0.3, 0.7, 0.7)` → `(0.3, 0.3, 1, 1)` |
| `resize_bl/color` | `sw-resize` | (5, 5) | `(0.7, 0.3, 1, 0.7)` → `(0.3, 0.3, 1, 1)` |
| `resize_t/color` | `n-resize` | (5, 5) | `(0.3, 0.6, 1, 1)` → `(0.3, 0.3, 1, 1)` |
| `resize_b/color` | `s-resize` | (5, 5) | `(0.3, 0.3, 1, 0.7)` → `(0.3, 0.3, 1, 1)` |
| `resize_l/color` | `w-resize` | (5, 5) | `(0.6, 0.3, 1, 1)` → `(0.3, 0.3, 1, 1)` |
| `resize_r/color` | `e-resize` | (5, 5) | `(0.3, 0.3, 0.7, 1)` → `(0.3, 0.3, 1, 1)` |
| `hand/color` | `hand2`, `pointer` | (5, 5) | Four box positions after the bottom-right resting state, below |
| `move/color` | `move`, `fleur` | (5, 5) | Inherits the entire `hand/color` sequence |
| `plus/color` | `copy` | (5, 5) | 9×9 mask in `[10,19) × [10,19)`; alpha 192 → 96 → 192 |
| `entry/color` | `text` | (16, 16) | Standalone bar; its own swallow at the centre |

The resize and hand/move parts are rectangles above the existing arrow. The
`/fg/normal/pointer/manipulator` [color class] resolves to `:selected-heavy` in the
[default palette]: `(51, 153, 255, 192)` in straight RGBA. Hand/move cycles from
`(0.5, 0.5, 1, 1)` through `(0.5, 0.2, 1, 0.7)`, `(0, 0.5, 0.5, 1)`,
`(0.2, 0.2, 0.7, 0.7)`, and `(0.3, 0.5, 0.8, 1)`, then back. `plus` scales
its 36×36 white mask from the `pointer_plus.png` [source] into the given
bounds (`rel1` = `40/128`, `rel2` = `76/128` on both axes), tints it the same
blue and pulses the effective alpha before applying mask coverage. The legacy
entry artwork keeps its 15 px wide `pointer_entry_bar.png` (nine-sliced with
bottom border 10) and the centred 27×27 shine from `led_dot_white.png`.

Each leg uses Edje's sinusoidal easing, `(1 − cos(πt))/2` for normalized leg time
`t`. At 15 samples per 500 ms leg (30 fps on average), rounded absolute
boundaries give 33 or 34 ms per image and exactly 500 ms per leg. Frame zero
is the group’s default state; following legs begin at the exact keyframes with
no extra pause at loop closure. Resize and copy are 30 frames / 1,000 ms each;
hand and move are 75 frames / 2,500 ms each.

Two file names per shape where Lumen's loader tries a CSS name first and a
legacy X11 name second (`default`/`left_ptr`, `hand2`/`pointer`,
`move`/`fleur`); the files are identical. The legacy names double as aliases in
the loader's name table, so `fleur` also serves the shapes whose X11 name is
`fleur` (grabbing, all-scroll, all-resize) and `copy` serves `dnd-ask` — the
same substitution any X11 theme shipping those names makes. Shapes E has no
faithful counterpart for (wait, crosshair, grab, progress, not-allowed, …) ship
here under no name at all: `index.theme` points `Inherits=` at `default` — the
look a host fell back to before this theme existed — and Lumen's loader (and
any Xcursor client) resolves those shapes through the chain, ending on Lumen's
compiled-in vector set when nothing on the host has them. The `mono` and
`rotate` variants are not bundled, and click effects are not encoded.

## The idle-glow asset

`pointer_glow.xcur` is `pointer_glow.png` packaged as a single-image Xcursor
file. It is not a shape: the compositor loads it at init as the idle glow's
image (the blue halo E breathes under the pointer after its idle delay, alpha
128–255) and composites it under whatever cursor image the pointer shows —
see `cursor_manager` (`modules/lx.compositor/cursor_manager.cppm`) and the
`[cursor] idle-glow` key. A file that fails to load or a host without the
package just means no glow; nothing errors.

## Regenerating

The files under `cursors/` and `pointer_glow.xcur` are generated using only the
Python standard library. The corresponding source is
[`../enlightenment-src/`](../enlightenment-src/) in the [Lumen source tree] and
[`source/`](source/) beside this README in an installed theme. Both contain
`make_theme.py` with the derived geometry and timing, the original plus mask and
the legacy PNGs. The pinned upstream inputs are linked below.

From the Lumen checkout root, regenerate in place with:

```sh
python3 -I assets/cursors/enlightenment-src/make_theme.py \
    assets/cursors/enlightenment-src assets/cursors/enlightenment
```

From the installed theme directory, write to a separate writable directory:

```sh
python3 -I source/make_theme.py source "$HOME/Enlightenment-regenerated"
```

The build stages the package to `<build>/icons/Enlightenment` (the tests load
it from there). `cmake --install` puts the theme and its `source/` directory
at `<prefix>/<datadir>/icons/Enlightenment` (`<datadir>` defaults to `share`).

[Lumen source tree]: https://github.com/dimmus/lumen
[EFL v1.25.0 artwork]: https://github.com/Enlightenment/efl/tree/eedf6cb339db7af213f923d6a9edb1427ae97a2c/data/elementary/themes/img
[v1.25.0 COPYING]: https://github.com/Enlightenment/efl/blob/eedf6cb339db7af213f923d6a9edb1427ae97a2c/COPYING
[v1.25.0 LGPL notice]: https://github.com/Enlightenment/efl/blob/eedf6cb339db7af213f923d6a9edb1427ae97a2c/licenses/COPYING.LGPL
[pointer.edc]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/data/elementary/themes/edc/pointer.edc
[color class]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/data/elementary/themes/colorclasses.edc
[default palette]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/data/elementary/colors/default.src
[source]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/data/elementary/themes/img/pointer_plus.png
[7e1359b1 COPYING]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/COPYING
[7e1359b1 LGPL notice]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/licenses/COPYING.LGPL
[EFL AUTHORS]: https://github.com/Enlightenment/efl/blob/7e1359b1aad956d247c29ffa25e7276cb2a51082/AUTHORS
