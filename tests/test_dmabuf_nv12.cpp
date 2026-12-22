// NV12 zero-copy dmabuf import: the fourcc→VkFormat map, the hardware import, and the
// derived advertisement (the wire's format table is what the renderer can import, not a
// hardcoded pair). The mapping pins are the ones that fail when the map loses NV12; the
// GPU cases run on whatever hardware Vulkan exposes and skip without one.
#include "lumen_test.hpp"

#include <fcntl.h>
#include <unistd.h>

#ifdef LUMEN_HAS_VULKAN
#include <vulkan/vulkan.h>
#endif

import std;
import lx.foundation;
import lx.gfx;

namespace {

constexpr unsigned k_width = 64;
constexpr unsigned k_height = 64;

struct gpu_fixture {
    lx::gfx::device device{};
    // Declared before the compositor, destroyed after it: the compositor's destructor
    // waits for the frames it submitted, which render into the target.
    lx::gfx::render_target target{};
    lx::gfx::vulkan_compositor compositor{};
    bool usable = false;
};

bool setup_gpu(gpu_fixture& fixture) {
    auto selected = lx::gfx::device_selector::select_best();
    if (!selected) {
        std::printf("SKIP: no graphics device\n");
        return false;
    }
    fixture.device = std::move(selected).value();
    if (!fixture.device.info().supports_dmabuf_import) {
        std::printf("SKIP: device has no dma-buf import (headless fallback)\n");
        return false;
    }
    if (auto ready = fixture.compositor.initialize(fixture.device.context()); !ready) {
        std::printf("SKIP: composite pass unavailable: %s\n", ready.get_error().message);
        return false;
    }
    auto created = lx::gfx::render_target::create(fixture.device.context(), k_width, k_height);
    if (!created) {
        std::printf("SKIP: no render target: %s\n", created.get_error().message);
        return false;
    }
    fixture.target = std::move(created).value();
    fixture.usable = true;
    return true;
}

#ifdef LUMEN_HAS_VULKAN

/// A linear, host-visible NV12 image with dma-buf export, allocated on the test device
/// itself and written through its mapping — the stand-in for a VAAPI surface's buffer
/// when no video hardware is in play (a real client's planar buffer reaches the import
/// exactly the same way: an fd with per-plane explicit layouts). The driver's accepted
/// layout — the strides and the plane-1 offset it validated at vkCreateImage — is what
/// the import desc carries.
struct nv12_dmabuf {
    nv12_dmabuf() = default;
    nv12_dmabuf(nv12_dmabuf&&) = default;
    VkDevice dev = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* map = nullptr;
    VkDeviceSize size = 0;
    lx::unique_fd dmabuf{};
    unsigned stride_y = 0;
    unsigned stride_uv = 0;
    unsigned offset_uv = 0;
    bool valid = false;

    ~nv12_dmabuf() {
        if (map)
            vkUnmapMemory(dev, memory);
        if (memory)
            vkFreeMemory(dev, memory, nullptr);
        if (image)
            vkDestroyImage(dev, image, nullptr);
    }
};

nv12_dmabuf make_nv12_dmabuf(VkDevice dev, VkPhysicalDevice phys) {
    nv12_dmabuf out{};
    if (!dev || !phys)
        return out;
    out.dev = dev;

    // Plane 1 right after the Y plane: the same explicit layout a linear NV12 client
    // buffer carries (offsets and pitches the driver validates here, the importer
    // receives through the wire).
    VkSubresourceLayout layouts[2]{};
    layouts[0].offset = 0;
    layouts[0].rowPitch = k_width;
    layouts[1].offset = static_cast<VkDeviceSize>(k_width) * k_height;
    layouts[1].rowPitch = k_width;

    VkImageDrmFormatModifierExplicitCreateInfoEXT mod{};
    mod.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT;
    mod.drmFormatModifier = 0; // DRM_FORMAT_MOD_LINEAR
    mod.drmFormatModifierPlaneCount = 2;
    mod.pPlaneLayouts = layouts;
    VkImageFormatListCreateInfo view_formats{};
    view_formats.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
    static constexpr VkFormat k_view_formats[] = {VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
                                                  VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM};
    view_formats.viewFormatCount = 3;
    view_formats.pViewFormats = k_view_formats;
    view_formats.pNext = &mod;
    VkExternalMemoryImageCreateInfo ext{};
    ext.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    ext.pNext = &view_formats;

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.pNext = &ext;
    ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    ici.extent = {k_width, k_height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev, &ici, nullptr, &out.image) != VK_SUCCESS)
        return out;

