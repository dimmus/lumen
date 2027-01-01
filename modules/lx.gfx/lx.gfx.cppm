module;

#ifdef LUMEN_HAS_VULKAN
#include <vulkan/vulkan.h>
#endif
#include <stdlib.h>
#include <stdint.h>

import lx.foundation;
import lx.runtime;

export module lx.gfx;

import std;

export import :damage;
export import :color;
export import :primitives;
export import :dmabuf;
export import :syncobj;
export import :drm_timeline;
export import :fence_deadline;
export import :semaphore_pool;
export import :import_cache;
export import :headless;
export import :renderer;
export import :vk_renderer;
export import :cpu_renderer;
export import :gl_renderer;
export import :gl_capture;
export import :atlas;
export import :ui_cpu;
export import :ui_gl;
export import :ui_vk;
export import :swapchain;

export namespace lx::gfx {

enum class gpu_tier { discrete, integrated, embedded };

/// A DRM device node as the numbers of its dev_t: the card the compositor scans out on
/// (`major`/`minor` of its `st_rdev`). It is how the Vulkan device behind the card is found
/// without a DRM or Vulkan type crossing into lx.gfx. `present` false: no card (headless,
/// nested, virtual outputs).
struct drm_node {
    bool present = false;
    unsigned major = 0;
    unsigned minor = 0;
};

/// `VkPhysicalDeviceType`, numbered the same, as a plain value.
enum class physical_device_kind : unsigned char {
    other = 0,
    integrated_gpu = 1,
    discrete_gpu = 2,
    virtual_gpu = 3,
    cpu = 4,
};

/// Discrete for a discrete GPU; integrated otherwise (an integrated GPU, a guest's virtual
/// GPU, a software rasterizer). What the present mode follows.
[[nodiscard]] constexpr gpu_tier tier_of(physical_device_kind kind) {
    return kind == physical_device_kind::discrete_gpu ? gpu_tier::discrete
                                                      : gpu_tier::integrated;
}

/// How `choose_physical_device` found its device.
enum class device_match : unsigned char {
    /// The device's primary node (VK_EXT_physical_device_drm) is the card.
    primary_node,
    /// The device's render node is the node given (a render node named as the card).
    render_node,
    /// No card to match: the first hardware device.
    no_card,
    /// No device reports its DRM nodes (VK_EXT_physical_device_drm missing everywhere):
    /// the first hardware device, as before matching existed.
    no_extension,
    /// Devices report their nodes and none is the card — a display-only card (simpledrm,
    /// evdi, vkms) or a GPU without a Vulkan driver: the first hardware device, which then
    /// composites for another GPU's scanout.
    no_match,
};

[[nodiscard]] constexpr const char* device_match_name(device_match m) {
    switch (m) {
    case device_match::primary_node: return "primary node";
    case device_match::render_node: return "render node";
    case device_match::no_card: return "no card";
    case device_match::no_extension: return "VK_EXT_physical_device_drm missing";
    case device_match::no_match: return "no device owns the card";
    }
    return "?";
}

/// One Vulkan physical device as the selector sees it, in plain values.
struct physical_device_desc {
    physical_device_kind kind = physical_device_kind::other;
    /// VK_EXT_physical_device_drm is supported: the node fields below are meaningful.
    bool has_drm = false;
    /// `VkPhysicalDeviceDrmPropertiesEXT` — `present` mirrors `hasPrimary` / `hasRender`.
    drm_node primary{};
    drm_node render{};
};

inline constexpr unsigned k_max_physical_devices = 8;

/// Physical devices in enumeration order (at most `k_max_physical_devices`).
struct physical_device_list {
    physical_device_desc devices[k_max_physical_devices]{};
    unsigned count = 0;
};

struct device_choice {
    /// Into the list; 0 for an empty list (check `count`).
    unsigned index = 0;
    device_match match = device_match::no_card;
};

/// Pure: the device behind `card` — the one whose primary node is the card, else whose
/// render node is. Without a match, the first device that is not a software rasterizer
/// (the first device when every one is). A hybrid laptop's panel is on the integrated GPU
/// while the loader often lists the discrete one first; compositing there would put every
/// frame across PCIe and make client dma-bufs foreign to the scanout device.
[[nodiscard]] device_choice choose_physical_device(const physical_device_list& list,
                                                   drm_node card);

struct device_info {
    gpu_tier tier = gpu_tier::integrated;
    const char* device_name = "";
    bool supports_dmabuf_import = false;
    bool supports_timeline_semaphore = false;
    /// VK_KHR_external_semaphore_fd — required to export a frame's completion as a
    /// sync_file, which is what lets present stop blocking the render thread.
    bool supports_external_semaphore_fd = false;
    /// VK_EXT_image_drm_format_modifier — required to import tiled client buffers.
    bool supports_drm_format_modifier = false;
    /// VK_EXT_external_memory_dma_buf — required to export a scanout target.
    bool supports_dmabuf_export = false;
    /// VK_EXT_queue_family_foreign — lets imported client buffers be acquired from the
    /// foreign queue family instead of an unsynchronised layout transition.
    bool supports_queue_family_foreign = false;
    /// VK_EXT_host_image_copy with its feature enabled: uploads may write images from the
    /// host (`host_image_copier`) instead of through a staging buffer and a queue copy.
    bool supports_host_image_copy = false;
    /// VK_EXT_memory_budget: `device::memory_budget` reports the driver's budget.
    bool supports_memory_budget = false;
    /// VK_EXT_memory_priority with its feature enabled: scanout targets and the linear
    /// intermediates are allocated at the highest priority, so an oversubscribed GPU evicts
    /// client textures (or another process's memory) before the frames being shown.
    bool supports_memory_priority = false;
    /// `VK_PHYSICAL_DEVICE_TYPE_CPU` — the "GPU" is a software rasterizer (llvmpipe,
    /// SwiftShader). Vulkan still works, but every composite is CPU work reached through
    /// an upload and a tiling pass, so the present path should prefer `cpu_compositor`.
    bool is_software_rasterizer = false;
    /// Input to `device::create`: the card to match the physical device to (`select_best`).
    /// Kept, so device recovery re-selects for the same card.
    drm_node card{};
    /// How the physical device was matched to `card`, and that device's own nodes
    /// (`present` false without VK_EXT_physical_device_drm).
    device_match match = device_match::no_card;
    drm_node primary_node{};
    drm_node render_node{};
};

/// Device-local memory (every DEVICE_LOCAL heap) as VK_EXT_memory_budget reports it: what
/// this process uses and what the driver suggests it may use (other processes' use and the
/// heap size taken into account). Zero without the extension.
struct device_memory_budget {
    std::uint64_t used_bytes = 0;
    std::uint64_t budget_bytes = 0;
};

class device_selector;

class device {
public:
    device() = default;
    ~device();

