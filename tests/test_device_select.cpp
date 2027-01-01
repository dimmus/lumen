// Which Vulkan device composites (`lx.gfx` `choose_physical_device`): the one behind the KMS
// card, matched on VK_EXT_physical_device_drm's primary (or render) node, so a two-GPU
// machine composites where it scans out. Laid out as real machines enumerate: a hybrid
// laptop whose loader lists the discrete GPU first while the panel is the integrated GPU's;
// a desktop with two discrete GPUs; drivers without the extension; a display-only card.
#include <stdlib.h>

#include "lumen_test.hpp"

import std;
import lx.foundation;
import lx.gfx;

#include "../modules/lx.gfx/vulkan_startup.hpp"

namespace {

using lx::gfx::device_match;
using lx::gfx::drm_node;
using lx::gfx::physical_device_desc;
using lx::gfx::physical_device_kind;
using lx::gfx::physical_device_list;

constexpr unsigned k_drm = 226;

/// A GPU with VK_EXT_physical_device_drm: cardN primary, renderD(128+N) render node.
physical_device_desc gpu(physical_device_kind kind, unsigned card) {
    return {.kind = kind,
            .has_drm = true,
            .primary = {true, k_drm, card},
            .render = {true, k_drm, 128 + card}};
}

physical_device_desc no_ext(physical_device_kind kind) { return {.kind = kind}; }

/// lavapipe: no DRM device behind it, and no VK_EXT_physical_device_drm.
physical_device_desc lavapipe() { return no_ext(physical_device_kind::cpu); }

physical_device_list list_of(std::initializer_list<physical_device_desc> devices) {
    physical_device_list l{};
    for (const auto& d : devices)
        l.devices[l.count++] = d;
    return l;
}

drm_node card(unsigned minor) { return {true, k_drm, minor}; }

using startup_filter = lx::gfx::startup_driver_filter;

// The library-client scope's ABI must remain the one-bool legacy scope.
static_assert(sizeof(lx::gfx::hardware_probe_scope) == sizeof(bool));
static_assert(alignof(lx::gfx::hardware_probe_scope) == alignof(bool));
constexpr const char* k_disable = "VK_LOADER_DRIVERS_DISABLE";
constexpr std::string_view k_software_patterns = "*lvp_icd*,*swiftshader*";
constexpr const char* k_service_override = "nvidia_icd.json";

std::optional<std::string> env_value(const char* name) {
    if (const char* value = std::getenv(name))
        return std::string{value};
    return std::nullopt;
}

// These tests run serially. Restore any policy passed to CTest, even if a check throws.
struct saved_env {
    explicit saved_env(const char* env_name) : name{env_name}, value{env_value(env_name)} {}
    ~saved_env() { (void)set(value ? value->c_str() : nullptr); }

    int set(const char* new_value) const {
        return new_value ? ::setenv(name, new_value, 1) : ::unsetenv(name);
    }

    const char* name;
    std::optional<std::string> value;
};

struct loader_env {
    saved_env disable{k_disable};
    saved_env explicit_policy[4]{saved_env{"VK_LOADER_DRIVERS_SELECT"},
                                 saved_env{"VK_DRIVER_FILES"}, saved_env{"VK_ICD_FILENAMES"},
                                 saved_env{"VK_ADD_DRIVER_FILES"}};

    loader_env() {
        for (const auto& policy : explicit_policy)
            LUMEN_CHECK(policy.set(nullptr) == 0);
    }
};

struct fake_device {
    bool has_device = true;
    lx::gfx::device_info properties{};

    bool vk_device() const { return has_device; }
    lx::gfx::device_info info() const { return properties; }
};

} // namespace

LUMEN_TEST(device_hybrid_laptop_composites_on_the_panel_gpu) {
    // NVIDIA enumerated first, the eDP panel on the Intel card1.
    const auto l = list_of({gpu(physical_device_kind::discrete_gpu, 0),
                            gpu(physical_device_kind::integrated_gpu, 1)});
    const auto c = lx::gfx::choose_physical_device(l, card(1));
    LUMEN_CHECK(c.index == 1);
    LUMEN_CHECK(c.match == device_match::primary_node);
    LUMEN_CHECK(lx::gfx::device_selector::probe_tier(l, card(1)) ==
                lx::gfx::gpu_tier::integrated);
    // The same machine with the display on the discrete GPU's HDMI.
    LUMEN_CHECK(lx::gfx::choose_physical_device(l, card(0)).index == 0);
    LUMEN_CHECK(lx::gfx::device_selector::probe_tier(l, card(0)) ==
                lx::gfx::gpu_tier::discrete);
}