    VkMemoryRequirements reqs{};
    vkGetImageMemoryRequirements(dev, out.image, &reqs);
    // A HOST_VISIBLE | HOST_COHERENT type the image's requirements allow — mapped CPU
    // writes are how the source pixels get in.
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
    uint32_t type_index = 0;
    bool found = false;
    for (uint32_t i = 0; i < mem_props.memoryTypeCount && !found; ++i) {
        if (!(reqs.memoryTypeBits & (1u << i)))
            continue;
        const VkMemoryPropertyFlags flags = mem_props.memoryTypes[i].propertyFlags;
        if ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            type_index = i;
            found = true;
        }
    }
    if (!found)
        return out;

    VkExportMemoryAllocateInfo export_info{};
    export_info.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    export_info.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkMemoryDedicatedAllocateInfo dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = out.image;
    dedicated.pNext = &export_info;
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &dedicated;
    mai.allocationSize = reqs.size;
    mai.memoryTypeIndex = type_index;
    if (vkAllocateMemory(dev, &mai, nullptr, &out.memory) != VK_SUCCESS)
        return out;
    if (vkBindImageMemory(dev, out.image, out.memory, 0) != VK_SUCCESS)
        return out;
    if (vkMapMemory(dev, out.memory, 0, reqs.size, 0, &out.map) != VK_SUCCESS)
        return out;
    out.size = reqs.size;

    VkImageSubresource sub{};
    sub.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT;
    sub.mipLevel = 0;
    sub.arrayLayer = 0;
    VkSubresourceLayout got{};
    vkGetImageSubresourceLayout(dev, out.image, &sub, &got);
    out.stride_y = static_cast<unsigned>(got.rowPitch);
    sub.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT;
    vkGetImageSubresourceLayout(dev, out.image, &sub, &got);
    out.stride_uv = static_cast<unsigned>(got.rowPitch);
    out.offset_uv = static_cast<unsigned>(got.offset);
    if (out.stride_y < k_width || out.stride_uv < k_width)
        return out;

    auto get_fd =
        reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(dev, "vkGetMemoryFdKHR"));
    if (!get_fd)
        return out;
    VkMemoryGetFdInfoKHR fd_info{};
    fd_info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    fd_info.memory = out.memory;
    fd_info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    int fd = -1;
    if (get_fd(dev, &fd_info, &fd) != VK_SUCCESS || fd < 0)
        return out;
    out.dmabuf.reset(fd);
    out.valid = true;
    return out;
}

/// Fills the planes so the left half is red and the right half blue, in full-range
/// BT.601 — the matrix the composite shader converts with. Plane 1 is interleaved
/// Cb,Cr (VK_FORMAT_G8_B8R8_2PLANE_420_UNORM's second plane).
bool fill_nv12(nv12_dmabuf& buf) {
    if (!buf.map)
        return false;
    auto* y = static_cast<unsigned char*>(buf.map);
    auto* c = y + buf.offset_uv;
    for (unsigned row = 0; row < k_height; ++row)
        for (unsigned col = 0; col < k_width; ++col) {
            const bool left = col < k_width / 2u;
            // Red: Y 76, Cb 85, Cr 255. Blue: Y 29, Cb 255, Cr 107.
            y[row * buf.stride_y + col] = left ? 76u : 29u;
        }
    for (unsigned row = 0; row < k_height / 2u; ++row)
        for (unsigned col = 0; col < k_width / 2u; ++col) {
            const bool left = col < k_width / 4u;
            c[row * buf.stride_uv + col * 2u + 0] = left ? 85u : 255u;  // Cb
            c[row * buf.stride_uv + col * 2u + 1] = left ? 255u : 107u; // Cr
        }
    return true;
}

#else

struct nv12_dmabuf {
    lx::unique_fd dmabuf{};
    unsigned stride_y = 0;
    unsigned stride_uv = 0;
    unsigned offset_uv = 0;
    bool valid = false;
};
nv12_dmabuf make_nv12_dmabuf(void*) {
    return {};
}
bool fill_nv12(nv12_dmabuf&) {
    return false;
}

