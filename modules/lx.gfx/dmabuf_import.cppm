module;

#ifdef LUMEN_HAS_VULKAN
#include <vulkan/vulkan.h>
#endif
#include <unistd.h>

import lx.foundation;

export module lx.gfx:dmabuf;

import std;

export namespace lx::gfx {

struct dmabuf_plane {
    lx::unique_fd fd{};
    unsigned offset = 0;
    unsigned stride = 0;
    unsigned long long modifier = 0;
};

/// One row of the importer's capability table: a fourcc the importer can turn into a
/// sampled image on this device, with one modifier to import it through and the plane
/// count that modifier implies. The dmabuf advertisement is derived from these — the
/// compositor may only promise clients what the renderer can actually import.
struct dmabuf_import_format {
    lx::fourcc format = 0;
    unsigned long long modifier = 0;
    unsigned plane_count = 0;
};

struct dmabuf_desc {
    unsigned width = 0;
    unsigned height = 0;
    lx::fourcc format = static_cast<lx::fourcc>(lx::pixel_format::argb8888);
    unsigned plane_count = 0;
    dmabuf_plane planes[4]{};
};

/// DRM_FORMAT_MOD_LINEAR / DRM_FORMAT_MOD_INVALID, mirrored to avoid a drm_fourcc.h
/// dependency in the graphics layer.
inline constexpr unsigned long long modifier_linear = 0ull;
inline constexpr unsigned long long modifier_invalid = 0x00ffffffffffffffull;

struct imported_image {
    unsigned image_id = 0;
    unsigned memory_id = 0;
    unsigned semaphore_id = 0;
    int layout = 0;
    unsigned width = 0;
    unsigned height = 0;
    lx::fourcc format = static_cast<lx::fourcc>(lx::pixel_format::argb8888);
    /// Opaque VkImage / VkDeviceMemory. Declared unconditionally so callers can pass
    /// them across the UI-to-render handoff without Vulkan-conditional code.
    void* vk_image = nullptr;
    void* vk_memory = nullptr;
};

class dmabuf_importer {
public:
    dmabuf_importer() = default;
    dmabuf_importer(void* vk_device, void* vk_physical_device,
                    bool supports_drm_format_modifier = false);

    [[nodiscard]] bool can_import(const dmabuf_desc& desc) const;

    /// Imports `desc` as a sampled Vulkan image. Plane FDs are borrowed: the importer
    /// duplicates them, because a successful Vulkan import consumes the FD it is given.
    [[nodiscard]] lx::result<imported_image> import(const dmabuf_desc& desc);
    void release(imported_image& image);

    void set_allowed_modifiers(const unsigned long long* mods, unsigned count);

    /// The renderer's actual import capability: what this importer can turn into a
    /// sampled image on its device, enumerated once from the driver's per-format DRM
    /// modifier properties (VK_EXT_image_drm_format_modifier) — for NV12 this is the
    /// hardware's X-tiled and linear row set, not a hardcoded pair. The dmabuf
    /// advertisement is derived from this. Without a device or without the extension
    /// it reports the legacy RGB32 linear pair, exactly what was advertised before
    /// this table existed. Not thread-safe: call it once, where the wire table is
    /// built (UI affinity, at global bind time).
    [[nodiscard]] std::span<const dmabuf_import_format> import_formats();

    /// True when this importer talks to a real Vulkan device (as opposed to the
    /// bookkeeping-only soft importer used by headless CI).
    [[nodiscard]] bool is_hardware() const { return device_ != nullptr; }

private:
#ifdef LUMEN_HAS_VULKAN
    [[nodiscard]] lx::result<imported_image> import_vulkan(const dmabuf_desc& desc);
#endif

    static constexpr unsigned k_max_allowed_modifiers = 32;
    static constexpr unsigned k_max_import_formats = 64;
    /// Fetch buffer for one format's modifier list, sized for any real driver (the
    /// two-call count query below reports the true count first; the table's
    /// k_max_import_formats binds before this does).
    static constexpr unsigned k_max_modifiers_per_format = 64;