LUMEN_TEST(device_two_discrete_gpus) {
    const auto l = list_of({gpu(physical_device_kind::discrete_gpu, 1),
                            gpu(physical_device_kind::discrete_gpu, 2)});
    const auto c = lx::gfx::choose_physical_device(l, card(2));
    LUMEN_CHECK(c.index == 1 && c.match == device_match::primary_node);
}

LUMEN_TEST(device_only_gpu_on_card1_is_discrete_by_type) {
    // simpledrm took card0 and is gone; the one GPU is card1. The old probe called that
    // "discrete" because card1 existed; the type says integrated.
    const auto l = list_of({gpu(physical_device_kind::integrated_gpu, 1), lavapipe()});
    LUMEN_CHECK(lx::gfx::choose_physical_device(l, card(1)).index == 0);
    LUMEN_CHECK(lx::gfx::device_selector::probe_tier(l, card(1)) ==
                lx::gfx::gpu_tier::integrated);
}

LUMEN_TEST(device_render_node_matches) {
    const auto l = list_of({gpu(physical_device_kind::discrete_gpu, 0),
                            gpu(physical_device_kind::integrated_gpu, 1)});
    const auto c = lx::gfx::choose_physical_device(l, card(129));
    LUMEN_CHECK(c.index == 1 && c.match == device_match::render_node);
}

LUMEN_TEST(device_without_the_extension_keeps_the_first_hardware_device) {
    const auto l = list_of({lavapipe(), no_ext(physical_device_kind::discrete_gpu),
                            no_ext(physical_device_kind::integrated_gpu)});
    const auto c = lx::gfx::choose_physical_device(l, card(1));
    LUMEN_CHECK(c.index == 1 && c.match == device_match::no_extension);
    // One device reporting nodes that are not the card's: no match, the extension exists.
    const auto mixed = list_of({no_ext(physical_device_kind::discrete_gpu),
                                gpu(physical_device_kind::integrated_gpu, 0)});
    const auto m = lx::gfx::choose_physical_device(mixed, card(1));
    LUMEN_CHECK(m.index == 0 && m.match == device_match::no_match);
}

LUMEN_TEST(device_display_only_card_matches_nothing) {
    // evdi/DisplayLink or vkms as the card: no Vulkan device behind it.
    const auto l = list_of({gpu(physical_device_kind::integrated_gpu, 0)});
    const auto c = lx::gfx::choose_physical_device(l, card(3));
    LUMEN_CHECK(c.index == 0 && c.match == device_match::no_match);
}

LUMEN_TEST(device_no_card_and_no_devices) {
    const auto l = list_of({lavapipe(), gpu(physical_device_kind::virtual_gpu, 0)});
    const auto c = lx::gfx::choose_physical_device(l, {});
    LUMEN_CHECK(c.index == 1 && c.match == device_match::no_card);
    // Every device a software rasterizer: the first.
    const auto sw = list_of({lavapipe(), lavapipe()});
    LUMEN_CHECK(lx::gfx::choose_physical_device(sw, card(0)).index == 0);
    // An absent node never matches, even with equal numbers.
    auto absent = list_of({gpu(physical_device_kind::discrete_gpu, 0)});
    absent.devices[0].primary.present = false;
    absent.devices[0].render.present = false;
    LUMEN_CHECK(lx::gfx::choose_physical_device(absent, card(0)).match ==
                device_match::no_match);
    const physical_device_list empty{};
    LUMEN_CHECK(lx::gfx::choose_physical_device(empty, card(0)).index == 0);
    LUMEN_CHECK(lx::gfx::device_selector::probe_tier(empty, card(0)) ==
                lx::gfx::gpu_tier::integrated);
}

LUMEN_TEST(device_tier_follows_type) {
    LUMEN_CHECK(lx::gfx::tier_of(physical_device_kind::discrete_gpu) ==
                lx::gfx::gpu_tier::discrete);
    LUMEN_CHECK(lx::gfx::tier_of(physical_device_kind::integrated_gpu) ==
                lx::gfx::gpu_tier::integrated);
    LUMEN_CHECK(lx::gfx::tier_of(physical_device_kind::virtual_gpu) ==
                lx::gfx::gpu_tier::integrated);
    LUMEN_CHECK(lx::gfx::tier_of(physical_device_kind::cpu) == lx::gfx::gpu_tier::integrated);
}

