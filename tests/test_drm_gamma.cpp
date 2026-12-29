// lx.drm gamma commit path. The wire ramp is three successive 16-bit tables (red, green,
// blue) — 6 bytes per entry, the legacy SETGAMMA layout — while the kernel's atomic
// GAMMA_LUT takes one 8-byte drm_color_lut per entry: the pure part checks the
// classification and that conversion. On a host card the gamma-size query is
// cross-checked against the kernel's own values (GAMMA_LUT_SIZE property, else the
// legacy gamma_size), and the gamma application — the GAMMA_LUT blob lifecycle (create,
// replace, destroy) and a legacy SETGAMMA attempt — is driven by real masterless
// commits on a second fd of the card, masterless by construction (the first open, or
// the seat's compositor, holds master): blob create/destroy is unprivileged and
// precedes the ATOMIC ioctl's EACCES, so the application code runs and nothing applies.
// Soft-skips like the unit's other card tests when no card is openable.
#include <stdio.h>

#ifdef LUMEN_HAS_DRM
#include <xf86drm.h>
#include <xf86drmMode.h>
#endif

import std;
import lx.foundation;
import lx.drm;

namespace {

int check_gamma_actions() {
    using lx::drm::gamma_action;
    int failures = 0;
    const auto expect = [&](gamma_action got, gamma_action want, const char* what) {
        if (got != want) {
            std::fprintf(stderr, "FAIL: %s: got %d want %d\n", what, static_cast<int>(got),
                         static_cast<int>(want));
            ++failures;
        }
    };
    using lx::drm::gamma_action_of;
    unsigned short ramp[4] = {0, 0, 0, 0};

    expect(gamma_action_of(nullptr, 0, 0), gamma_action::none, "no ramp: none");
    expect(gamma_action_of(nullptr, 256, 256), gamma_action::none,
           "no ramp wins over any table size");
    expect(gamma_action_of(ramp, 256, 256), gamma_action::set, "size match: set");
    expect(gamma_action_of(ramp, 0, 256), gamma_action::clear, "zero entries: clear");
    expect(gamma_action_of(ramp, 0, 0), gamma_action::none,
           "a clear on a CRTC without gamma is a no-op");
    expect(gamma_action_of(ramp, 128, 256), gamma_action::refused, "size mismatch: refused");
    expect(gamma_action_of(ramp, 256, 0), gamma_action::refused,
           "a set on a CRTC without gamma is refused");
    if (failures == 0)
        std::printf("gamma actions: ok\n");
    return failures;
}

int check_gamma_conversion() {
    int failures = 0;
    const auto expect = [&](bool got, bool want, const char* what) {
        if (got != want) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    };
    static_assert(sizeof(lx::drm::drm_color_lut_entry) == 8,
                  "the kernel's drm_color_lut is 4 x u16: three channels plus reserved");
    using lx::drm::gamma_lut_from_wire;

    // Wire: three tables of 3 entries — red first, then green, then blue (18 u16 values,
    // 6 bytes per entry). Kernel: 3 x 8 bytes, the tables interleaved per entry with the
    // reserved field zeroed.
    unsigned short wire[9] = {10, 11, 12, 20, 21, 22, 30, 31, 32};
    lx::drm::drm_color_lut_entry want[3] = {{10, 20, 30, 0}, {11, 21, 31, 0}, {12, 22, 32, 0}};
    // Dirty `out` (reserved pre-filled): the conversion must write every byte.
    lx::drm::drm_color_lut_entry out[3] = {{0xffff, 0xffff, 0xffff, 0xbeef},
                                           {0xffff, 0xffff, 0xffff, 0xbeef},
                                           {0xffff, 0xffff, 0xffff, 0xbeef}};
    expect(gamma_lut_from_wire(wire, 3, out, 3), true, "conversion runs");
    expect(std::memcmp(out, want, sizeof(want)) == 0, true,
           "8 bytes per entry: channels in order, reserved zero");

    expect(gamma_lut_from_wire(wire, 3, out, 2), false, "out too small: refused");
    expect(gamma_lut_from_wire(wire, 0, out, 3), false, "zero entries: refused");
    expect(gamma_lut_from_wire(nullptr, 3, out, 3), false, "null ramp: refused");

    // A one-entry ramp: the single wire values land in the single LUT entry.
    unsigned short one[3] = {0x1234, 0x5678, 0x9abc};
    lx::drm::drm_color_lut_entry one_out{};
    expect(gamma_lut_from_wire(one, 1, &one_out, 1), true, "one-entry conversion runs");
    expect(one_out.red == 0x1234 && one_out.green == 0x5678 && one_out.blue == 0x9abc &&
               one_out.reserved == 0,
           true, "one-entry channels");
    if (failures == 0)
        std::printf("gamma conversion: ok\n");
    return failures;
}

#ifdef LUMEN_HAS_DRM

/// The kernel's own answer for the CRTC's gamma size: GAMMA_LUT_SIZE when the atomic
/// GAMMA_LUT property is there, else the legacy `gamma_size`. Also reports which path
/// applies.
unsigned raw_gamma_size(int fd, unsigned crtc_id, bool& atomic_gamma) {
    atomic_gamma = false;
    unsigned size = 0;
    drmModeObjectProperties* props = drmModeObjectGetProperties(fd, crtc_id, DRM_MODE_OBJECT_CRTC);
    if (!props)
        return 0;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        drmModePropertyRes* p = drmModeGetProperty(fd, props->props[i]);
        if (!p)
            continue;
        if (std::strcmp(p->name, "GAMMA_LUT") == 0)
            atomic_gamma = true;
        else if (std::strcmp(p->name, "GAMMA_LUT_SIZE") == 0 && props->prop_values[i] > 0 &&
                 props->prop_values[i] <= 0xffffffffu)
            size = static_cast<unsigned>(props->prop_values[i]);
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    if (!atomic_gamma) {
        size = 0;
        if (drmModeCrtc* crtc = drmModeGetCrtc(fd, crtc_id)) {
            size = crtc->gamma_size;
            drmModeFreeCrtc(crtc);
        }
    }
    return size;
}

/// A wire ramp the kernel would accept as identity: three tables of `size` 16-bit values.
std::unique_ptr<unsigned short[]> identity_wire(unsigned size) {
    auto wire = std::make_unique_for_overwrite<unsigned short[]>(3 * size);
    const unsigned denom = size > 1 ? size - 1 : 1;
    for (unsigned i = 0; i < size; ++i) {
        const auto v = static_cast<unsigned short>(
            (static_cast<unsigned long long>(i) * 0xffffu + denom / 2) / denom);
        wire[i] = v;
        wire[size + i] = v;
        wire[2 * size + i] = v;
    }
    return wire;
}

int check_host_gamma() {
    // Every openable card, until one answers the gamma query; consistency is asserted on
    // the first regardless.
    int failures = 0;
    bool any_checked = false;
    bool any_rounds = false;
    for (int n = 0; n < 8; ++n) {
        char path[32];
        std::snprintf(path, sizeof(path), "/dev/dri/card%d", n);
        auto opened = lx::drm::kms_device::open(path);
        if (!opened)
            continue;
        auto dev = static_cast<decltype(opened)&&>(opened).value();
        any_checked = true;
        auto desc = dev.pipeline_desc_for(0);
        if (!desc) {
            std::printf("gamma: card%d: no pipeline, skipped\n", n);
            continue;
        }
        // route_events=false: a candidate checked by TEST_ONLY, never registered — no
        // flip event can reach it and no commit here can touch the screen.
        lx::drm::kms_pipeline pipe{dev, desc.value(), false};
        const int fd = dev.card_fd();
        const unsigned crtc = desc.value().crtc_id;

        bool atomic_gamma = false;
        const unsigned raw = raw_gamma_size(fd, crtc, atomic_gamma);
        const unsigned asked = pipe.gamma_size();
        if (asked != raw) {
            std::fprintf(stderr, "FAIL: card%d: gamma_size()=%u, kernel says %u (%s)\n", n, asked,
                         raw, atomic_gamma ? "atomic GAMMA_LUT_SIZE" : "legacy");
            ++failures;
            continue;
        }
        std::printf("gamma: card%d: size %u (%s)\n", n, asked,
                    asked == 0     ? "none"
                    : atomic_gamma ? "atomic GAMMA_LUT"
                                   : "legacy store");
        // The commit validates its own request's shape before the kernel round (the mode
        // check is the earliest one): without a mode it fails before the gamma block.
        const lx::drm::kms_mode* mode = dev.last_scan().entries[0].preferred_mode();
        if (!mode)
            continue;
        pipe.set_mode(*mode);

        // Refused before anything is built — also the whole story on a card without
        // gamma. The commit must fail as invalid_argument with no kernel round.
        if (asked > 1) {
            auto wire = identity_wire(asked);
            lx::drm::atomic_commit_request bad{};
            bad.framebuffer_id = 1;
            bad.test_only = true;
            bad.gamma_ramp = wire.get();
            bad.gamma_entries = asked - 1;
            auto refused = pipe.commit(bad);
            if (refused || refused.get_error().domain != lx::error_domain::invalid_argument) {
                std::fprintf(stderr, "FAIL: card%d: wrong-size ramp not refused (%d)\n", n,
                             refused ? 0 : static_cast<int>(refused.get_error().domain));
                ++failures;
            }
        }

        // The lifecycle rounds, on a second fd of the same card opened masterless by
        // construction: the first open (or the seat's compositor) holds master, so this
        // one never does. Real (non-test_only) commits there drive the ramp hand-off —
        // blob create/replace/destroy on an atomic card, the SETGAMMA attempt on a
        // legacy one — unprivileged and for real, while the ATOMIC ioctl itself is
        // refused (EACCES) before anything applies; committing through the master fd
        // would modeset a live screen instead.
        if (asked == 0)
            continue;
        auto rounds_opened = lx::drm::kms_device::open(path);
        if (!rounds_opened) {
            std::printf("gamma: card%d: second fd unavailable: lifecycle rounds skipped\n", n);
            continue;
        }
        auto rounds_dev = static_cast<decltype(rounds_opened)&&>(rounds_opened).value();
        auto rounds_desc = rounds_dev.pipeline_desc_for(0);
        bool rounds_atomic = false;
        if (!rounds_desc || rounds_desc.value().crtc_id != crtc ||
            drmIsMaster(rounds_dev.card_fd()) ||
            raw_gamma_size(rounds_dev.card_fd(), crtc, rounds_atomic) != asked ||
            rounds_atomic != atomic_gamma) {
            std::printf("gamma: card%d: second fd disagrees: lifecycle rounds skipped\n", n);
            continue;
        }
        const lx::drm::kms_mode* rounds_mode = rounds_dev.last_scan().entries[0].preferred_mode();
        if (!rounds_mode) {
            std::printf("gamma: card%d: second fd has no mode: lifecycle rounds skipped\n", n);
            continue;
        }
        lx::drm::kms_pipeline rounds_pipe{rounds_dev, rounds_desc.value(), false};
        rounds_pipe.set_mode(*rounds_mode);
        auto wire = identity_wire(asked);

        // Masterless, the application block runs before the ATOMIC ioctl is refused:
        // every round must fail as lost master (EACCES/EPERM), never commit.
        const auto round = [&](unsigned entries, const char* what) {
            lx::drm::atomic_commit_request req{};
            req.framebuffer_id = 1; // never consumed: the commit is refused at the ioctl gate
            req.test_only = false;
            req.gamma_ramp = wire.get();
            req.gamma_entries = entries;
            auto committed = rounds_pipe.commit(req);
            if (committed) {
                std::fprintf(stderr, "FAIL: card%d: %s unexpectedly committed\n", n, what);
                ++failures;
            } else if (!rounds_pipe.last_failure_lost_master()) {
                std::fprintf(stderr, "FAIL: card%d: %s failed as %s, not EACCES/EPERM\n", n, what,
                             lx::format_error(committed.get_error()));
                ++failures;
            }
        };
        if (atomic_gamma) {
            round(asked, "first ramp (blob create, stated in the modeset)");
            round(asked, "second ramp (blob replace)"); // first blob destroyed here
            round(0, "clear (blob destroy, GAMMA_LUT=0 in the modeset's neutrals)");
            round(asked, "ramp again (blob create; destroyed with the pipeline)");
        } else {
            round(asked, "legacy ramp (held; SETGAMMA deferred to the modeset)");
            round(0, "legacy clear (identity SETGAMMA refused masterless)");
        }
        // The pipeline ends here holding a blob: destroyed with it (ASAN builds count
        // the create/destroy pairs).
        any_rounds = true;
        break;
    }
    if (!any_checked)
        std::printf("gamma: no card openable: host rounds skipped (expected on a locked seat)\n");
    else if (!any_rounds)
        std::printf("gamma: no card offered a table: lifecycle rounds skipped\n");
    if (failures == 0)
        std::printf("gamma host rounds: ok\n");
    return failures;
}

#endif // LUMEN_HAS_DRM

} // namespace

int main() {
    if (check_gamma_actions() != 0)
        return 1;
    if (check_gamma_conversion() != 0)
        return 1;
#ifdef LUMEN_HAS_DRM
    if (check_host_gamma() != 0)
        return 1;
#endif
    return 0;
}