    void* device_ = nullptr;
    void* physical_device_ = nullptr;
    bool drm_format_modifier_ = false;
    unsigned next_image_id_ = 1;
    std::inplace_vector<unsigned long long, k_max_allowed_modifiers> allowed_modifiers_;
    /// Cached `import_formats()` enumeration (`import_formats_enumerated_` latches the
    /// first call, which may legitimately find nothing before the RGB32 fallback lands).
    dmabuf_import_format import_formats_[k_max_import_formats]{};
    unsigned import_format_count_ = 0;
    bool import_formats_enumerated_ = false;
};

/// The sampled VkFormat an imported dmabuf of `fmt` is created with, as the numeric
/// VK_FORMAT_* value — 0 (= VK_FORMAT_UNDEFINED) when it is not importable. Exposed
/// so the unit test pins every row of this map even in builds without Vulkan.
[[nodiscard]] unsigned vk_format_for_fourcc(lx::fourcc fmt);

/// Export a Vulkan image as a dmabuf FD for DRM scanout (`drmModeAddFB2WithModifiers`).
struct exported_dmabuf {
    lx::unique_fd fd{};
    unsigned width = 0;
    unsigned height = 0;
    unsigned stride = 0;
    unsigned offset = 0;
    lx::fourcc format = static_cast<lx::fourcc>(lx::pixel_format::argb8888);
    unsigned long long modifier = 0;
};

class dmabuf_exporter {
public:
    dmabuf_exporter() = default;
    dmabuf_exporter(void* vk_device, void* vk_physical_device);

    /// Export a Vulkan image whose memory was allocated with an
    /// `VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT` export info. The row pitch and
    /// offset are read back from the driver rather than assumed, because a linear image
    /// is free to pad its rows.
    [[nodiscard]] lx::result<exported_dmabuf> export_image(const imported_image& image);

    [[nodiscard]] bool is_hardware() const { return device_ != nullptr; }

private:
    void* device_ = nullptr;
    void* physical_device_ = nullptr;
};

} // namespace lx::gfx


lx::gfx::dmabuf_importer::dmabuf_importer(void* dev, void* phys, bool drm_format_modifier)
    : device_{dev}, physical_device_{phys}, drm_format_modifier_{drm_format_modifier} {}

bool lx::gfx::dmabuf_importer::can_import(const dmabuf_desc& desc) const {
    if (desc.width == 0 || desc.height == 0 || desc.plane_count == 0 || desc.plane_count > 4)
        return false;
    if (allowed_modifiers_.empty())
        return true;
    return std::ranges::contains(allowed_modifiers_, desc.planes[0].modifier);
}

unsigned lx::gfx::vk_format_for_fourcc(const lx::fourcc fmt) {
    // The VK_FORMAT_* numeric values, kept literal so this compiles (and the test
    // pins it) without Vulkan headers: B8G8R8A8_UNORM 44, R8G8B8A8_UNORM 37,
    // G8_B8R8_2PLANE_420_UNORM 1000156003.
    switch (static_cast<lx::pixel_format>(fmt)) {
    case lx::pixel_format::argb8888:
    case lx::pixel_format::xrgb8888:
        return 44; // VK_FORMAT_B8G8R8A8_UNORM
    case lx::pixel_format::rgba8888:
        return 37; // VK_FORMAT_R8G8B8A8_UNORM
    case lx::pixel_format::nv12:
        return 1000156003; // VK_FORMAT_G8_B8R8_2PLANE_420_UNORM
    default:
        return 0; // VK_FORMAT_UNDEFINED — not importable
    }
}

#ifdef LUMEN_HAS_VULKAN
namespace {

VkFormat fourcc_to_vk_format(lx::fourcc fmt) {
    return static_cast<VkFormat>(lx::gfx::vk_format_for_fourcc(fmt));
}

} // namespace