    device(const device&) = delete;
    device& operator=(const device&) = delete;
    device(device&& other) noexcept;
    device& operator=(device&& other) noexcept;

    [[nodiscard]] static lx::result<device> create(device_info info);

    [[nodiscard]] device_info info() const;
    [[nodiscard]] dmabuf_importer& dmabuf();
    [[nodiscard]] dmabuf_exporter& exporter();
    [[nodiscard]] syncobj_bridge& syncobj();

    /// Opaque Vulkan handles for renderer partitions. Null on the headless device.
    [[nodiscard]] void* vk_device() const;
    [[nodiscard]] void* vk_physical_device() const;
    [[nodiscard]] void* vk_queue() const;
    [[nodiscard]] void* vk_command_pool() const;
    [[nodiscard]] unsigned queue_family() const;

    /// Handles bundled for the renderer partition.
    [[nodiscard]] vk_context context() const;

    /// The device-local budget now (a driver query: once a second, not per frame). The
    /// thread that owns the device (render in the compositor).
    [[nodiscard]] device_memory_budget memory_budget() const;

private:
    friend class device_selector;
    [[nodiscard]] static lx::result<device> create_impl(device_info info,
                                                        lx::result<void>* restoration);
#ifdef LUMEN_HAS_VULKAN
    void destroy_vulkan();
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice vk_device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
#endif
    /// Owned copy of `VkPhysicalDeviceProperties::deviceName`. `info_.device_name` points
    /// here, so both move operations must re-point it at the destination's own buffer.
    char device_name_[256]{};
    unsigned queue_family_ = 0;
    device_info info_{};
    dmabuf_importer dmabuf_{nullptr, nullptr};
    dmabuf_exporter exporter_{nullptr, nullptr};
    syncobj_bridge syncobj_{nullptr, -1};
};

/// Query the already selected Vulkan physical device on the setup thread.
[[nodiscard]] render_device_metadata query_render_device_metadata(const device& selected);

class device_selector {
public:
    /// A Vulkan device on the physical device behind `card` (`choose_physical_device`),
    /// else the headless bookkeeping device.
    [[nodiscard]] static lx::result<device> select_best(drm_node card = {});
    /// Automatic KMS startup only, before compositor helpers are launched. Try to omit
    /// software ICDs if the probe found hardware on `card`; otherwise use `select_best`.
    /// A loader-policy restoration error is fatal to startup, not a reason to retry.
    [[nodiscard]] static lx::result<device> select_for_startup(drm_node card,
                                                               const physical_device_list& probed);
    /// The tier of the device `choose_physical_device` picks from `devices` for `card`;
    /// integrated when there is none. From the device's type, not from which /dev/dri
    /// nodes exist: card1 is commonly the only GPU (simpledrm took card0).
    [[nodiscard]] static gpu_tier probe_tier(const physical_device_list& devices,
                                             drm_node card);
    /// The physical devices Vulkan exposes, described for `choose_physical_device`.
    /// Creates and destroys an instance only — no logical device, so a software ICD never
    /// builds its JIT or worker threads just to be asked. `select_best` creates a lavapipe
    /// device for about 28 MB of heap; a caller that would not composite with it should
    /// not pay that to find out. Empty without Vulkan.
    [[nodiscard]] static physical_device_list probe_devices();
};

/// While alive, the Vulkan loader skips software drivers (`VK_LOADER_DRIVERS_DISABLE`), for
/// `device_selector::probe_devices` asked whether hardware Vulkan exists: a software
/// rasterizer cannot be its answer, and
/// loading one is most of the probe's cost (lavapipe initialises LLVM: about 15 of 20 ms on
/// a VM). Left alone when the environment already chooses drivers. It edits the process
/// environment: create and destroy it while no other thread can write the environment, and
/// create no Vulkan instance under it that outlives it.
class hardware_probe_scope {
public:
    hardware_probe_scope();
    ~hardware_probe_scope();
    hardware_probe_scope(const hardware_probe_scope&) = delete;
    hardware_probe_scope& operator=(const hardware_probe_scope&) = delete;

private:
    bool set_ = false;
};

/// Compositor startup only. Apply beside no other threads, then restore after joining the
/// probe or immediately after vkCreateInstance, before logical-device creation or helpers.
/// Unlike the library probe scope, this extends an existing DISABLE list.
class startup_driver_filter {
public:
    startup_driver_filter();
    ~startup_driver_filter();
    startup_driver_filter(const startup_driver_filter&) = delete;
    startup_driver_filter& operator=(const startup_driver_filter&) = delete;

