#pragma once

// Internal startup selection shared with test_device_select. Include after lx.gfx's
// device declarations (or import). Callbacks let tests exercise fallback without a GPU.
namespace lx::gfx::startup_detail {
namespace {

[[nodiscard, maybe_unused]] constexpr bool matches_drm_node(device_match match) {
    return match == device_match::primary_node || match == device_match::render_node;
}

template <typename Restore, typename Probe>
[[nodiscard]] lx::result<bool> complete_probe(physical_device_list& probed, drm_node card,
                                              bool extended_existing, Restore restore,
                                              Probe probe) {
    if (auto restored = restore(); !restored)
        return restored.get_error();
    // A caller-provided DISABLE previously bypassed filtering entirely. If extending it
    // hid the only usable hardware, recover the old discovery under the restored policy.
    if (!extended_existing ||
        (probed.count > 0 && probed.devices[choose_physical_device(probed, card).index].kind !=
                                 physical_device_kind::cpu))
        return false;
    probed = probe();
    return true;
}

template <typename CreateFiltered, typename SelectBest>
[[nodiscard]] auto select_device(drm_node card, const physical_device_list& probed,
                                 CreateFiltered create_filtered, SelectBest select_best) {
    if (card.present && probed.count > 0) {
        const device_choice choice = choose_physical_device(probed, card);
        if (matches_drm_node(choice.match) &&
            probed.devices[choice.index].kind != physical_device_kind::cpu) {
            lx::result<void> restoration{};
            auto candidate = create_filtered(restoration);
            if (!restoration)
                return decltype(candidate){restoration.get_error()};
            if (candidate && candidate->vk_device()) {
                const device_info info = candidate->info();
                if (!info.is_software_rasterizer && matches_drm_node(info.match))
                    return candidate;
            }
        }
    }
    return select_best();
}

} // namespace
} // namespace lx::gfx::startup_detail