lx::result<lx::gfx::imported_image> lx::gfx::dmabuf_importer::import_vulkan(
    const dmabuf_desc& desc) {
    auto* vkdev = static_cast<VkDevice>(device_);
    auto* phys = static_cast<VkPhysicalDevice>(physical_device_);
    if (!vkdev || !phys)
        return lx::not_implemented("lx::gfx::dmabuf_importer::import_vulkan");

    const int borrowed_fd = desc.planes[0].fd.get();
    if (borrowed_fd < 0) {
        // A hardware importer with no FD means the protocol layer lost the plane FD on
        // the way here. Reporting success would fabricate an image that samples nothing.
        return lx::make_error(lx::vulkan_err::import_failed, "dmabuf import without a plane fd");
    }

    const VkFormat vk_fmt = fourcc_to_vk_format(desc.format);
    if (vk_fmt == VK_FORMAT_UNDEFINED) {
        return lx::make_error(lx::vulkan_err::import_failed, "unsupported dmabuf format");
    }

    // NV12 (and any other multi-plane format) exists on the wire only as
    // modifier-defined explicit layouts — there is no linear VkImage fallback for it,
    // so a driver stack without VK_EXT_image_drm_format_modifier has no NV12 import
    // at all. `not_implemented`: capability missing, not a malformed buffer.
    if (static_cast<lx::pixel_format>(desc.format) == lx::pixel_format::nv12) {
        if (desc.plane_count != 2) {
            return lx::make_error(lx::vulkan_err::import_failed,
                                  "NV12 dmabuf needs exactly two planes");
        }
        if (!drm_format_modifier_) {
            return lx::not_implemented("lx::gfx::dmabuf_importer::import_vulkan (NV12 needs "
                                       "VK_EXT_image_drm_format_modifier)");
        }
    }

    const unsigned long long modifier = desc.planes[0].modifier;
    const bool implicit_layout = modifier == modifier_linear || modifier == modifier_invalid;
    if (!drm_format_modifier_ && !implicit_layout) {
        return lx::make_error(lx::vulkan_err::import_failed,
                              "tiled dmabuf needs VK_EXT_image_drm_format_modifier");
    }
    if (!drm_format_modifier_ && desc.plane_count > 1) {
        return lx::make_error(lx::vulkan_err::import_failed,
                              "multi-plane dmabuf needs VK_EXT_image_drm_format_modifier");
    }

    VkExternalMemoryImageCreateInfo ext_img{};
    ext_img.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    ext_img.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

    // Multi-plane images are created MUTABLE so the composite pass can make per-plane
    // views (plane 0 R8, plane 1 R8G8) — and MUTABLE under modifier tiling requires
    // the view-format list to declare them (VUID-VkImageCreateInfo-tiling-02353).
    VkImageFormatListCreateInfo view_formats{};
    static constexpr VkFormat nv12_view_formats[] = {VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
                                                     VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM};
    if (static_cast<lx::pixel_format>(desc.format) == lx::pixel_format::nv12) {
        view_formats.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
        view_formats.viewFormatCount = 3;
        view_formats.pViewFormats = nv12_view_formats;
        ext_img.pNext = &view_formats;
    }

    // Explicit layout is mandatory when importing: the exporter already fixed the
    // tiling and per-plane offsets, so the driver must not choose its own.
    VkSubresourceLayout plane_layouts[4]{};
    for (unsigned i = 0; i < desc.plane_count && i < 4; ++i) {
        plane_layouts[i].offset = desc.planes[i].offset;
        plane_layouts[i].rowPitch = desc.planes[i].stride;
    }

    VkImageDrmFormatModifierExplicitCreateInfoEXT mod_info{};
    mod_info.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT;
    mod_info.drmFormatModifier = modifier == modifier_invalid ? modifier_linear : modifier;
    mod_info.drmFormatModifierPlaneCount = desc.plane_count;
    mod_info.pPlaneLayouts = plane_layouts;

    const bool use_modifier = drm_format_modifier_;
    if (use_modifier) {
        if (ext_img.pNext)
            view_formats.pNext = &mod_info; // NV12: ext_img → view_formats → mod_info
        else
            ext_img.pNext = &mod_info;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.pNext = &ext_img;
    ici.flags = desc.plane_count > 1 ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = vk_fmt;
    ici.extent = {desc.width, desc.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = use_modifier ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT
                              : VK_IMAGE_TILING_LINEAR;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(vkdev, &ici, nullptr, &image) != VK_SUCCESS) {
        return lx::make_error(lx::vulkan_err::import_failed, "vkCreateImage failed");
    }

    VkMemoryRequirements reqs{};
    vkGetImageMemoryRequirements(vkdev, image, &reqs);

    // The set of memory types valid for an imported dma-buf comes from the driver, not
    // from a DEVICE_LOCAL guess — intersect it with the image's requirements.
    uint32_t type_bits = reqs.memoryTypeBits;
    if (auto get_fd_props = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(
            vkGetDeviceProcAddr(vkdev, "vkGetMemoryFdPropertiesKHR"))) {
        VkMemoryFdPropertiesKHR fd_props{};
        fd_props.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR;
        if (get_fd_props(vkdev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, borrowed_fd,
                         &fd_props) == VK_SUCCESS) {
            type_bits &= fd_props.memoryTypeBits;
        }
    }
    if (type_bits == 0) {
        vkDestroyImage(vkdev, image, nullptr);
        return lx::make_error(lx::vulkan_err::import_failed, "no memory type accepts this dmabuf");
    }

    uint32_t type_index = 0;
    for (uint32_t i = 0; i < 32; ++i) {
        if (type_bits & (1u << i)) {
            type_index = i;
            break;
        }
    }

    // A successful import consumes the FD, but the buffer entry keeps ownership so the
    // same client buffer can be re-imported after a cache eviction.
    const int owned_fd = ::dup(borrowed_fd);
    if (owned_fd < 0) {
        vkDestroyImage(vkdev, image, nullptr);
        return lx::make_error(lx::vulkan_err::import_failed, "dup of dmabuf fd failed");
    }

    VkImportMemoryFdInfoKHR import_info{};
    import_info.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
    import_info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    import_info.fd = owned_fd;

    // dma-buf image imports must be dedicated allocations.
    VkMemoryDedicatedAllocateInfo dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = image;
    dedicated.pNext = &import_info;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &dedicated;
    mai.allocationSize = reqs.size;
    mai.memoryTypeIndex = type_index;

    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(vkdev, &mai, nullptr, &memory) != VK_SUCCESS) {
        ::close(owned_fd);
        vkDestroyImage(vkdev, image, nullptr);
        return lx::make_error(lx::vulkan_err::import_failed, "vkAllocateMemory failed");
    }

    if (vkBindImageMemory(vkdev, image, memory, 0) != VK_SUCCESS) {
        vkFreeMemory(vkdev, memory, nullptr);
        vkDestroyImage(vkdev, image, nullptr);
        return lx::make_error(lx::vulkan_err::import_failed, "vkBindImageMemory failed");
    }

    imported_image out{};
    out.image_id = next_image_id_++;
    out.memory_id = out.image_id;
    out.width = desc.width;
    out.height = desc.height;
    out.format = desc.format;
    out.vk_image = image;
    out.vk_memory = memory;
    return out;
}
#endif