LUMEN_TEST(device_startup_filter_adds_to_disable_and_restores_exactly) {
    loader_env env;
    for (const char* previous : {static_cast<const char*>(nullptr), "", k_service_override}) {
        LUMEN_CHECK(env.disable.set(previous) == 0);
        const auto original = env_value(k_disable);
        auto expected = original;
#ifdef LUMEN_HAS_VULKAN
        std::string combined = original.value_or("");
        if (!combined.empty())
            combined += ',';
        combined += k_software_patterns;
        expected = std::move(combined);
#endif
        {
            startup_filter filter;
            LUMEN_CHECK(env_value(k_disable) == expected);
            LUMEN_CHECK(filter.restore());
            LUMEN_CHECK(env_value(k_disable) == original);
        }
        {
            const startup_filter filter;
            LUMEN_CHECK(env_value(k_disable) == expected);
        }
        LUMEN_CHECK(env_value(k_disable) == original);
    }
}

LUMEN_TEST(device_startup_filter_leaves_explicit_driver_policy_authoritative) {
    loader_env env;
    LUMEN_CHECK(env.disable.set(k_service_override) == 0);
    for (const auto& policy : env.explicit_policy) {
        for (const char* value : {"", "explicit.json"}) {
            LUMEN_CHECK(policy.set(value) == 0);
            {
                startup_filter filter;
                LUMEN_CHECK(env_value(k_disable) == k_service_override);
                LUMEN_CHECK(env_value(policy.name) == value);
                LUMEN_CHECK(filter.restore());
            }
            LUMEN_CHECK(env_value(k_disable) == k_service_override);
        }
        LUMEN_CHECK(policy.set(nullptr) == 0);
    }
}

LUMEN_TEST(device_default_probe_keeps_existing_disable_policy) {
    loader_env env;
    for (const char* previous : {static_cast<const char*>(nullptr), "", k_service_override}) {
        LUMEN_CHECK(env.disable.set(previous) == 0);
        const auto original = env_value(k_disable);
        {
            const lx::gfx::hardware_probe_scope filter = {};
            LUMEN_CHECK(env_value(k_disable) ==
                        original.value_or(std::string{k_software_patterns}));
        }
        LUMEN_CHECK(env_value(k_disable) == original);
    }
}

LUMEN_TEST(device_startup_accepts_a_real_matching_hardware_device_without_retry) {
    const auto probed = list_of({gpu(physical_device_kind::integrated_gpu, 1)});
    for (const auto& [node, match] : {std::pair{card(1), device_match::primary_node},
                                      std::pair{card(129), device_match::render_node}}) {
        const auto selected = lx::gfx::startup_detail::select_device(
            node, probed,
            [match](lx::result<void>&) {
                return lx::result<fake_device>{fake_device{true, {.match = match}}};
            },
            []() -> lx::result<fake_device> {
                LUMEN_CHECK(false); // An accepted candidate must not retry ordinary selection.
                return fake_device{};
            });
        LUMEN_CHECK(selected && selected->properties.match == match);
    }
}

LUMEN_TEST(device_startup_retries_with_original_policy_for_every_rejected_candidate) {
    loader_env env;
    LUMEN_CHECK(env.disable.set(k_service_override) == 0);
    const auto probed = list_of({gpu(physical_device_kind::integrated_gpu, 1)});
    const lx::result<fake_device> rejected[]{
        lx::make_error(lx::vulkan_err::device_lost, "injected device creation failure"),
        fake_device{false, {.match = device_match::primary_node}},
        fake_device{true, {.is_software_rasterizer = true, .match = device_match::primary_node}},
        fake_device{true, {.match = device_match::no_match}},
        fake_device{true, {.match = device_match::no_extension}},
    };
    for (const auto& candidate : rejected) {
        unsigned attempts = 0;
        const auto selected = lx::gfx::startup_detail::select_device(
            card(1), probed,
            [&](lx::result<void>& restoration) {
                LUMEN_CHECK(attempts++ == 0);
                startup_filter filter;
#ifdef LUMEN_HAS_VULKAN
                LUMEN_CHECK(env_value(k_disable) == "nvidia_icd.json,*lvp_icd*,*swiftshader*");
#else
                LUMEN_CHECK(env_value(k_disable) == k_service_override);
#endif
                restoration = filter.restore();
                return candidate;
            },
            [&]() -> lx::result<fake_device> {
                LUMEN_CHECK(attempts++ == 1);
                LUMEN_CHECK(env_value(k_disable) == k_service_override);
                // The existing first-hardware fallback need not match the card.
                return fake_device{true, {.match = device_match::no_match}};
            });
        LUMEN_CHECK(attempts == 2);
        LUMEN_CHECK(selected && selected->properties.match == device_match::no_match);
    }
}