    [[nodiscard]] lx::result<void> restore();
    /// Restore after the async probe; true if `probed` was replaced by an ordinary probe.
    [[nodiscard]] lx::result<bool> complete_probe(physical_device_list& probed, drm_node card);

private:
    friend class device;
    std::optional<std::string> previous_disable_;
    bool active_ = false;
};

class device_recovery {
public:
    explicit device_recovery(device& dev);

    [[nodiscard]] lx::result<void> handle_device_lost();
    [[nodiscard]] bool needs_recovery() const;

private:
    device* device_ = nullptr;
    bool needs_recovery_ = false;
};

} // namespace lx::gfx

module :private;

#include "vulkan_startup.hpp"

#ifdef LUMEN_HAS_VULKAN
void lx::gfx::device::destroy_vulkan() {
    if (vk_device_ != VK_NULL_HANDLE) {
        if (command_pool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(vk_device_, command_pool_, nullptr);
            command_pool_ = VK_NULL_HANDLE;
        }
        queue_ = VK_NULL_HANDLE;
        vkDestroyDevice(vk_device_, nullptr);
        vk_device_ = VK_NULL_HANDLE;
    }
    physical_ = VK_NULL_HANDLE;
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}
#endif

lx::gfx::device::~device() {
#ifdef LUMEN_HAS_VULKAN
    destroy_vulkan();
#endif
}

lx::gfx::device::device(device&& other) noexcept
    : queue_family_{other.queue_family_}, info_{other.info_}, dmabuf_{other.dmabuf_},
      exporter_{other.exporter_}, syncobj_{other.syncobj_} {
#ifdef LUMEN_HAS_VULKAN
    instance_ = other.instance_;
    physical_ = other.physical_;
    vk_device_ = other.vk_device_;
    queue_ = other.queue_;
    command_pool_ = other.command_pool_;
    other.instance_ = VK_NULL_HANDLE;
    other.physical_ = VK_NULL_HANDLE;
    other.vk_device_ = VK_NULL_HANDLE;
    other.queue_ = VK_NULL_HANDLE;
    other.command_pool_ = VK_NULL_HANDLE;
#endif
    std::memcpy(device_name_, other.device_name_, sizeof(device_name_));
    if (info_.device_name == other.device_name_)
        info_.device_name = device_name_;
    other.dmabuf_ = dmabuf_importer{nullptr, nullptr};
    other.exporter_ = dmabuf_exporter{nullptr, nullptr};
    other.syncobj_ = syncobj_bridge{nullptr, -1};
    other.queue_family_ = 0;
    other.info_ = {};
    other.device_name_[0] = '\0';
}