lx::result<lx::gfx::imported_image> lx::gfx::dmabuf_importer::import(const dmabuf_desc& desc) {
    if (!can_import(desc)) {
        return lx::make_error(lx::vulkan_err::import_failed, "invalid dmabuf desc");
    }

#ifdef LUMEN_HAS_VULKAN
    if (device_)
        return import_vulkan(desc);
#endif

    // Soft import: bookkeeping identity only, for headless CI where no GPU exists.
    imported_image image{};
    image.image_id = next_image_id_++;
    if (image.image_id == 0)
        image.image_id = next_image_id_++;
    image.memory_id = image.image_id;
    image.width = desc.width;
    image.height = desc.height;
    image.format = desc.format;
    return image;
}

void lx::gfx::dmabuf_importer::release(imported_image& img) {
#ifdef LUMEN_HAS_VULKAN
    if (device_ && img.vk_image) {
        auto* vkdev = static_cast<VkDevice>(device_);
        vkDestroyImage(vkdev, static_cast<VkImage>(img.vk_image), nullptr);
        if (img.vk_memory)
            vkFreeMemory(vkdev, static_cast<VkDeviceMemory>(img.vk_memory), nullptr);
    }
#endif
    img = {};
}

void lx::gfx::dmabuf_importer::set_allowed_modifiers(const unsigned long long* mods,
                                                     unsigned count) {
    allowed_modifiers_.clear();
    if (!mods)
        return;
    for (unsigned i = 0; i < count && i < k_max_allowed_modifiers; ++i)
        allowed_modifiers_.push_back(mods[i]);
}