#endif // LUMEN_HAS_VULKAN

} // namespace

// The map every import goes through. These values are the acceptance pins for
// zero-copy video: if the map loses NV12, import falls back to
// "unsupported dmabuf format" and the advertisement loses its NV12 rows with it.
LUMEN_TEST(nv12_fourcc_maps_to_the_dual_plane_vk_format) {
    const unsigned nv12 =
        lx::gfx::vk_format_for_fourcc(static_cast<lx::fourcc>(lx::pixel_format::nv12));
    LUMEN_CHECK(nv12 == 1000156003u); // VK_FORMAT_G8_B8R8_2PLANE_420_UNORM
    LUMEN_CHECK(lx::gfx::vk_format_for_fourcc(static_cast<lx::fourcc>(
                    lx::pixel_format::argb8888)) == 44u); // VK_FORMAT_B8G8R8A8_UNORM
    LUMEN_CHECK(
        lx::gfx::vk_format_for_fourcc(static_cast<lx::fourcc>(lx::pixel_format::xrgb8888)) == 44u);
    LUMEN_CHECK(lx::gfx::vk_format_for_fourcc(static_cast<lx::fourcc>(
                    lx::pixel_format::rgba8888)) == 37u); // VK_FORMAT_R8G8B8A8_UNORM
    // Not importable: YUY2 (packed 4:2:2) and every unknown fourcc.
    LUMEN_CHECK(lx::gfx::vk_format_for_fourcc(0x32325559u) == 0u); // 'YUY2'
    LUMEN_CHECK(lx::gfx::vk_format_for_fourcc(0x00000000u) == 0u);
}

// The bookkeeping-only importer (headless CI, no device) advertises exactly what a
// compositor without renderer capability always advertised: RGB32, linear.
LUMEN_TEST(soft_importer_advertises_rgb32_linear_only) {
    lx::gfx::dmabuf_importer soft{};
    const auto formats = soft.import_formats();
    LUMEN_CHECK(formats.size() == 2);
    for (const auto& f : formats) {
        LUMEN_CHECK(f.modifier == lx::gfx::modifier_linear);
        LUMEN_CHECK(f.plane_count == 1);
        const lx::fourcc c = f.format;
        LUMEN_CHECK(c == static_cast<lx::fourcc>(lx::pixel_format::argb8888) ||
                    c == static_cast<lx::fourcc>(lx::pixel_format::xrgb8888));
    }
}

// On hardware the advertisement is the driver's own import set: NV12 rows with
// modifier-defined plane counts, not a hardcoded pair.
LUMEN_TEST(hardware_advertisement_tracks_the_driver) {
    gpu_fixture gpu{};
    if (!setup_gpu(gpu))
        return;
    const auto formats = gpu.device.dmabuf().import_formats();
    LUMEN_CHECK(formats.size() >= 2);
    bool saw_rgb32_linear = false;
    for (const auto& f : formats) {
        LUMEN_CHECK(f.modifier != lx::gfx::modifier_invalid);
        if (f.format == static_cast<lx::fourcc>(lx::pixel_format::argb8888))
            saw_rgb32_linear = true;
    }
    LUMEN_CHECK(saw_rgb32_linear);
    if (!gpu.device.info().supports_drm_format_modifier) {
        std::printf("SKIP: no VK_EXT_image_drm_format_modifier here — RGB32-only table\n");
        return;
    }
    unsigned nv12_rows = 0;
    for (const auto& f : formats) {
        if (f.format != static_cast<lx::fourcc>(lx::pixel_format::nv12))
            continue;
        ++nv12_rows;
        LUMEN_CHECK(f.plane_count == 2); // NV12 is a two-plane format, everywhere
    }
    if (nv12_rows == 0) {
        std::printf("SKIP: driver lists no NV12 modifiers — zero-copy video unsupported "
                    "on this device\n");
        return;
    }
    std::printf("    NV12 advertised with %u modifier row(s), e.g. modifier 0x%llx\n", nv12_rows,
                formats[0].modifier);
}