lx::gfx::device& lx::gfx::device::operator=(device&& other) noexcept {
    if (this == &other)
        return *this;
#ifdef LUMEN_HAS_VULKAN
    destroy_vulkan();
    instance_ = other.instance_;
    physical_ = other.physical_;
    vk_device_ = other.vk_device_;
    queue_ = other.queue_;
    command_pool_ = other.command_pool_;
    other.instance_ = VK_NULL_HANDLE;
    other.physical_ = VK_NULL_HANDLE;
    other.vk_device_ = VK_NULL_HANDLE;
    other.queue_ = VK_NULL_HANDLE;
    other.command_pool_ = VK_NULL_HANDLE;
#endif
    queue_family_ = other.queue_family_;
    info_ = other.info_;
    dmabuf_ = other.dmabuf_;
    exporter_ = other.exporter_;
    syncobj_ = other.syncobj_;
    std::memcpy(device_name_, other.device_name_, sizeof(device_name_));
    if (info_.device_name == other.device_name_)
        info_.device_name = device_name_;
    other.dmabuf_ = dmabuf_importer{nullptr, nullptr};
    other.exporter_ = dmabuf_exporter{nullptr, nullptr};
    other.syncobj_ = syncobj_bridge{nullptr, -1};
    other.queue_family_ = 0;
    other.info_ = {};
    other.device_name_[0] = '\0';
    return *this;
}

#ifdef LUMEN_HAS_VULKAN
namespace {

/// Prefer a graphics+transfer family; queue family 0 is not guaranteed to be one.
int lx_gfx_pick_graphics_family(VkPhysicalDevice phys) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &count, nullptr);
    if (count == 0)
        return -1;
    if (count > 16)
        count = 16;
    VkQueueFamilyProperties families[16]{};
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &count, families);
    for (uint32_t i = 0; i < count; ++i) {
        if (families[i].queueCount > 0 && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            return static_cast<int>(i);
    }
    return -1;
}

/// Lumen's Vulkan floor (ADR-004 D4): dynamic rendering, synchronization2 and timeline
/// semaphores are core and always enabled. A device below it is not listed — to the
/// selector it does not exist, so `present_backend::automatic` falls to GL on it.
constexpr uint32_t k_vulkan_api_floor = VK_API_VERSION_1_3;

/// The device's type and, with VK_EXT_physical_device_drm, its DRM nodes.
lx::gfx::physical_device_desc lx_gfx_describe(VkPhysicalDevice phys) {
    static_assert(static_cast<int>(lx::gfx::physical_device_kind::other) ==
                  VK_PHYSICAL_DEVICE_TYPE_OTHER);
    static_assert(static_cast<int>(lx::gfx::physical_device_kind::integrated_gpu) ==
                  VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    static_assert(static_cast<int>(lx::gfx::physical_device_kind::discrete_gpu) ==
                  VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
    static_assert(static_cast<int>(lx::gfx::physical_device_kind::virtual_gpu) ==
                  VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU);
    static_assert(static_cast<int>(lx::gfx::physical_device_kind::cpu) ==
                  VK_PHYSICAL_DEVICE_TYPE_CPU);
    lx::gfx::physical_device_desc d{};
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(phys, &props);
    if (props.deviceType <= VK_PHYSICAL_DEVICE_TYPE_CPU)
        d.kind = static_cast<lx::gfx::physical_device_kind>(props.deviceType);

    uint32_t ext_count = 0;
    if (vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, nullptr) != VK_SUCCESS)
        return d;
    std::vector<VkExtensionProperties> exts(ext_count);
    if (ext_count > 0 &&
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, exts.data()) < 0)
        return d;
    exts.resize(ext_count);
    if (!std::ranges::any_of(exts, [](const VkExtensionProperties& p) {
            return std::strcmp(p.extensionName, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME) == 0;
        }))
        return d;

    VkPhysicalDeviceDrmPropertiesEXT drm{};
    drm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &drm;
    vkGetPhysicalDeviceProperties2(phys, &props2);
    d.has_drm = true;
    d.primary = {drm.hasPrimary == VK_TRUE, static_cast<unsigned>(drm.primaryMajor),
                 static_cast<unsigned>(drm.primaryMinor)};
    d.render = {drm.hasRender == VK_TRUE, static_cast<unsigned>(drm.renderMajor),
                static_cast<unsigned>(drm.renderMinor)};
    return d;
}

/// The instance's physical devices at `k_vulkan_api_floor` or above, in enumeration order,
/// at most `k_max_physical_devices`, with `list` describing each.
void lx_gfx_enumerate(VkInstance instance,
                      VkPhysicalDevice (&devices)[lx::gfx::k_max_physical_devices],
                      lx::gfx::physical_device_list& list) {
    uint32_t n = lx::gfx::k_max_physical_devices;
    const VkResult r = vkEnumeratePhysicalDevices(instance, &n, devices);
    list.count = 0;
    if (r != VK_SUCCESS && r != VK_INCOMPLETE)
        return;
    for (uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(devices[i], &props);
        if (props.apiVersion < k_vulkan_api_floor)
            continue;
        devices[list.count] = devices[i];
        list.devices[list.count++] = lx_gfx_describe(devices[i]);
    }
}

} // namespace
#endif