std::span<const lx::gfx::dmabuf_import_format> lx::gfx::dmabuf_importer::import_formats() {
    if (std::exchange(import_formats_enumerated_, true))
        return {import_formats_, import_format_count_};

#ifdef LUMEN_HAS_VULKAN
    // Ask the driver, per format the fourcc map knows, which DRM modifiers it can
    // import that format with and still sample it — the same query wlroots'
    // feedback path and swapchain_vk.cpp's export side use. A modifier absent here
    // (INTEL X-tiled NV12 on Broadwell, say) would fail at vkCreateImage no matter
    // what the wire promised.
    auto* phys = static_cast<VkPhysicalDevice>(physical_device_);
    if (phys && drm_format_modifier_) {
        // NV12 first: the RGB32 formats share one VkFormat and so duplicate rows, and a
        // driver with a long list must not push NV12 behind k_max_import_formats.
        static constexpr struct {
            lx::fourcc fourcc;
            unsigned vk_format;
        } formats[] = {
            {static_cast<lx::fourcc>(lx::pixel_format::nv12), VK_FORMAT_G8_B8R8_2PLANE_420_UNORM},
            {static_cast<lx::fourcc>(lx::pixel_format::argb8888), VK_FORMAT_B8G8R8A8_UNORM},
            {static_cast<lx::fourcc>(lx::pixel_format::xrgb8888), VK_FORMAT_B8G8R8A8_UNORM},
            {static_cast<lx::fourcc>(lx::pixel_format::rgba8888), VK_FORMAT_R8G8B8A8_UNORM},
        };
        for (const auto& f : formats) {
            // Two calls, per the extension's contract: the first, without an array,
            // reports the format's full modifier count — a fixed-capacity single call
            // would silently truncate a longer driver list.
            VkDrmFormatModifierPropertiesListEXT count_list{};
            count_list.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT;
            VkFormatProperties2 props{};
            props.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
            props.pNext = &count_list;
            vkGetPhysicalDeviceFormatProperties2(phys, static_cast<VkFormat>(f.vk_format), &props);
            if (count_list.drmFormatModifierCount == 0)
                continue;
            VkDrmFormatModifierPropertiesEXT mods[k_max_modifiers_per_format]{};
            VkDrmFormatModifierPropertiesListEXT mod_list{};
            mod_list.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT;
            mod_list.drmFormatModifierCount = k_max_modifiers_per_format;
            mod_list.pDrmFormatModifierProperties = mods;
            props.pNext = &mod_list;
            vkGetPhysicalDeviceFormatProperties2(phys, static_cast<VkFormat>(f.vk_format), &props);
            for (unsigned i = 0; i < mod_list.drmFormatModifierCount; ++i) {
                if (!(mods[i].drmFormatModifierTilingFeatures &
                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
                    continue;
                if (import_format_count_ >= k_max_import_formats)
                    break;
                import_formats_[import_format_count_] = {f.fourcc, mods[i].drmFormatModifier,
                                                         mods[i].drmFormatModifierPlaneCount};
                ++import_format_count_;
            }
            if (import_format_count_ >= k_max_import_formats)
                break;
        }
    }
#endif

    // No device (headless CI) or no VK_EXT_image_drm_format_modifier (GL hosts):
    // the legacy advertisement, unchanged from when the wire table was hardcoded.
    if (import_format_count_ == 0) {
        import_formats_[import_format_count_++] = {
            static_cast<lx::fourcc>(lx::pixel_format::argb8888), modifier_linear, 1};
        import_formats_[import_format_count_++] = {
            static_cast<lx::fourcc>(lx::pixel_format::xrgb8888), modifier_linear, 1};
    }
    return {import_formats_, import_format_count_};
}

lx::gfx::dmabuf_exporter::dmabuf_exporter(void* dev, void* phys)
    : device_{dev}, physical_device_{phys} {}

lx::result<lx::gfx::exported_dmabuf> lx::gfx::dmabuf_exporter::export_image(
    const imported_image& image) {
#ifdef LUMEN_HAS_VULKAN
    auto* vkdev = static_cast<VkDevice>(device_);
    if (!vkdev || !image.vk_memory || !image.vk_image) {
        return lx::not_implemented("lx::gfx::dmabuf_exporter::export_image");
    }
    auto get_fd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
        vkGetDeviceProcAddr(vkdev, "vkGetMemoryFdKHR"));
    if (!get_fd) {
        return lx::make_error(lx::vulkan_err::import_failed, "vkGetMemoryFdKHR unavailable");
    }

    VkImageSubresource subresource{};
    subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    VkSubresourceLayout layout{};
    vkGetImageSubresourceLayout(vkdev, static_cast<VkImage>(image.vk_image), &subresource,
                                &layout);

    VkMemoryGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    info.memory = static_cast<VkDeviceMemory>(image.vk_memory);
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    int fd = -1;
    if (get_fd(vkdev, &info, &fd) != VK_SUCCESS || fd < 0) {
        return lx::make_error(lx::vulkan_err::import_failed, "vkGetMemoryFdKHR failed");
    }

    exported_dmabuf out{};
    out.fd.reset(fd);
    out.width = image.width;
    out.height = image.height;
    out.stride = static_cast<unsigned>(layout.rowPitch);
    out.offset = static_cast<unsigned>(layout.offset);
    out.format = image.format;
    out.modifier = modifier_linear;
    return out;
#else
    (void)image;
    return lx::not_implemented("lx::gfx::dmabuf_exporter::export_image");
#endif
}