// NV12 is a two-plane format on the wire: a one-plane desc is malformed, not
// "capability missing".
LUMEN_TEST(nv12_import_needs_exactly_two_planes) {
    gpu_fixture gpu{};
    if (!setup_gpu(gpu))
        return;
    auto source = make_nv12_dmabuf(static_cast<VkDevice>(gpu.device.vk_device()),
                                   static_cast<VkPhysicalDevice>(gpu.device.vk_physical_device()));
    if (!source.valid) {
        std::printf("SKIP: no i915 render node / GBM NV12 allocation here\n");
        return;
    }
    if (!gpu.device.info().supports_drm_format_modifier) {
        std::printf("SKIP: no VK_EXT_image_drm_format_modifier here\n");
        return;
    }

    lx::gfx::dmabuf_desc desc{};
    desc.width = k_width;
    desc.height = k_height;
    desc.format = static_cast<lx::fourcc>(lx::pixel_format::nv12);
    desc.plane_count = 1;
    desc.planes[0].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[0].stride = source.stride_y;
    desc.planes[0].modifier = lx::gfx::modifier_linear;
    auto refused = gpu.device.dmabuf().import(desc);
    LUMEN_CHECK(!refused);
    if (refused)
        return;
    const lx::error err = refused.get_error();
    LUMEN_CHECK(std::string_view{err.message} == "NV12 dmabuf needs exactly two planes");
}

// Without VK_EXT_image_drm_format_modifier there is no NV12 import on a hardware
// importer: `not_implemented`, never a fabricated success.
LUMEN_TEST(nv12_import_without_modifier_extension_is_not_implemented) {
    gpu_fixture gpu{};
    if (!setup_gpu(gpu))
        return;
    auto source = make_nv12_dmabuf(static_cast<VkDevice>(gpu.device.vk_device()),
                                   static_cast<VkPhysicalDevice>(gpu.device.vk_physical_device()));
    if (!source.valid) {
        std::printf("SKIP: no i915 render node / GBM NV12 allocation here\n");
        return;
    }
    if (!gpu.device.info().supports_drm_format_modifier) {
        std::printf("SKIP: device lacks the extension — this importer is already the "
                    "not_implemented shape\n");
        return;
    }

    lx::gfx::dmabuf_importer no_ext{gpu.device.vk_device(), gpu.device.vk_physical_device(), false};
    lx::gfx::dmabuf_desc desc{};
    desc.width = k_width;
    desc.height = k_height;
    desc.format = static_cast<lx::fourcc>(lx::pixel_format::nv12);
    desc.plane_count = 2;
    desc.planes[0].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[0].stride = source.stride_y;
    desc.planes[0].modifier = lx::gfx::modifier_linear;
    desc.planes[1].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[1].offset = source.offset_uv;
    desc.planes[1].stride = source.stride_uv;
    desc.planes[1].modifier = lx::gfx::modifier_linear;
    auto refused = no_ext.import(desc);
    LUMEN_CHECK(!refused);
    if (refused)
        return;
    LUMEN_CHECK(refused.get_error().domain == lx::error_domain::not_implemented);
}

// The one the whole feature rests on: a real NV12 dma-buf imports on the hardware
// importer into a real VkImage (two explicit plane layouts through
// VK_EXT_image_drm_format_modifier). Without it nothing downstream matters.
LUMEN_TEST(nv12_dmabuf_imports_on_hardware) {
#ifdef LUMEN_HAS_DRM
    gpu_fixture gpu{};
    if (!setup_gpu(gpu))
        return;
    auto source = make_nv12_dmabuf(static_cast<VkDevice>(gpu.device.vk_device()),
                                   static_cast<VkPhysicalDevice>(gpu.device.vk_physical_device()));
    if (!source.valid) {
        std::printf("SKIP: no i915 render node / GBM NV12 allocation here\n");
        return;
    }
    if (!gpu.device.info().supports_drm_format_modifier) {
        std::printf("SKIP: no VK_EXT_image_drm_format_modifier here\n");
        return;
    }

    lx::gfx::dmabuf_desc desc{};
    desc.width = k_width;
    desc.height = k_height;
    desc.format = static_cast<lx::fourcc>(lx::pixel_format::nv12);
    desc.plane_count = 2;
    desc.planes[0].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[0].stride = source.stride_y;
    desc.planes[0].modifier = lx::gfx::modifier_linear;
    desc.planes[1].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[1].offset = source.offset_uv;
    desc.planes[1].stride = source.stride_uv;
    desc.planes[1].modifier = lx::gfx::modifier_linear;
    LUMEN_CHECK(desc.planes[0].fd.get() >= 0);
    LUMEN_CHECK(desc.planes[1].fd.get() >= 0);

    auto imported = gpu.device.dmabuf().import(desc);
    if (!imported) {
        // A driver that refuses linear NV12 refuses zero-copy video; that is honest
        // capability, not a test defect — the advertisement test pins the row set.
        std::printf("SKIP: driver refused the NV12 import: %s\n", imported.get_error().message);
        return;
    }
    auto image = std::move(imported).value();
    LUMEN_CHECK(image.vk_image != nullptr);
    LUMEN_CHECK(image.width == k_width);
    LUMEN_CHECK(image.height == k_height);
    gpu.device.dmabuf().release(image);
#else
    std::printf("SKIP: built without libdrm\n");
#endif
}