lx::gfx::device_choice lx::gfx::choose_physical_device(const physical_device_list& list,
                                                       drm_node card) {
    const std::span devices{list.devices, std::min(list.count, k_max_physical_devices)};
    const auto is = [&card](const drm_node& n) {
        return n.present && n.major == card.major && n.minor == card.minor;
    };
    device_choice choice{};
    if (card.present) {
        for (unsigned i = 0; i < devices.size(); ++i)
            if (devices[i].has_drm && is(devices[i].primary))
                return {i, device_match::primary_node};
        for (unsigned i = 0; i < devices.size(); ++i)
            if (devices[i].has_drm && is(devices[i].render))
                return {i, device_match::render_node};
        const bool any_drm =
            std::ranges::any_of(devices, [](const physical_device_desc& d) { return d.has_drm; });
        choice.match = any_drm ? device_match::no_match : device_match::no_extension;
    }
    for (unsigned i = 0; i < devices.size(); ++i) {
        if (devices[i].kind != physical_device_kind::cpu) {
            choice.index = i;
            break;
        }
    }
    return choice;
}

lx::result<lx::gfx::device> lx::gfx::device::create(device_info info) {
    return create_impl(info, nullptr);
}

lx::result<lx::gfx::device>
lx::gfx::device::create_impl(device_info info, [[maybe_unused]] lx::result<void>* restoration) {
    device d;
    d.info_ = info;

#ifdef LUMEN_HAS_VULKAN
    if (info.supports_dmabuf_import) {
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "lumen";
        app.applicationVersion = VK_MAKE_VERSION(0, 3, 0);
        app.pEngineName = "lumen";
        app.engineVersion = VK_MAKE_VERSION(0, 3, 0);
        app.apiVersion = k_vulkan_api_floor;

        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app;

        VkInstance instance = VK_NULL_HANDLE;
        VkResult created;
        if (restoration) {
            startup_driver_filter filter;
            if (!filter.active_)
                return lx::make_error(lx::vulkan_err::unsupported,
                                      "hardware ICD filter not applied");
            created = vkCreateInstance(&ici, nullptr, &instance);
            // The loader owns the discovered ICDs per instance. Restore before vkCreateDevice.
            *restoration = filter.restore();
        } else {
            created = vkCreateInstance(&ici, nullptr, &instance);
        }
        if (created == VK_SUCCESS)
            d.instance_ = instance; // Also own it on the restoration-error path.
        if (restoration && !*restoration)
            return restoration->get_error();
        if (created != VK_SUCCESS)
            return lx::make_error(lx::vulkan_err::device_lost, "vkCreateInstance failed");

        // The physical device behind the scanout card: composite where the frame is
        // shown, and import client dma-bufs on the device that will scan them out.
        VkPhysicalDevice devices[k_max_physical_devices]{};
        physical_device_list described{};
        lx_gfx_enumerate(instance, devices, described);
        if (described.count == 0) {
            d.destroy_vulkan();
            return lx::make_error(lx::vulkan_err::unsupported,
                                  "no Vulkan 1.3 physical device");
        }
        const device_choice choice = choose_physical_device(described, info.card);
        const physical_device_desc& chosen = described.devices[choice.index];
        if (restoration && (!startup_detail::matches_drm_node(choice.match) ||
                            chosen.kind == physical_device_kind::cpu))
            return lx::make_error(lx::vulkan_err::unsupported,
                                  "filtered instance has no hardware Vulkan device for the card");
        VkPhysicalDevice phys = devices[choice.index];
        d.physical_ = phys;
        d.info_.match = choice.match;
        d.info_.primary_node = chosen.primary;
        d.info_.render_node = chosen.render;
        d.info_.tier = tier_of(chosen.kind);

        const int family = lx_gfx_pick_graphics_family(phys);
        if (family < 0) {
            d.destroy_vulkan();
            return lx::make_error(lx::vulkan_err::device_lost, "no graphics queue family");
        }
        d.queue_family_ = static_cast<unsigned>(family);

        // dmabuf import/export is only real when the external-memory extensions are
        // present; without them the compositor must fall back to the headless path
        // rather than silently importing nothing.
        uint32_t ext_count = 0;
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, nullptr);
        VkExtensionProperties ext_props[512]{};
        if (ext_count > 512)
            ext_count = 512;
        if (ext_count > 0)
            vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, ext_props);

        const std::span exts{ext_props, ext_count};
        const auto has = [&](const char* name) {
            return std::ranges::any_of(exts, [&](const VkExtensionProperties& p) {
                return std::strcmp(p.extensionName, name) == 0;
            });
        };
        const bool has_ext_mem = has(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        const bool has_dmabuf = has(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
        const bool has_modifier = has(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
        const bool has_foreign = has(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
        const bool has_ext_sem_fd = has(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
        const bool has_budget = has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

        if (!has_ext_mem || !has_dmabuf) {
            d.destroy_vulkan();
            return lx::make_error(lx::vulkan_err::import_failed,
                                  "device lacks dma-buf external memory extensions");
        }

        const char* extensions[12]{};
        uint32_t enabled = 0;
        extensions[enabled++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
        extensions[enabled++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
        if (has_modifier)
            extensions[enabled++] = VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME;
        if (has_foreign)
            extensions[enabled++] = VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
        if (has_ext_sem_fd)
            extensions[enabled++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
        if (has_budget)
            extensions[enabled++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;

        float priority = 1.f;
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = d.queue_family_;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;

        // Required features of Vulkan 1.3 (the floor), so enabled without asking: timeline
        // semaphores (the timeline pool, a client swapchain's acquire and release points),
        // dynamic rendering and synchronization2 (every pass and barrier of `:vk_renderer`
        // and `:ui_vk`).
        VkPhysicalDeviceVulkan13Features features13{};
        features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        features13.dynamicRendering = VK_TRUE;
        features13.synchronization2 = VK_TRUE;
        VkPhysicalDeviceVulkan12Features features12{};
        features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        features12.pNext = &features13;
        features12.timelineSemaphore = VK_TRUE;

        // Optional: host image copy (uploads without staging) and memory priority (what is
        // shown survives oversubscription). Each only with its extension and its feature.
        VkPhysicalDeviceHostImageCopyFeaturesEXT host_copy{};
        host_copy.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT;
        VkPhysicalDeviceMemoryPriorityFeaturesEXT priority_features{};
        priority_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PRIORITY_FEATURES_EXT;
        {
            const bool has_host_copy = has(VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME);
            const bool has_priority = has(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
            void* chain = nullptr;
            if (has_priority) {
                priority_features.pNext = chain;
                chain = &priority_features;
            }
            if (has_host_copy) {
                host_copy.pNext = chain;
                chain = &host_copy;
            }
            if (chain) {
                VkPhysicalDeviceFeatures2 query{};
                query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                query.pNext = chain;
                vkGetPhysicalDeviceFeatures2(phys, &query);
            }
            host_copy.pNext = nullptr;
            priority_features.pNext = nullptr;
            chain = nullptr;
            if (has_priority && priority_features.memoryPriority == VK_TRUE) {
                extensions[enabled++] = VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME;
                d.info_.supports_memory_priority = true;
                chain = &priority_features;
            }
            if (has_host_copy && host_copy.hostImageCopy == VK_TRUE) {
                extensions[enabled++] = VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME;
                d.info_.supports_host_image_copy = true;
                host_copy.pNext = chain;
                chain = &host_copy;
            }
            features13.pNext = chain;
        }

        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.pNext = &features12;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = enabled;
        dci.ppEnabledExtensionNames = extensions;

        VkDevice vkdev = VK_NULL_HANDLE;
        if (vkCreateDevice(phys, &dci, nullptr, &vkdev) != VK_SUCCESS) {
            d.destroy_vulkan();
            return lx::make_error(lx::vulkan_err::device_lost, "vkCreateDevice failed");
        }
        d.vk_device_ = vkdev;
        vkGetDeviceQueue(vkdev, d.queue_family_, 0, &d.queue_);

        VkCommandPoolCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = d.queue_family_;
        if (vkCreateCommandPool(vkdev, &cpci, nullptr, &d.command_pool_) != VK_SUCCESS) {
            d.destroy_vulkan();
            return lx::make_error(lx::vulkan_err::device_lost, "vkCreateCommandPool failed");
        }

        d.info_.supports_dmabuf_import = true;
        d.info_.supports_dmabuf_export = true;
        d.info_.supports_drm_format_modifier = has_modifier;
        d.info_.supports_queue_family_foreign = has_foreign;
        d.info_.supports_timeline_semaphore = has_ext_sem_fd;
        d.info_.supports_external_semaphore_fd = has_ext_sem_fd;
        d.info_.supports_memory_budget = has_budget;

        {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(phys, &props);
            d.info_.is_software_rasterizer = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
            // Reporting "vulkan" for every device hides the difference that matters most
            // here — a real GPU versus llvmpipe. `props` is a stack copy, so the name has
            // to be owned rather than pointed at.
            static_assert(sizeof(d.device_name_) >= sizeof(props.deviceName));
            std::memcpy(d.device_name_, props.deviceName, sizeof(props.deviceName));
            d.device_name_[sizeof(d.device_name_) - 1] = '\0';
            if (d.device_name_[0] != '\0')
                d.info_.device_name = d.device_name_;
        }

        if (!d.info_.device_name || d.info_.device_name[0] == '\0')
            d.info_.device_name = "vulkan";
        d.dmabuf_ = dmabuf_importer{static_cast<void*>(vkdev), static_cast<void*>(phys),
                                    has_modifier};
        d.exporter_ = dmabuf_exporter{static_cast<void*>(vkdev), static_cast<void*>(phys)};
        d.syncobj_ = syncobj_bridge{static_cast<void*>(vkdev), -1};
        return d;
    }
#endif

    // Headless-capable device for CI / no-GPU builds (or Vulkan fallback).
    d.info_.supports_dmabuf_import = false;
    d.info_.supports_timeline_semaphore = false;
    d.info_.supports_external_semaphore_fd = false;
    d.info_.supports_dmabuf_export = false;
    d.info_.supports_drm_format_modifier = false;
    d.info_.supports_queue_family_foreign = false;
    d.info_.supports_host_image_copy = false;
    d.info_.supports_memory_budget = false;
    d.info_.supports_memory_priority = false;
    if (!d.info_.device_name || d.info_.device_name[0] == '\0')
        d.info_.device_name = "headless";
    d.dmabuf_ = dmabuf_importer{nullptr, nullptr};
    d.exporter_ = dmabuf_exporter{nullptr, nullptr};
    d.syncobj_ = syncobj_bridge{nullptr, -1};
    return d;
}

lx::gfx::device_info lx::gfx::device::info() const { return info_; }

lx::gfx::render_device_metadata lx::gfx::query_render_device_metadata(const device& selected) {
    render_device_metadata out{};
#ifdef LUMEN_HAS_VULKAN
    const auto physical = static_cast<VkPhysicalDevice>(selected.vk_physical_device());
    if (!physical)
        return out;
    VkPhysicalDeviceDriverProperties driver{};
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &driver;
    vkGetPhysicalDeviceProperties2(physical, &props);
    const auto& p = props.properties;
    out.renderer = p.deviceName;
    if (p.apiVersion)
        out.api_version =
            std::format("{}.{}.{}", VK_API_VERSION_MAJOR(p.apiVersion),
                        VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
    out.userspace_driver = driver.driverName;
    // Vulkan's packed driverVersion is vendor-defined. Only report a known format,
    // rather than decoding an opaque value as though it were a Vulkan API version.
    if (const std::string_view info{driver.driverInfo}; info.starts_with("Mesa "))
        out.driver_version = info.substr(sizeof("Mesa ") - 1);
    switch (p.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        out.acceleration = "software";
        break;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        out.acceleration = "hardware";
        break;
    default:
        break;
    }
#else
    (void)selected;
#endif
    return out;
}
lx::gfx::dmabuf_importer& lx::gfx::device::dmabuf() { return dmabuf_; }
lx::gfx::dmabuf_exporter& lx::gfx::device::exporter() { return exporter_; }
lx::gfx::syncobj_bridge& lx::gfx::device::syncobj() { return syncobj_; }

unsigned lx::gfx::device::queue_family() const { return queue_family_; }

#ifdef LUMEN_HAS_VULKAN
void* lx::gfx::device::vk_device() const { return static_cast<void*>(vk_device_); }
void* lx::gfx::device::vk_physical_device() const { return static_cast<void*>(physical_); }
void* lx::gfx::device::vk_queue() const { return static_cast<void*>(queue_); }
void* lx::gfx::device::vk_command_pool() const { return static_cast<void*>(command_pool_); }
#else
void* lx::gfx::device::vk_device() const { return nullptr; }
void* lx::gfx::device::vk_physical_device() const { return nullptr; }
void* lx::gfx::device::vk_queue() const { return nullptr; }
void* lx::gfx::device::vk_command_pool() const { return nullptr; }
#endif

lx::gfx::vk_context lx::gfx::device::context() const {
    vk_context ctx{};
    ctx.device = vk_device();
    ctx.physical_device = vk_physical_device();
    ctx.queue = vk_queue();
    ctx.command_pool = vk_command_pool();
    ctx.queue_family = queue_family_;
    ctx.supports_queue_family_foreign = info_.supports_queue_family_foreign;
    ctx.supports_external_semaphore_fd = info_.supports_external_semaphore_fd;
    ctx.supports_host_image_copy = info_.supports_host_image_copy;
    ctx.supports_memory_priority = info_.supports_memory_priority;
    return ctx;
}

lx::gfx::device_memory_budget lx::gfx::device::memory_budget() const {
    device_memory_budget b{};
#ifdef LUMEN_HAS_VULKAN
    if (!physical_ || !info_.supports_memory_budget)
        return b;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    props.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(physical_, &props);
    const VkPhysicalDeviceMemoryProperties& m = props.memoryProperties;
    for (uint32_t h = 0; h < m.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; ++h) {
        if (!(m.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))
            continue;
        b.used_bytes += budget.heapUsage[h];
        b.budget_bytes += budget.heapBudget[h];
    }
#endif
    return b;
}

lx::result<lx::gfx::device> lx::gfx::device_selector::select_best(drm_node card) {
    device_info info{};
    info.card = card;
#ifdef LUMEN_HAS_VULKAN
    info.device_name = "vulkan";
    info.supports_dmabuf_import = true;
    if (auto vulkan = device::create(info); vulkan)
        return vulkan;
#endif
    // Headless bookkeeping device — compositor start must succeed without a GPU.
    info.device_name = "headless";
    info.supports_dmabuf_import = false;
    return device::create(info);
}

lx::result<lx::gfx::device>
lx::gfx::device_selector::select_for_startup(drm_node card, const physical_device_list& probed) {
#ifdef LUMEN_HAS_VULKAN
    return startup_detail::select_device(
        card, probed,
        [card](lx::result<void>& restoration) {
            device_info info{};
            info.card = card;
            info.device_name = "vulkan";
            info.supports_dmabuf_import = true;
            return device::create_impl(info, &restoration);
        },
        [card] { return select_best(card); });
#else
    (void)probed;
    return select_best(card);
#endif
}

lx::gfx::hardware_probe_scope::hardware_probe_scope() {
    if (std::getenv("VK_LOADER_DRIVERS_DISABLE") || std::getenv("VK_LOADER_DRIVERS_SELECT") ||
        std::getenv("VK_DRIVER_FILES") || std::getenv("VK_ICD_FILENAMES") ||
        std::getenv("VK_ADD_DRIVER_FILES"))
        return;
    // Mesa's lavapipe and Google's SwiftShader, matched on their manifest names.
    set_ = ::setenv("VK_LOADER_DRIVERS_DISABLE", "*lvp_icd*,*swiftshader*", 0) == 0;
}

lx::gfx::hardware_probe_scope::~hardware_probe_scope() {
    if (set_)
        ::unsetenv("VK_LOADER_DRIVERS_DISABLE");
}

lx::gfx::startup_driver_filter::startup_driver_filter() {
#ifdef LUMEN_HAS_VULKAN
    if (std::getenv("VK_LOADER_DRIVERS_SELECT") || std::getenv("VK_DRIVER_FILES") ||
        std::getenv("VK_ICD_FILENAMES") || std::getenv("VK_ADD_DRIVER_FILES"))
        return;
    constexpr const char* disable = "VK_LOADER_DRIVERS_DISABLE";
    constexpr const char* software = "*lvp_icd*,*swiftshader*";
    if (const char* previous = std::getenv(disable)) {
        previous_disable_.emplace(previous);
        std::string combined = *previous_disable_;
        if (!combined.empty())
            combined += ',';
        combined += software;
        active_ = ::setenv(disable, combined.c_str(), 1) == 0;
    } else {
        active_ = ::setenv(disable, software, 1) == 0;
    }
#endif
}

lx::gfx::startup_driver_filter::~startup_driver_filter() {
    // If the checked restore failed, try once more before releasing the guard. Never
    // let the process continue with a temporary loader policy if the retry also fails.
    if (active_ && !restore())
        std::terminate();
}

lx::result<void> lx::gfx::startup_driver_filter::restore() {
    if (!active_)
        return {};
    constexpr const char* disable = "VK_LOADER_DRIVERS_DISABLE";
    const int rc =
        previous_disable_ ? ::setenv(disable, previous_disable_->c_str(), 1) : ::unsetenv(disable);
    if (rc != 0)
        return lx::make_error(lx::vulkan_err::out_of_memory,
                              "could not restore VK_LOADER_DRIVERS_DISABLE");
    active_ = false;
    return {};
}

lx::result<bool> lx::gfx::startup_driver_filter::complete_probe(physical_device_list& probed,
                                                                drm_node card) {
    return startup_detail::complete_probe(
        probed, card, active_ && previous_disable_.has_value(), [this] { return restore(); },
        [] { return device_selector::probe_devices(); });
}

lx::gfx::physical_device_list lx::gfx::device_selector::probe_devices() {
    physical_device_list list{};
#ifdef LUMEN_HAS_VULKAN
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "lumen";
    app.apiVersion = k_vulkan_api_floor;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS)
        return list;
    VkPhysicalDevice devices[k_max_physical_devices]{};
    lx_gfx_enumerate(instance, devices, list);
    vkDestroyInstance(instance, nullptr);
#endif
    return list;
}

lx::gfx::gpu_tier lx::gfx::device_selector::probe_tier(const physical_device_list& devices,
                                                       drm_node card) {
    if (devices.count == 0)
        return gpu_tier::integrated;
    return tier_of(devices.devices[choose_physical_device(devices, card).index].kind);
}

lx::gfx::device_recovery::device_recovery(device& dev) : device_{&dev} {}

lx::result<void> lx::gfx::device_recovery::handle_device_lost() {
#ifdef LUMEN_HAS_VULKAN
    needs_recovery_ = true;
    if (auto next = device_selector::select_best(device_->info().card); next) {
        *device_ = std::move(next).value();
        needs_recovery_ = false;
        return {};
    }
    return lx::make_error(lx::vulkan_err::device_lost, "device recovery failed");
#else
    return lx::not_implemented("lx::gfx::device_recovery::handle_device_lost");
#endif
}

bool lx::gfx::device_recovery::needs_recovery() const { return needs_recovery_; }