LUMEN_TEST(device_startup_without_a_hardware_node_match_uses_only_ordinary_selection) {
    const auto hardware = gpu(physical_device_kind::integrated_gpu, 1);
    for (const auto& [node, probed] : {
             std::pair{drm_node{}, list_of({hardware})},
             std::pair{card(2), list_of({hardware})},
             std::pair{card(1), list_of({no_ext(physical_device_kind::integrated_gpu)})},
             std::pair{card(1), list_of({lavapipe()})},
             std::pair{card(1), list_of({gpu(physical_device_kind::cpu, 1)})},
             std::pair{card(1), physical_device_list{}},
         }) {
        // Regular selection can still return a software device for a non-KMS fallback.
        const auto selected = lx::gfx::startup_detail::select_device(
            node, probed,
            [](lx::result<void>&) -> lx::result<fake_device> {
                LUMEN_CHECK(false);
                return fake_device{};
            },
            []() -> lx::result<fake_device> {
                return fake_device{true, {.is_software_rasterizer = true}};
            });
        LUMEN_CHECK(selected && selected->vk_device() &&
                    selected->properties.is_software_rasterizer);
    }
}

LUMEN_TEST(device_startup_probe_retries_only_after_extending_disable_and_losing_hardware) {
    const auto hardware = gpu(physical_device_kind::integrated_gpu, 1);
    const auto original = list_of({hardware, lavapipe()});
    for (const bool extended_existing : {false, true}) {
        for (const auto& filtered :
             {physical_device_list{}, list_of({lavapipe()}), list_of({hardware})}) {
            auto probed = filtered;
            bool restored = false;
            unsigned retries = 0;
            const auto completed = lx::gfx::startup_detail::complete_probe(
                probed, card(1), extended_existing,
                [&]() -> lx::result<void> {
                    restored = true;
                    return {};
                },
                [&] {
                    LUMEN_CHECK(restored);
                    ++retries;
                    return original;
                });
            const bool expect_retry =
                extended_existing &&
                (filtered.count == 0 || filtered.devices[0].kind == physical_device_kind::cpu);
            LUMEN_CHECK(restored && completed && completed.value() == expect_retry);
            LUMEN_CHECK(retries == static_cast<unsigned>(expect_retry));
            LUMEN_CHECK(probed.count == (expect_retry ? original.count : filtered.count));
            if (expect_retry)
                LUMEN_CHECK(lx::gfx::choose_physical_device(probed, card(1)).match ==
                            device_match::primary_node);
        }
    }
}

LUMEN_TEST(device_startup_restoration_errors_never_run_ordinary_vulkan) {
    const auto fail = lx::make_error(lx::vulkan_err::out_of_memory, "injected restore failure");
    physical_device_list probed{};
    const auto completed = lx::gfx::startup_detail::complete_probe(
        probed, card(1), true, [&]() -> lx::result<void> { return fail; },
        [] {
            LUMEN_CHECK(false);
            return physical_device_list{};
        });
    LUMEN_CHECK(!completed && completed.get_error().code == fail.code);

    probed = list_of({gpu(physical_device_kind::integrated_gpu, 1)});
    const auto selected = lx::gfx::startup_detail::select_device(
        card(1), probed,
        [&](lx::result<void>& restoration) -> lx::result<fake_device> {
            restoration = fail;
            return fake_device{true, {.match = device_match::primary_node}};
        },
        []() -> lx::result<fake_device> {
            LUMEN_CHECK(false);
            return fake_device{};
        });
    LUMEN_CHECK(!selected && selected.get_error().code == fail.code);
}

LUMEN_TEST(device_host_devices_match_their_own_nodes) {
    // On this host's Vulkan: every device that reports a primary node is chosen for it.
    // Vacuous without such a device (lavapipe has none).
    const physical_device_list l = lx::gfx::device_selector::probe_devices();
    LUMEN_CHECK(l.count <= lx::gfx::k_max_physical_devices);
    for (unsigned i = 0; i < l.count; ++i) {
        const physical_device_desc& d = l.devices[i];
        if (!d.has_drm || !d.primary.present)
            continue;
        const auto c = lx::gfx::choose_physical_device(l, d.primary);
        LUMEN_CHECK(c.match == device_match::primary_node);
        LUMEN_CHECK(l.devices[c.index].primary.minor == d.primary.minor);
    }
}

int main(int argc, char** argv) { return lumen_test::run_all(argc, argv); }