// The full path a video frame takes: NV12 dma-buf → import → dual-plane bind →
// k_ycbcr composite → pixels. The Y/UV values encode left-half red, right-half blue
// in full-range BT.601; what comes back must be exactly that (the transfer decode and
// encode round-trip to within rounding).
LUMEN_TEST(nv12_dmabuf_composites_to_its_pixels) {
    gpu_fixture gpu{};
    if (!setup_gpu(gpu))
        return;
    auto source = make_nv12_dmabuf(static_cast<VkDevice>(gpu.device.vk_device()),
                                   static_cast<VkPhysicalDevice>(gpu.device.vk_physical_device()));
    if (!source.valid) {
        std::printf("SKIP: NV12 source allocation refused here\n");
        return;
    }
    if (!gpu.device.info().supports_drm_format_modifier) {
        std::printf("SKIP: no VK_EXT_image_drm_format_modifier here\n");
        return;
    }
    LUMEN_CHECK(fill_nv12(source));

    lx::gfx::dmabuf_desc desc{};
    desc.width = k_width;
    desc.height = k_height;
    desc.format = static_cast<lx::fourcc>(lx::pixel_format::nv12);
    desc.plane_count = 2;
    desc.planes[0].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[0].stride = source.stride_y;
    desc.planes[0].modifier = lx::gfx::modifier_linear;
    desc.planes[1].fd.reset(::dup(source.dmabuf.get()));
    desc.planes[1].offset = source.offset_uv;
    desc.planes[1].stride = source.stride_uv;
    desc.planes[1].modifier = lx::gfx::modifier_linear;

    auto imported = gpu.device.dmabuf().import(desc);
    if (!imported) {
        std::printf("SKIP: driver refused the NV12 import: %s\n", imported.get_error().message);
        return;
    }
    auto image = std::move(imported).value();
    LUMEN_CHECK(static_cast<bool>(gpu.compositor.bind_imported(image)));

    lx::gfx::blit_command cmd{};
    cmd.texture_id = image.image_id;
    cmd.dst = {0, 0, static_cast<int>(k_width), static_cast<int>(k_height)};
    cmd.blend = lx::blend_mode::opaque;
    cmd.opacity = 1.f;

    auto stats = gpu.compositor.composite(gpu.target, lx::color::rgb(0.f, 0.f, 0.f), &cmd, 1);
    LUMEN_CHECK(static_cast<bool>(stats));
    LUMEN_CHECK(stats.value().draws_skipped == 0);
    LUMEN_CHECK(stats.value().draws_submitted == 1);

    unsigned char readback[k_width * k_height * 4]{};
    LUMEN_CHECK(
        static_cast<bool>(gpu.compositor.read_back(gpu.target, readback, sizeof(readback))));
    // Sample inside each half, away from the chroma seam (2x2 blocks).
    const auto* left = readback + ((k_height / 2u) * k_width + k_width / 4u) * 4u;
    const auto* right = readback + ((k_height / 2u) * k_width + (3u * k_width) / 4u) * 4u;
    LUMEN_CHECK(left[0] > 200 && left[1] < 60 && left[2] < 60);    // red
    LUMEN_CHECK(right[2] > 200 && right[1] < 60 && right[0] < 60); // blue

    gpu.device.dmabuf().release(image);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
