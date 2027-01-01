cmake_minimum_required(VERSION 4.5)
project(lumen VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

include(LumenOptions)
include(LumenCXXModules)
include(LumenPlatform)

# ── Codegen tool (must exist before protocol generation) ────────────────────
add_executable(wl-scanner-cpp
    tools/wl-scanner-cpp/main.cpp
)
target_include_directories(wl-scanner-cpp PRIVATE tools/wl-scanner-cpp)
target_compile_features(wl-scanner-cpp PRIVATE cxx_std_20)

include(LumenProtocols)

# ── Foundation ──────────────────────────────────────────────────────────────
lumen_add_module_library(lx.foundation modules/lx.foundation)
lumen_add_module_library(lx.sync modules/lx.sync DEPENDS lx.foundation)
lumen_add_module_library(lx.trace modules/lx.trace DEPENDS lx.foundation)
lumen_add_module_library(lx.runtime modules/lx.runtime DEPENDS lx.foundation lx.trace lx.sync)
# The session's health report (docs/subsystems/health.md): pure, filled on request.
lumen_add_module_library(lx.health modules/lx.health DEPENDS lx.foundation)
# The configuration file (design-session-and-wm Part C): schema, parser, layers, watch. Pure
# apart from reading files; keysym names from xkbcommon when it is there.
lumen_add_module_library(lx.config modules/lx.config DEPENDS lx.foundation)
if(XKBCOMMON_FOUND)
    target_include_directories(lx.config PRIVATE ${XKBCOMMON_INCLUDE_DIRS})
    target_link_libraries(lx.config PUBLIC ${XKBCOMMON_LIBRARIES})
    target_compile_definitions(lx.config PRIVATE LUMEN_HAS_XKBCOMMON=1)
endif()

# ── Platform ─────────────────────────────────────────────────────────────────
lumen_add_module_library(lx.input modules/lx.input DEPENDS lx.runtime lx.trace)
lumen_add_module_library(lx.drm modules/lx.drm DEPENDS lx.runtime)
lumen_add_module_library(lx.session modules/lx.session DEPENDS lx.runtime)
lumen_add_module_library(lx.scheduler modules/lx.scheduler DEPENDS lx.runtime lx.drm)

# ── Wayland ──────────────────────────────────────────────────────────────────
lumen_add_module_library(lx.wayland.protocols modules/lx.wayland.protocols
    GENERATED ${LUMEN_GENERATED_PROTOCOL_SOURCES})
add_dependencies(lx.wayland.protocols wl-scanner-cpp)

# Plain-C static lib of wayland-scanner private-code (wl_interface tables).
# Linked into lx.wayland.server / lx.compositor; not a C++ module.
if(LUMEN_HAS_WAYLAND_SCANNER AND LUMEN_PROTOCOL_GLUE_SOURCES)
    add_library(lumen-protocol-glue STATIC ${LUMEN_PROTOCOL_GLUE_SOURCES})
    # Headers are generated alongside .c — force generation via OBJECT deps.
    if(LUMEN_PROTOCOL_GLUE_HEADERS)
        # Touch a stamp so headers are built even when only .c are compiled.
        add_custom_target(lumen-protocol-glue-headers DEPENDS ${LUMEN_PROTOCOL_GLUE_HEADERS})
        add_dependencies(lumen-protocol-glue lumen-protocol-glue-headers)
    endif()
    target_include_directories(lumen-protocol-glue PUBLIC "${LUMEN_GENERATED_DIR}")
    # LUMEN_PROTOCOL_<XML_STEM>=1 per generated protocol: code gates on these, so a protocol
    # that appears or goes changes the compile commands and nothing stale survives a rebuild.
    target_compile_definitions(lumen-protocol-glue PUBLIC ${LUMEN_PROTOCOL_DEFINITIONS})
    if(WAYLAND_FOUND)
        target_include_directories(lumen-protocol-glue PUBLIC ${WAYLAND_INCLUDE_DIRS})
    endif()
    set_target_properties(lumen-protocol-glue PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_STANDARD 11
    )
endif()

lumen_add_module_library(lx.wayland.server modules/lx.wayland.server
    DEPENDS lx.runtime lx.wayland.protocols lx.input lx.session)
if(TARGET lumen-protocol-glue)
    target_link_libraries(lx.wayland.server PUBLIC lumen-protocol-glue)
    target_compile_definitions(lx.wayland.server PUBLIC LUMEN_HAS_PROTOCOL_GLUE=1)
    # Protocol handlers in lx.compositor include generated *-server-protocol.h
    target_include_directories(lx.wayland.server PUBLIC "${LUMEN_GENERATED_DIR}")
endif()
# The client side (ADR-010 Phase 4): a thin libwayland-client wrapper over the generated
# client glue, xkbcommon for keymaps. Platform layer: lx.foundation / lx.runtime only.
lumen_add_module_library(lx.wayland.client modules/lx.wayland.client
    DEPENDS lx.runtime lx.trace)
lumen_link_platform_parts(lx.wayland.client wayland_client xkb)
if(TARGET lumen-protocol-glue AND WAYLAND_CLIENT_FOUND)
    target_link_libraries(lx.wayland.client PRIVATE lumen-protocol-glue)
    target_compile_definitions(lx.wayland.client PRIVATE LUMEN_HAS_PROTOCOL_GLUE=1)
endif()

# ── Graphics & UI ────────────────────────────────────────────────────────────
lumen_add_module_library(lx.gfx modules/lx.gfx
    DEPENDS lx.foundation lx.runtime lx.trace)
lumen_compile_shaders(lx.gfx
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/composite.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/composite.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/composite_cm.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/encode.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/encode.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/blur.frag"
    # ADR-010 UI primitives (lx.gfx:ui_vk); their code is shaders/ui/*.glsl, shared with ui_gl.
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_quad.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_quad.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_shadow.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_shadow.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_mono.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_mono.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_poly.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_poly.frag"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_underline.vert"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui_underline.frag")
# The same UI GLSL as strings for lx.gfx:ui_gl, which compiles it at run time (GLES 3.1).
lumen_embed_glsl(lx.gfx ui
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/math.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/vertex.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/fragment.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/quad.vs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/quad.fs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/shadow.vs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/shadow.fs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/sprite.vs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/sprite.fs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/underline.vs.glsl"
    "${CMAKE_SOURCE_DIR}/modules/lx.gfx/shaders/ui/underline.fs.glsl")
# lx.text:raster writes glyphs into the lx.gfx:atlas (ADR-010 §4.13: tile handles only).
lumen_add_module_library(lx.text modules/lx.text DEPENDS lx.foundation lx.runtime lx.trace lx.gfx)
lumen_link_platform_parts(lx.text text)
# Bundled fonts (assets/fonts, ADR-010 §5.4), registered with fontconfig by lx.text:faces: the
# source tree's copy, the install relative to the executable, the configured install.
include(GNUInstallDirs)
target_compile_definitions(lx.text PRIVATE
    LUMEN_FONT_DIR_BUILD="${CMAKE_SOURCE_DIR}/assets/fonts"
    LUMEN_FONT_DIR_INSTALL_RELATIVE="${CMAKE_INSTALL_DATADIR}/lumen/fonts"
    LUMEN_FONT_DIR_INSTALL="${CMAKE_INSTALL_FULL_DATADIR}/lumen/fonts")
lumen_add_module_library(lx.layout modules/lx.layout DEPENDS lx.foundation)
lumen_add_module_library(lx.a11y modules/lx.a11y DEPENDS lx.foundation)
lumen_add_module_library(lx.scene modules/lx.scene
    DEPENDS lx.gfx lx.scheduler lx.runtime lx.sync lx.trace)
lumen_add_module_library(lx.theme modules/lx.theme DEPENDS lx.foundation lx.gfx lx.runtime lx.trace)
lumen_add_module_library(lx.ui modules/lx.ui DEPENDS lx.scene lx.text lx.runtime lx.gfx lx.layout lx.a11y lx.theme)
# Compiled themes (ADR-010 §4.8) and bundled Lucide icons (§5.5): found in the build tree, an
# install relative to the executable, or the configured install (LUMEN_THEME_DIR /
# LUMEN_ICON_DIR override both). Icons are rasterised by librsvg, dlopen'd on first use as
# lx.shell does: headers only, no link edge.
target_compile_definitions(lx.theme PRIVATE
    LUMEN_THEME_DIR_BUILD="${CMAKE_BINARY_DIR}/themes"
    LUMEN_THEME_DIR_INSTALL_RELATIVE="${CMAKE_INSTALL_DATADIR}/lumen/themes"
    LUMEN_THEME_DIR_INSTALL="${CMAKE_INSTALL_FULL_DATADIR}/lumen/themes")
target_compile_definitions(lx.ui PRIVATE
    LUMEN_ICON_DIR_BUILD="${CMAKE_SOURCE_DIR}/assets/icons/lucide"
    LUMEN_ICON_DIR_INSTALL_RELATIVE="${CMAKE_INSTALL_DATADIR}/lumen/icons/lucide"
    LUMEN_ICON_DIR_INSTALL="${CMAKE_INSTALL_FULL_DATADIR}/lumen/icons/lucide")
if(LIBRSVG_FOUND)
    target_compile_definitions(lx.ui PRIVATE LUMEN_HAS_RSVG=1)
    target_include_directories(lx.ui PRIVATE ${LIBRSVG_INCLUDE_DIRS})
    target_link_libraries(lx.ui PUBLIC ${CMAKE_DL_LIBS})
endif()
# The theme compiler: Zed theme JSON → .lxtheme through lx.ui:theme.compile. It compiles the
# bundled One Dark and One Light into the build tree as part of `all`.
add_executable(lumen-theme tools/lumen-theme/main.cpp)
target_link_libraries(lumen-theme PRIVATE lx.ui)
lumen_apply_module_properties(lumen-theme)
lumen_link_platform(lumen-theme)
set(LUMEN_THEME_SOURCE "${CMAKE_SOURCE_DIR}/assets/themes/one/one.json")
set(LUMEN_THEME_OUTPUTS
    "${CMAKE_BINARY_DIR}/themes/one-dark.lxtheme"
    "${CMAKE_BINARY_DIR}/themes/one-light.lxtheme")
add_custom_command(
    OUTPUT ${LUMEN_THEME_OUTPUTS}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/themes"
    COMMAND lumen-theme "${LUMEN_THEME_SOURCE}" "${CMAKE_BINARY_DIR}/themes/one-dark.lxtheme"
            --theme "One Dark" --quiet
    COMMAND lumen-theme "${LUMEN_THEME_SOURCE}" "${CMAKE_BINARY_DIR}/themes/one-light.lxtheme"
            --theme "One Light" --quiet
    DEPENDS lumen-theme "${LUMEN_THEME_SOURCE}"
    COMMENT "Compiling the bundled themes (One Dark, One Light)"
    VERBATIM)
add_custom_target(lumen-themes ALL DEPENDS ${LUMEN_THEME_OUTPUTS})

# The Enlightenment cursor theme (assets/cursors/enlightenment, the default
# [cursor] theme) staged into the build tree's icons dir: the compositor's glow
# asset lookup and the tests read it there, `cmake --install` puts it on the
# Xcursor search path.
set(LUMEN_CURSOR_THEME_DIR "${CMAKE_BINARY_DIR}/icons/Enlightenment")
file(GLOB LUMEN_CURSOR_THEME_FILES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/assets/cursors/enlightenment/*"
    "${CMAKE_SOURCE_DIR}/assets/cursors/enlightenment/cursors/*")
add_custom_command(
    OUTPUT "${LUMEN_CURSOR_THEME_DIR}/index.theme"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/assets/cursors/enlightenment"
            "${LUMEN_CURSOR_THEME_DIR}"
    DEPENDS ${LUMEN_CURSOR_THEME_FILES}
    COMMENT "Staging the Enlightenment cursor theme"
    VERBATIM)
add_custom_target(lumen-cursor-theme ALL
    DEPENDS "${LUMEN_CURSOR_THEME_DIR}/index.theme")

# ── Desktop ──────────────────────────────────────────────────────────────────
lumen_add_module_library(lx.shell.policy modules/lx.shell.policy
    DEPENDS lx.foundation lx.wayland.protocols)
lumen_add_module_library(lx.compositor modules/lx.compositor
    DEPENDS lx.wayland.server lx.gfx lx.theme lx.text lx.scene lx.scheduler lx.input lx.drm lx.runtime lx.sync lx.trace lx.session lx.health lx.config)
# Where the cursor themes' own assets (the idle glow) are found: the build
# tree's staged icons dir first, then <exe>/../<datadir>/icons (a relocated
# install), then the Xcursor search path itself (lx.compositor:xcursor).
target_compile_definitions(lx.compositor PRIVATE
    LUMEN_CURSOR_ICONS_BUILD="${CMAKE_BINARY_DIR}/icons"
    LUMEN_CURSOR_ICONS_INSTALL_RELATIVE="${CMAKE_INSTALL_DATADIR}/icons")
# ADR-014 §1.3 (phase 2a): what both UI processes share, moved out of lx.shell, which
# re-exports it so no importer changes — the user bus, the shell's canvas-view controls,
# menus and tooltips, icons, SVG, desktop entries, the workspace model. lumen-panel
# (ADR-014 phase 2) imports the same module.
lumen_add_module_library(lx.shell.shared modules/lx.shell.shared
    DEPENDS lx.trace lx.text lx.wayland.client lx.ui.host)
lumen_link_platform_parts(lx.shell.shared wayland_client systemd)
# The glue lx.shell speaks its extension protocols with: workspaces.cppm's ext-workspace
# client compiles under the manifest's LUMEN_PROTOCOL_EXT_WORKSPACE_V1 (macros do not
# cross module boundaries — the definition must reach this target's own TUs).
target_link_libraries(lx.shell.shared PRIVATE lumen-protocol-glue)
# lumen-shell's connection, registry, outputs, seat and surfaces are lx.wayland.client's and its
# loop is lx::runtime::event_loop (ADR-010 Phase 5). The extension globals it binds itself
# (zlm_shell_v1, ext-workspace, ext-idle-notify, wlr-output-power, ext-background-effect) and
# the requests on them come from lumen-protocol-glue.
lumen_add_module_library(lx.shell modules/lx.shell
    DEPENDS lx.shell.policy lx.shell.shared lx.text lx.trace lx.config lx.wayland.client lx.runtime lx.ui.host)
lumen_link_platform_parts(lx.shell wayland_client xkb text systemd)
# The glue is always there (wayland-scanner is required), so the shell speaks its protocols
# unconditionally — no LUMEN_SHELL_WAYLAND: the shell outside Wayland is nothing.
target_link_libraries(lx.shell PRIVATE lumen-protocol-glue)
# Icon decoding (lx.shell.shared:icon_theme) and background images (lx.shell:background),
# each optional.
if(LIBPNG_FOUND)
    target_compile_definitions(lx.shell PRIVATE LUMEN_HAS_PNG=1)
    target_compile_definitions(lx.shell.shared PRIVATE LUMEN_HAS_PNG=1)
    target_include_directories(lx.shell PRIVATE ${LIBPNG_INCLUDE_DIRS})
    target_include_directories(lx.shell.shared PRIVATE ${LIBPNG_INCLUDE_DIRS})
    target_link_libraries(lx.shell PUBLIC ${LIBPNG_LINK_LIBRARIES})
    target_link_libraries(lx.shell.shared PUBLIC ${LIBPNG_LINK_LIBRARIES})
endif()
if(LIBRSVG_FOUND)
    # Headers only: librsvg (and the GLib/cairo stack under it) is dlopen'd on the first SVG
    # (lx.shell.shared:svg), not linked. lx.shell keeps the define only: background's
    # render_svg calls svg_document, whose implementation is lx.shell.shared's.
    target_compile_definitions(lx.shell PRIVATE LUMEN_HAS_RSVG=1)
    target_compile_definitions(lx.shell.shared PRIVATE LUMEN_HAS_RSVG=1)
    target_include_directories(lx.shell.shared PRIVATE ${LIBRSVG_INCLUDE_DIRS})
    target_link_libraries(lx.shell.shared PUBLIC ${CMAKE_DL_LIBS})
endif()
if(LIBTURBOJPEG_FOUND)
    target_compile_definitions(lx.shell PRIVATE LUMEN_HAS_JPEG=1)
    target_include_directories(lx.shell PRIVATE ${LIBTURBOJPEG_INCLUDE_DIRS})
    target_link_libraries(lx.shell PUBLIC ${LIBTURBOJPEG_LINK_LIBRARIES})
endif()
if(LIBWEBP_FOUND)
    target_compile_definitions(lx.shell PRIVATE LUMEN_HAS_WEBP=1)
    target_include_directories(lx.shell PRIVATE ${LIBWEBP_INCLUDE_DIRS})
    target_link_libraries(lx.shell PUBLIC ${LIBWEBP_LINK_LIBRARIES})
endif()

# ADR-014 §1.3 (phase 2): the panel process's module — the item contract, the strip solver
# and diff, the window table, the built-in items, the clock and calendar, the shell's D-Bus
# client and the process driver. It imports lx.shell.shared and never lx.shell (lumen-panel
# must not link the privileged shell; layer 5, the shell's own).
lumen_add_module_library(lx.shell.panel modules/lx.shell.panel
    DEPENDS lx.shell.shared lx.ui lx.ui.host lx.text lx.trace lx.config lx.wayland.client
        lx.runtime lx.gfx lx.foundation)
lumen_link_platform_parts(lx.shell.panel wayland_client systemd)
# The glue the panel speaks its protocols with: toplevels.cppm's zwlr_foreign_toplevel_
# management and zlm_panel_v1 clients compile under the manifest's protocol definitions
# (macros do not cross module boundaries — the definition must reach this target's own TUs).
target_link_libraries(lx.shell.panel PRIVATE lumen-protocol-glue)
# The icon decoders are lx.shell.shared:icon_theme's (dlopen'd on first use); the panel
# carries only the defines that pick the paths it calls into.
if(LIBPNG_FOUND)
    target_compile_definitions(lx.shell.panel PRIVATE LUMEN_HAS_PNG=1)
    target_include_directories(lx.shell.panel PRIVATE ${LIBPNG_INCLUDE_DIRS})
endif()
if(LIBRSVG_FOUND)
    target_compile_definitions(lx.shell.panel PRIVATE LUMEN_HAS_RSVG=1)
    target_include_directories(lx.shell.panel PRIVATE ${LIBRSVG_INCLUDE_DIRS})
endif()

if(LUMEN_BUILD_XWAYLAND)
    lumen_add_module_library(lx.compositor.xwayland modules/lx.compositor.xwayland
        DEPENDS lx.wayland.server lx.foundation)
endif()
# ADR-010 Phase 5: lx.ui on Wayland surfaces — one context per UI thread (client_gpu,
# renderer, atlas and caches, theme, worker, timer, seat routing) driving surfaces of any role
# (xdg_toplevel, wlr layer surface, xdg_popup, wl_subsurface). Desktop layer: lx.app, lx.shell
# and lx.portal build on it.
lumen_add_module_library(lx.ui.host modules/lx.ui.host
    DEPENDS lx.ui lx.scene lx.text lx.gfx lx.wayland.client lx.runtime lx.trace)
lumen_link_platform_parts(lx.ui.host xkb)
# ADR-010 Phase 4: the application runtime — the Wayland connection and event loop, windows
# (lx.ui.host surfaces with the toplevel role), the clipboard. Application layer.
lumen_add_module_library(lx.app modules/lx.app
    DEPENDS lx.ui.host lx.ui lx.scene lx.text lx.gfx lx.wayland.client lx.runtime lx.trace)
# The clipboard drag icon calls the Wayland client API directly.
lumen_link_platform_parts(lx.app wayland_client)
# Drop unused direct link dependencies from application executables. Each retained module
# DSO still loads its own runtime dependency closure, including its platform libraries.
target_link_options(lx.app INTERFACE "LINKER:--as-needed")

# Platform APIs link on the module DSOs that call them, each with only the parts whose
# LUMEN_HAS_* its sources test. Consumers load the retained DSOs and their runtime closure.
lumen_link_platform_parts(lx.wayland.server wayland_server)
lumen_link_platform_parts(lx.gfx vulkan drm egl)
lumen_link_platform_parts(lx.drm drm display_info udev)
lumen_link_platform_parts(lx.input input)
lumen_link_platform_parts(lx.session systemd)
lumen_link_platform_parts(lx.compositor wayland_server drm systemd)

# ── Executables ──────────────────────────────────────────────────────────────
add_executable(lumen-compositor executables/lumen-compositor/main.cpp)
target_link_libraries(lumen-compositor PRIVATE lx.compositor)
lumen_apply_module_properties(lumen-compositor)
lumen_check_executable_layers(lumen-compositor lx.compositor)

add_executable(lumen-shell executables/lumen-shell/main.cpp)
target_link_libraries(lumen-shell PRIVATE lx.shell)
lumen_apply_module_properties(lumen-shell)
lumen_check_executable_layers(lumen-shell lx.shell)
lumen_link_platform_parts(lumen-shell wayland_client xkb text systemd)

# The panel process (ADR-014 §1.1/§1.3): the unprivileged client over lx.shell.panel. It
# links lx.shell.panel and never lx.shell — the layer check refuses an upward edge here,
# and the built artifact is pinned by the panel_executable_links ctest (§1.3's). The
# default session's strip: lumen-compositor.service pulls lumen-panel.service in with
# Wants= (ADR-014 §1.4 — the phase-4 switchover; the shell draws no strip of its own).
add_executable(lumen-panel executables/lumen-panel/main.cpp)
target_link_libraries(lumen-panel PRIVATE lx.shell.panel)
lumen_apply_module_properties(lumen-panel)
lumen_check_executable_layers(lumen-panel lx.shell.panel)
lumen_link_platform_parts(lumen-panel wayland_client systemd)

# lumen-ctl: the running session's control tool, a Varlink client of the compositor's
# control socket (design-session-and-wm S.8). Plain C++ on libsystemd (sd-varlink, sd-json,
# sd-bus for the units): no Lumen module, so it starts in a millisecond. sd-varlink is public
# since systemd 257 (LUMEN_HAS_VARLINK, cmake/LumenPlatform.cmake).
if(LUMEN_HAS_VARLINK)
    # `config check` / `config defaults` / `action --list` use lx.config (config.cpp); the
    # documented default file is compiled in.
    file(READ "${CMAKE_SOURCE_DIR}/deploy/lumen/config.toml" LUMEN_DEFAULT_CONFIG_TEXT)
    configure_file("${CMAKE_SOURCE_DIR}/executables/lumen-ctl/default_config.inc.in"
        "${CMAKE_BINARY_DIR}/generated/lumen-ctl/lumen_default_config.inc" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/deploy/lumen/config.toml")
    add_executable(lumen-ctl executables/lumen-ctl/main.cpp executables/lumen-ctl/config.cpp)
    target_include_directories(lumen-ctl PRIVATE ${LIBSYSTEMD_INCLUDE_DIRS}
        "${CMAKE_BINARY_DIR}/generated/lumen-ctl")
    target_link_libraries(lumen-ctl PRIVATE ${LIBSYSTEMD_LIBRARIES} lx.config)
    lumen_apply_module_properties(lumen-ctl)
else()
    message(STATUS "no libsystemd >= 257 — lumen-ctl and the control socket unavailable")
endif()

# The session's files for runs from the build tree (run-desktop.sh --systemd): the units
# and lumen-session pointing at this build directory. Installed copies are configured at
# install time instead (cmake/LumenInstallSession.cmake).
set(LUMEN_BINDIR "${CMAKE_BINARY_DIR}")
set(LUMEN_DEFAULT_CONFIG "${CMAKE_SOURCE_DIR}/deploy/lumen/config.toml")
foreach(_unit lumen-compositor.service lumen-shell.service lumen-panel.service)
    configure_file("${CMAKE_SOURCE_DIR}/deploy/systemd/${_unit}.in"
        "${CMAKE_BINARY_DIR}/share/systemd/user/${_unit}" @ONLY)
endforeach()
configure_file("${CMAKE_SOURCE_DIR}/deploy/systemd/lumen-shutdown.target"
    "${CMAKE_BINARY_DIR}/share/systemd/user/lumen-shutdown.target" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/scripts/lumen-session.in"
    "${CMAKE_BINARY_DIR}/lumen-session" @ONLY
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
                     WORLD_READ WORLD_EXECUTE)
configure_file("${CMAKE_SOURCE_DIR}/deploy/wayland-sessions/lumen.desktop.in"
    "${CMAKE_BINARY_DIR}/share/wayland-sessions/lumen.desktop" @ONLY)
configure_file("${CMAKE_SOURCE_DIR}/deploy/applications/org.lumen.Settings.desktop.in"
    "${CMAKE_BINARY_DIR}/share/applications/org.lumen.Settings.desktop" @ONLY)
configure_file("${CMAKE_SOURCE_DIR}/deploy/applications/org.lumen.UIDemo.desktop"
    "${CMAKE_BINARY_DIR}/share/applications/org.lumen.UIDemo.desktop" COPYONLY)
configure_file("${CMAKE_SOURCE_DIR}/deploy/applications/org.lumen.Performance.desktop"
    "${CMAKE_BINARY_DIR}/share/applications/org.lumen.Performance.desktop" COPYONLY)

# Diagnostic: exercises lx.input alone, so "typing does nothing" can be narrowed to
# permissions, devices, translation or routing instead of testing all four at once.
add_executable(lumen-input-probe executables/lumen-input-probe/main.cpp)
target_link_libraries(lumen-input-probe PRIVATE lx.input lx.session lx.trace)
lumen_apply_module_properties(lumen-input-probe)
lumen_link_platform(lumen-input-probe)

# lumen-hello's window tree, a module of its own: test_app_window drives the same tree.
add_library(lumen-hello-ui STATIC)
target_sources(lumen-hello-ui PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
    BASE_DIRS ${CMAKE_SOURCE_DIR} FILES executables/lumen-hello/hello_ui.cppm
    executables/lumen-hello/icon.cppm)
target_link_libraries(lumen-hello-ui PUBLIC lx.ui)
lumen_apply_module_properties(lumen-hello-ui)
add_executable(lumen-hello executables/lumen-hello/main.cpp)
target_link_libraries(lumen-hello PRIVATE lx.app lumen-hello-ui)
lumen_apply_module_properties(lumen-hello)
lumen_check_executable_layers(lumen-hello lx.app)

# The interactive gallery and its tests share the same native describer.
add_library(lumen-ui-demo-ui STATIC)
target_sources(lumen-ui-demo-ui PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
    BASE_DIRS ${CMAKE_SOURCE_DIR} FILES executables/lumen-ui-demo/demo_ui.cppm)
target_link_libraries(lumen-ui-demo-ui PUBLIC lx.ui PRIVATE lx.foundation lx.gfx lx.layout lx.trace)
lumen_apply_module_properties(lumen-ui-demo-ui)
add_executable(lumen-ui-demo executables/lumen-ui-demo/main.cpp)
target_link_libraries(lumen-ui-demo PRIVATE lx.app lx.trace lx.ui lumen-ui-demo-ui)
lumen_apply_module_properties(lumen-ui-demo)
lumen_check_executable_layers(lumen-ui-demo lx.app)

# lumen-perf: EFL's elementary_perf on lx.ui — its six animated-rectangle workloads, pacing and
# FPS accounting, so the two compositors' numbers compare. The pure half (test table, motion,
# accounting, stdout lines, CLI) is a module of its own: test_lumen_perf drives the shipped code.
add_library(lumen-perf-core STATIC)
target_sources(lumen-perf-core PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
    BASE_DIRS ${CMAKE_SOURCE_DIR} FILES executables/lumen-perf/perf_core.cppm)
target_link_libraries(lumen-perf-core PUBLIC lx.foundation)
lumen_apply_module_properties(lumen-perf-core)
add_library(lumen-perf-ui STATIC)
target_sources(lumen-perf-ui PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
    BASE_DIRS ${CMAKE_SOURCE_DIR} FILES executables/lumen-perf/perf_ui.cppm)
target_link_libraries(lumen-perf-ui PUBLIC lumen-perf-core lx.ui lx.ui.host lx.runtime)
lumen_apply_module_properties(lumen-perf-ui)
add_executable(lumen-perf executables/lumen-perf/main.cpp)
target_link_libraries(lumen-perf PRIVATE lx.app lumen-perf-ui)
lumen_apply_module_properties(lumen-perf)
lumen_check_executable_layers(lumen-perf lx.app)

# lumen-video (the phase-0 video probe's successor): libmpv's render API
# (MPV_RENDER_API_OPENGL) onto a wl_subsurface below the app window's translucent surface,
# lx.ui draws the overlay controls. The controls' UI module is a static lib of its own,
# test_video_ui drives the same tree headlessly. System libmpv only; without it (or the
# EGL/Wayland client glue the video path needs) the executable is skipped.
set(LUMEN_VIDEO_BUILT FALSE)
if(LUMEN_BUILD_VIDEO)
    if(PkgConfig_FOUND)
        pkg_check_modules(LUMEN_MPV QUIET IMPORTED_TARGET mpv)
        pkg_check_modules(LUMEN_WAYLAND_EGL QUIET IMPORTED_TARGET wayland-egl)
    endif()
    if(LUMEN_MPV_FOUND AND LUMEN_WAYLAND_EGL_FOUND AND WAYLAND_FOUND AND LIBEGL_FOUND)
        add_library(lumen-video-ui STATIC)
        target_sources(lumen-video-ui PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
            BASE_DIRS ${CMAKE_SOURCE_DIR} FILES executables/lumen-video/player_ui.cppm)
        target_link_libraries(lumen-video-ui PUBLIC lx.ui lx.runtime lx.wayland.client
            PRIVATE lx.foundation)
        lumen_apply_module_properties(lumen-video-ui)
        add_executable(lumen-video executables/lumen-video/main.cpp)
        target_link_libraries(lumen-video PRIVATE lx.app lx.trace lumen-video-ui
            PkgConfig::LUMEN_MPV ${LIBEGL_LIBRARIES} ${WAYLAND_LIBRARIES}
            ${LUMEN_WAYLAND_EGL_LIBRARIES})
        target_include_directories(lumen-video PRIVATE ${LUMEN_MPV_INCLUDE_DIRS}
            ${LIBEGL_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS} ${LUMEN_WAYLAND_EGL_INCLUDE_DIRS})
        lumen_apply_module_properties(lumen-video)
        lumen_check_executable_layers(lumen-video lx.app)
        set(LUMEN_VIDEO_BUILT TRUE)
    else()
        message(STATUS "lumen-video skipped: needs libmpv, wayland-client, wayland-egl and "
            "EGL (pkg-config)")
    endif()
endif()

# The greeter uses the seat and KMS directly, without a Wayland client or server.
if(LUMEN_BUILD_DM)
    if(NOT LIBSYSTEMD_FOUND OR NOT XKBCOMMON_FOUND OR NOT LIBDRM_FOUND OR NOT LIBINPUT_FOUND OR NOT LIBUDEV_FOUND OR NOT HARFBUZZ_FOUND)
        message(FATAL_ERROR "lumen-dm needs systemd, libdrm, libinput, libudev, xkbcommon and text rendering")
    endif()
    # greetd is an absolute dependency, not a documented side note: authentication runs
    # through its PAM stack, and the split-VT broker package (deploy/lumen-dm/broker/)
    # depends on it while supplying the patched daemon (lumen-greetd-split-vt), canonical
    # lumen-dm.service and /etc/lumen-dm/greetd.toml. Failing configure here keeps an
    # install from ever producing a display manager on a machine without the PAM stack.
    find_program(LUMEN_GREETD_PROGRAM greetd)
    if(NOT LUMEN_GREETD_PROGRAM)
        message(FATAL_ERROR
            "lumen-dm requires greetd's PAM stack and the split-VT broker daemon "
            "(deploy/lumen-dm/broker/, which depends on greetd). Build and install "
            "deploy/lumen-dm/broker (Arch: cd deploy/lumen-dm/broker && makepkg -si) or "
            "configure -DLUMEN_BUILD_DM=OFF for a console-only build.")
    endif()
    pkg_check_modules(LUMEN_DM_JSON REQUIRED IMPORTED_TARGET json-c>=0.15)
    add_executable(lumen-dm executables/lumen-dm/main.cpp executables/lumen-dm/greetd.cpp
        executables/lumen-dm/kms_host.cpp)
    target_link_libraries(lumen-dm PRIVATE lx.ui lx.scene lx.layout lx.text lx.gfx lx.runtime
        lx.foundation lx.trace lx.drm lx.input lx.session PkgConfig::LUMEN_DM_JSON)
    target_include_directories(lumen-dm PRIVATE ${XKBCOMMON_INCLUDE_DIRS})
    target_link_libraries(lumen-dm PRIVATE ${XKBCOMMON_LINK_LIBRARIES})
    lumen_apply_module_properties(lumen-dm)
    lumen_check_executable_layers(lumen-dm lx.ui)
endif()

# lumen-settings' UI module (ADR-013): the schema-driven surface over lx.config + lx.ui;
# the Varlink health polls live in the :ipc partition (libsystemd, like the control socket).
add_library(lumen-settings-ui STATIC)
set(LUMEN_SETTINGS_UI_SOURCES executables/lumen-settings/settings_ui.cppm
    executables/lumen-settings/ipc.cppm
    executables/lumen-settings/displays.cppm)
target_sources(lumen-settings-ui PUBLIC FILE_SET CXX_MODULES TYPE CXX_MODULES
    BASE_DIRS ${CMAKE_SOURCE_DIR} FILES ${LUMEN_SETTINGS_UI_SOURCES})
target_link_libraries(lumen-settings-ui PUBLIC lx.ui lx.config)
if(LUMEN_HAS_VARLINK)
    target_compile_definitions(lumen-settings-ui PRIVATE LUMEN_SETTINGS_HAS_VARLINK=1)
    target_include_directories(lumen-settings-ui PRIVATE ${LIBSYSTEMD_INCLUDE_DIRS})
    target_link_libraries(lumen-settings-ui PUBLIC ${LIBSYSTEMD_LIBRARIES})
endif()
if(WAYLAND_FOUND AND TARGET lumen-protocol-glue)
    # The client glue carries the generated wlr-output-management headers (PUBLIC includes)
    # and the LUMEN_PROTOCOL_* gates.
    target_link_libraries(lumen-settings-ui PUBLIC lumen-protocol-glue ${WAYLAND_LIBRARIES})
    target_compile_definitions(lumen-settings-ui PRIVATE LUMEN_SETTINGS_HAS_OUTPUT_MANAGEMENT=1)
endif()
lumen_apply_module_properties(lumen-settings-ui)
add_executable(lumen-settings executables/lumen-settings/main.cpp)
target_link_libraries(lumen-settings PRIVATE lx.app lumen-settings-ui)
if(XKBCOMMON_FOUND)
    target_compile_definitions(lumen-settings PRIVATE LUMEN_SETTINGS_HAS_XKBCOMMON=1)
    target_include_directories(lumen-settings PRIVATE ${XKBCOMMON_INCLUDE_DIRS})
endif()
lumen_apply_module_properties(lumen-settings)
lumen_check_executable_layers(lumen-settings lx.app)

# Demo client: needs xdg-shell *client* glue, which the server-side codegen does not emit.
if(WAYLAND_FOUND AND LUMEN_HAS_WAYLAND_SCANNER)
    set(LUMEN_XDG_SHELL_XML "${CMAKE_SOURCE_DIR}/protocols/upstream/stable/xdg-shell/xdg-shell.xml")
    if(NOT EXISTS "${LUMEN_XDG_SHELL_XML}")
        pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
        set(LUMEN_XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
    endif()

    if(EXISTS "${LUMEN_XDG_SHELL_XML}")
        set(LUMEN_CLOUDS_GEN "${CMAKE_BINARY_DIR}/generated/clients")
        file(MAKE_DIRECTORY "${LUMEN_CLOUDS_GEN}")
        add_custom_command(
            OUTPUT "${LUMEN_CLOUDS_GEN}/xdg-shell-client-protocol.h"
            COMMAND "${WAYLAND_SCANNER_EXE}" client-header "${LUMEN_XDG_SHELL_XML}"
                    "${LUMEN_CLOUDS_GEN}/xdg-shell-client-protocol.h"
            DEPENDS "${LUMEN_XDG_SHELL_XML}"
            VERBATIM
        )
        add_custom_command(
            OUTPUT "${LUMEN_CLOUDS_GEN}/xdg-shell-protocol.c"
            COMMAND "${WAYLAND_SCANNER_EXE}" private-code "${LUMEN_XDG_SHELL_XML}"
                    "${LUMEN_CLOUDS_GEN}/xdg-shell-protocol.c"
            DEPENDS "${LUMEN_XDG_SHELL_XML}"
            VERBATIM
        )

        add_executable(lumen-clouds
            executables/lumen-clouds/main.cpp
            "${LUMEN_CLOUDS_GEN}/xdg-shell-protocol.c"
            "${LUMEN_CLOUDS_GEN}/xdg-shell-client-protocol.h"
        )
        target_include_directories(lumen-clouds PRIVATE "${LUMEN_CLOUDS_GEN}")
        lumen_link_platform(lumen-clouds)
        target_link_libraries(lumen-clouds PRIVATE m)

        # Interactive move/resize demo. Hovering its border sets resize cursors through
        # wp_cursor_shape_v1 when that protocol's XML is available; the glue references
        # zwp_tablet_tool_v2, so tablet-v2 interface code is generated alongside it.
        add_executable(lumen-square
            executables/lumen-square/main.cpp
            "${LUMEN_CLOUDS_GEN}/xdg-shell-protocol.c"
            "${LUMEN_CLOUDS_GEN}/xdg-shell-client-protocol.h"
        )
        set(LUMEN_CURSOR_SHAPE_XML "${CMAKE_SOURCE_DIR}/protocols/upstream/staging/cursor-shape/cursor-shape-v1.xml")
        set(LUMEN_TABLET_XML "${CMAKE_SOURCE_DIR}/protocols/upstream/unstable/tablet/tablet-unstable-v2.xml")
        if(EXISTS "${LUMEN_CURSOR_SHAPE_XML}" AND EXISTS "${LUMEN_TABLET_XML}")
            add_custom_command(
                OUTPUT "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-client-protocol.h"
                COMMAND "${WAYLAND_SCANNER_EXE}" client-header "${LUMEN_CURSOR_SHAPE_XML}"
                        "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-client-protocol.h"
                DEPENDS "${LUMEN_CURSOR_SHAPE_XML}"
                VERBATIM
            )
            add_custom_command(
                OUTPUT "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-protocol.c"
                COMMAND "${WAYLAND_SCANNER_EXE}" private-code "${LUMEN_CURSOR_SHAPE_XML}"
                        "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-protocol.c"
                DEPENDS "${LUMEN_CURSOR_SHAPE_XML}"
                VERBATIM
            )
            add_custom_command(
                OUTPUT "${LUMEN_CLOUDS_GEN}/tablet-unstable-v2-protocol.c"
                COMMAND "${WAYLAND_SCANNER_EXE}" private-code "${LUMEN_TABLET_XML}"
                        "${LUMEN_CLOUDS_GEN}/tablet-unstable-v2-protocol.c"
                DEPENDS "${LUMEN_TABLET_XML}"
                VERBATIM
            )
            target_sources(lumen-square PRIVATE
                "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-protocol.c"
                "${LUMEN_CLOUDS_GEN}/cursor-shape-v1-client-protocol.h"
                "${LUMEN_CLOUDS_GEN}/tablet-unstable-v2-protocol.c"
            )
            target_compile_definitions(lumen-square PRIVATE LUMEN_SQUARE_HAS_CURSOR_SHAPE)
        else()
            message(STATUS "cursor-shape-v1.xml not found — lumen-square builds without resize cursors")
        endif()
        # xdg-toplevel-drag-v1 (staging): lumen-square --toplevel-drag starts a data-device
        # drag whose attached toplevel the compositor moves with the pointer. Client glue
        # generated the same way as the cursor-shape one above.
        set(LUMEN_TOPLEVEL_DRAG_XML "${CMAKE_SOURCE_DIR}/protocols/upstream/staging/xdg-toplevel-drag/xdg-toplevel-drag-v1.xml")
        if(EXISTS "${LUMEN_TOPLEVEL_DRAG_XML}")
            add_custom_command(
                OUTPUT "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-client-protocol.h"
                COMMAND "${WAYLAND_SCANNER_EXE}" client-header "${LUMEN_TOPLEVEL_DRAG_XML}"
                        "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-client-protocol.h"
                DEPENDS "${LUMEN_TOPLEVEL_DRAG_XML}"
                VERBATIM
            )
            add_custom_command(
                OUTPUT "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-protocol.c"
                COMMAND "${WAYLAND_SCANNER_EXE}" private-code "${LUMEN_TOPLEVEL_DRAG_XML}"
                        "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-protocol.c"
                DEPENDS "${LUMEN_TOPLEVEL_DRAG_XML}"
                VERBATIM
            )
            target_sources(lumen-square PRIVATE
                "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-protocol.c"
                "${LUMEN_CLOUDS_GEN}/xdg-toplevel-drag-v1-client-protocol.h"
            )
            target_compile_definitions(lumen-square PRIVATE LUMEN_SQUARE_HAS_TOPLEVEL_DRAG)
        else()
            message(STATUS "xdg-toplevel-drag-v1.xml not found — lumen-square builds without --toplevel-drag")
        endif()
        target_include_directories(lumen-square PRIVATE "${LUMEN_CLOUDS_GEN}")
        lumen_link_platform(lumen-square)

        # Deterministic protocol client for scripts/app-smoke.sh (popups, layer shell,
        # selections). Its client glue is lumen-protocol-glue's — every manifest protocol —
        # rather than private copies, which would define xdg_wm_base_interface twice.
        if(LUMEN_BUILD_TESTS AND TARGET lumen-protocol-glue)
            add_executable(lumen-probe tests/clients/lumen-probe.cpp tests/clients/lumen-probe-output-mgmt.cpp
                tests/clients/lumen-probe-compat.cpp tests/clients/lumen-probe-window.cpp
                tests/clients/lumen-probe-pointer.cpp tests/clients/lumen-probe-capture.cpp
                tests/clients/lumen-probe-input.cpp tests/clients/lumen-probe-tablet.cpp
                tests/clients/lumen-probe-workspace.cpp
                tests/clients/lumen-probe-wlr-toplevel.cpp tests/clients/lumen-probe-sni.cpp)
            target_link_libraries(lumen-probe PRIVATE lumen-protocol-glue)
            lumen_link_platform(lumen-probe)
            target_compile_definitions(lumen-probe PRIVATE LUMEN_PROBE_HAS_LAYER_SHELL)
        endif()
    else()
        message(STATUS "xdg-shell.xml not found — skipping lumen-clouds and lumen-square")
    endif()
else()
    message(STATUS "wayland-client/scanner unavailable — skipping lumen-clouds and lumen-square")
endif()

# ── Portal backend: xdg-desktop-portal-lumen (design-app-compat-capture Part E) ─
# Screenshot/PickColor for xdg-desktop-portal and the ScreenCast source chooser of
# xdg-desktop-portal-wlr. A Wayland client (the overlay draws with lx.shell's shm canvas)
# and a D-Bus service (sd-bus); without libpng it builds but cannot write files.
set(LUMEN_PORTAL_BUILT FALSE)
if(LUMEN_BUILD_PORTAL)
    if(LIBSYSTEMD_FOUND AND WAYLAND_FOUND AND TARGET lumen-protocol-glue)
        lumen_add_module_library(lx.portal modules/lx.portal
            DEPENDS lx.foundation lx.trace lx.text lx.ui lx.ui.host lx.wayland.client
                lx.runtime lx.gfx lx.layout lx.shell lx.config)
        target_link_libraries(lx.portal PRIVATE lumen-protocol-glue)
        target_compile_definitions(lx.portal PRIVATE LUMEN_PORTAL_WAYLAND=1 LUMEN_PORTAL_DBUS=1)
        target_include_directories(lx.portal PRIVATE ${WAYLAND_INCLUDE_DIRS} ${LIBSYSTEMD_INCLUDE_DIRS})
        target_link_libraries(lx.portal PUBLIC ${WAYLAND_LIBRARIES} ${LIBSYSTEMD_LIBRARIES})
        if(LIBPNG_FOUND)
            target_compile_definitions(lx.portal PRIVATE LUMEN_PORTAL_PNG=1)
            target_include_directories(lx.portal PRIVATE ${LIBPNG_INCLUDE_DIRS})
            target_link_libraries(lx.portal PUBLIC ${LIBPNG_LINK_LIBRARIES})
        else()
            message(STATUS "libpng not found — xdg-desktop-portal-lumen cannot save screenshots")
        endif()
        add_executable(xdg-desktop-portal-lumen executables/xdg-desktop-portal-lumen/main.cpp)
        target_link_libraries(xdg-desktop-portal-lumen PRIVATE lx.portal)
        lumen_apply_module_properties(xdg-desktop-portal-lumen)
        lumen_check_executable_layers(xdg-desktop-portal-lumen lx.portal)
        set(LUMEN_PORTAL_BUILT TRUE)

        # Deploy files: installed ones are configured at install time against the prefix
        # (cmake/LumenInstallSession.cmake); the build tree gets its own copies under share/
        # (pointing at the build tree) for run-desktop.sh sessions.
        set(LUMEN_PORTAL_EXEC "$<TARGET_FILE:xdg-desktop-portal-lumen>")
        set(LUMEN_SHARE_DIR "${CMAKE_BINARY_DIR}/share")
        # The D-Bus service and its unit for a build-tree systemd session (run-desktop.sh
        # --systemd links them into $XDG_RUNTIME_DIR for that run only).
        foreach(_f org.freedesktop.impl.portal.desktop.lumen.service xdg-desktop-portal-lumen.service)
            set(_src "${CMAKE_SOURCE_DIR}/deploy/portal/${_f}.in")
            set(_dst "${LUMEN_SHARE_DIR}/dbus-1/services/${_f}")
            if(_f STREQUAL "xdg-desktop-portal-lumen.service")
                set(_src "${CMAKE_SOURCE_DIR}/deploy/systemd/${_f}.in")
                set(_dst "${LUMEN_SHARE_DIR}/systemd/user/${_f}")
            endif()
            file(READ "${_src}" _content)
            string(REPLACE "@LUMEN_PORTAL_EXEC@" "${LUMEN_PORTAL_EXEC}" _content "${_content}")
            file(GENERATE OUTPUT "${_dst}" CONTENT "${_content}")
        endforeach()
        file(MAKE_DIRECTORY "${LUMEN_SHARE_DIR}/xdg-desktop-portal/portals"
            "${LUMEN_SHARE_DIR}/xdg/xdg-desktop-portal-wlr")
        configure_file("${CMAKE_SOURCE_DIR}/deploy/portal/lumen.portal"
            "${LUMEN_SHARE_DIR}/xdg-desktop-portal/portals/lumen.portal" COPYONLY)
        configure_file("${CMAKE_SOURCE_DIR}/deploy/portal/lumen-portals.conf"
            "${LUMEN_SHARE_DIR}/xdg-desktop-portal/lumen-portals.conf" COPYONLY)
        # The chooser path is the built binary's, known only at generate time.
        file(READ "${CMAKE_SOURCE_DIR}/deploy/xdg/xdg-desktop-portal-wlr/Lumen.in" _xdpw)
        string(REPLACE "@LUMEN_PORTAL_EXEC@" "$<TARGET_FILE:xdg-desktop-portal-lumen>" _xdpw "${_xdpw}")
        file(GENERATE OUTPUT "${LUMEN_SHARE_DIR}/xdg/xdg-desktop-portal-wlr/Lumen" CONTENT "${_xdpw}")
    else()
        message(STATUS "xdg-desktop-portal-lumen skipped: needs libsystemd, wayland-client and the protocol glue")
    endif()
endif()

# Portal client for app-smoke group Z: the frontend's Screenshot/PickColor/ScreenCast, and a
# PipeWire consumer of the cast (libpipewire optional: without it the stream is not read).
if(LUMEN_BUILD_TESTS AND LIBSYSTEMD_FOUND)
    if(PkgConfig_FOUND)
        pkg_check_modules(PIPEWIRE QUIET libpipewire-0.3)
    endif()
    add_executable(lumen-portal-probe tests/clients/lumen-portal-probe.cpp)
    target_compile_features(lumen-portal-probe PRIVATE cxx_std_20)
    target_include_directories(lumen-portal-probe PRIVATE ${LIBSYSTEMD_INCLUDE_DIRS})
    target_link_libraries(lumen-portal-probe PRIVATE ${LIBSYSTEMD_LIBRARIES} m)
    if(PIPEWIRE_FOUND)
        target_compile_definitions(lumen-portal-probe PRIVATE LUMEN_PROBE_HAS_PIPEWIRE=1)
        target_include_directories(lumen-portal-probe PRIVATE ${PIPEWIRE_INCLUDE_DIRS})
        target_compile_options(lumen-portal-probe PRIVATE ${PIPEWIRE_CFLAGS_OTHER})
        target_link_libraries(lumen-portal-probe PRIVATE ${PIPEWIRE_LIBRARIES})
    else()
        message(STATUS "libpipewire not found — lumen-portal-probe cannot read ScreenCast streams")
    endif()
endif()

# ── Install ──────────────────────────────────────────────────────────────────
# Every destination is relative to the prefix, so `cmake --install build --prefix DIR`
# installs a complete, self-consistent tree into DIR (the session files name DIR's paths).
include(GNUInstallDirs)
# Collect after all optional modules have been declared, including protocol and portal DSOs.
get_property(_lumen_module_targets GLOBAL PROPERTY LUMEN_MODULE_TARGETS)
install(TARGETS ${_lumen_module_targets}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

# Compute paths between install directories, without embedding the configured prefix.
file(RELATIVE_PATH _lumen_bin_to_lib "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
file(RELATIVE_PATH _lumen_libexec_to_lib "${CMAKE_INSTALL_FULL_LIBEXECDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
foreach(_target lumen-compositor lumen-shell lumen-panel lumen-settings lumen-ui-demo lumen-ctl)
    if(TARGET ${_target})
        set_target_properties(${_target} PROPERTIES
            BUILD_RPATH_USE_ORIGIN ON
            INSTALL_RPATH "$ORIGIN/${_lumen_bin_to_lib}"
            INSTALL_RPATH_USE_LINK_PATH FALSE)
        target_link_options(${_target} PRIVATE "LINKER:--enable-new-dtags")
    endif()
endforeach()
if(LUMEN_PORTAL_BUILT)
    set_target_properties(xdg-desktop-portal-lumen PROPERTIES
        BUILD_RPATH_USE_ORIGIN ON
        INSTALL_RPATH "$ORIGIN/${_lumen_libexec_to_lib}"
        INSTALL_RPATH_USE_LINK_PATH FALSE)
    target_link_options(xdg-desktop-portal-lumen PRIVATE "LINKER:--enable-new-dtags")
endif()
install(TARGETS lumen-compositor lumen-shell lumen-panel lumen-settings lumen-ui-demo
    lumen-perf
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(LUMEN_VIDEO_BUILT)
    install(TARGETS lumen-video RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(TARGET lumen-ctl)
    install(TARGETS lumen-ctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(DIRECTORY protocols/ DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen/protocols
    FILES_MATCHING PATTERN "*.xml" PATTERN "*.toml")
# The documented configuration (every key at its default): a template to copy to
# ~/.config/lumen/config.toml, not a layer itself (lumen-ctl config defaults prints it too).
install(FILES deploy/lumen/config.toml DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen)
# The bundled UI and mono fonts with their licenses (lx.text:faces finds them here).
install(DIRECTORY assets/fonts/ DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen/fonts)
# The compiled bundled themes and the Lucide icons with their licenses (lx.ui finds them here).
install(FILES ${LUMEN_THEME_OUTPUTS} DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen/themes)
# They are compiled from Zed's MIT-licensed one.json: its notice goes with them.
install(FILES assets/themes/one/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen/themes
    RENAME LICENSE-one)
install(DIRECTORY assets/icons/ DESTINATION ${CMAKE_INSTALL_DATADIR}/lumen/icons)
# The lumen-perf app icon: hicolor scalable, so the desktop entry's Icon=
# resolves through the standard icon-theme search path.
install(FILES deploy/icons/org.lumen.Performance.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# The Enlightenment cursor theme, on the standard Xcursor search path (the
# loader's default_search_path: XDG data home, then the data dirs' icons).
# Install the source art and generator alongside the derived files and notices.
install(DIRECTORY assets/cursors/enlightenment/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/Enlightenment)
install(DIRECTORY assets/cursors/enlightenment-src/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/Enlightenment/source
    FILES_MATCHING PATTERN "*.png" PATTERN "make_theme.py" PATTERN "__pycache__" EXCLUDE)
if(LUMEN_PORTAL_BUILT)
    install(TARGETS xdg-desktop-portal-lumen RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
    install(FILES deploy/portal/lumen.portal
        DESTINATION ${CMAKE_INSTALL_DATADIR}/xdg-desktop-portal/portals)
    install(FILES deploy/portal/lumen-portals.conf
        DESTINATION ${CMAKE_INSTALL_DATADIR}/xdg-desktop-portal)
endif()
# The session: systemd user units, share/wayland-sessions/lumen.desktop, bin/lumen-session
# and the portal service files, configured with the install prefix's paths. The unit
# directory: LUMEN_SYSTEMD_USER_UNIT_DIR if set; systemd's own (pkg-config) for /usr;
# else <prefix>/lib/systemd/user. Nothing is enabled: lumen-session starts the session.
set(LUMEN_SYSTEMD_USER_UNIT_DIR "" CACHE STRING
    "systemd user unit directory (empty: systemd's for /usr, else <prefix>/lib/systemd/user)")
set(_lumen_unit_dir_usr "")
if(PkgConfig_FOUND)
    pkg_get_variable(_lumen_unit_dir_usr systemd systemduserunitdir)
endif()
if(LUMEN_BUILD_DM)
    set_target_properties(lumen-dm PROPERTIES
        BUILD_RPATH_USE_ORIGIN ON
        INSTALL_RPATH "$ORIGIN/${_lumen_libexec_to_lib}"
        INSTALL_RPATH_USE_LINK_PATH FALSE)
    target_link_options(lumen-dm PRIVATE "LINKER:--enable-new-dtags")
    install(TARGETS lumen-dm RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
    pkg_get_variable(_lumen_sysusers_dir_usr systemd sysusersdir)
endif()
install(CODE "
    set(LUMEN_SOURCE_DIR \"${CMAKE_SOURCE_DIR}\")
    set(LUMEN_BINARY_DIR \"${CMAKE_BINARY_DIR}\")
    set(LUMEN_STAGE_DIR \"${CMAKE_BINARY_DIR}/install-stage\")
    set(LUMEN_UNIT_DIR_OVERRIDE \"${LUMEN_SYSTEMD_USER_UNIT_DIR}\")
    set(LUMEN_SYSTEMD_UNIT_DIR_USR \"${_lumen_unit_dir_usr}\")
    set(LUMEN_PORTAL_BUILT ${LUMEN_PORTAL_BUILT})
    set(LUMEN_DM_BUILT ${LUMEN_BUILD_DM})
    set(LUMEN_SYSTEMD_SYSUSERS_DIR_USR \"${_lumen_sysusers_dir_usr}\")
    set(LUMEN_BINDIR_REL \"${CMAKE_INSTALL_BINDIR}\")
    set(LUMEN_LIBEXECDIR_REL \"${CMAKE_INSTALL_LIBEXECDIR}\")
    set(LUMEN_DATADIR_REL \"${CMAKE_INSTALL_DATADIR}\")
    set(LUMEN_UNIT_SERVICE_TYPE \"${LUMEN_UNIT_SERVICE_TYPE}\")
    set(LUMEN_UNIT_EXEC_RELOAD \"${LUMEN_UNIT_EXEC_RELOAD}\")
")
install(SCRIPT cmake/LumenInstallSession.cmake)

enable_testing()

# wl-scanner-cpp golden: generate + compile smoke (always registered; needs built scanner)
add_test(
    NAME scanner_golden
    COMMAND
        bash "${CMAKE_SOURCE_DIR}/tests/test_scanner_golden.sh"
        "$<TARGET_FILE:wl-scanner-cpp>"
        "${CMAKE_SOURCE_DIR}"
        "${CMAKE_BINARY_DIR}/scanner-golden"
        "${CMAKE_CXX_COMPILER}"
)
set_tests_properties(scanner_golden PROPERTIES
    DEPENDS wl-scanner-cpp
)

# Layer-graph invariant (AGENTS.md §3.1 / docs/uml/01-package-layers.mmd):
# dependencies flow downward only. Mechanical enforcement — the one tired
# reviewer was the entire enforcement of the project's central invariant
# before this. A new module must join LAYERS in the script in the same change
# that adds it (a missing entry is an error, not a default).
add_test(
    NAME layer_graph
    COMMAND python3 "${CMAKE_SOURCE_DIR}/scripts/check-layer-graph.py" --root "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(layer_graph PROPERTIES
    TIMEOUT 60
)

if(LUMEN_BUILD_TESTS)
    if(LUMEN_BUILD_DM)
        add_executable(test_lumen_dm_form executables/lumen-dm/main.cpp
            executables/lumen-dm/greetd.cpp executables/lumen-dm/kms_host.cpp)
        target_compile_definitions(test_lumen_dm_form PRIVATE LUMEN_DM_TEST_FORM)
        target_link_libraries(test_lumen_dm_form PRIVATE lx.ui lx.scene lx.layout lx.text lx.gfx
            lx.runtime lx.foundation lx.trace lx.drm lx.input lx.session PkgConfig::LUMEN_DM_JSON
            ${XKBCOMMON_LINK_LIBRARIES})
        target_include_directories(test_lumen_dm_form PRIVATE ${XKBCOMMON_INCLUDE_DIRS})
        lumen_apply_module_properties(test_lumen_dm_form)
        add_test(NAME test_lumen_dm_form COMMAND test_lumen_dm_form)
        add_executable(test_lumen_dm tests/test_lumen_dm.cpp executables/lumen-dm/greetd.cpp)
        target_link_libraries(test_lumen_dm PRIVATE lx.runtime lx.foundation PkgConfig::LUMEN_DM_JSON)
        target_include_directories(test_lumen_dm PRIVATE tests executables/lumen-dm)
        lumen_apply_module_properties(test_lumen_dm)
        add_test(NAME test_lumen_dm COMMAND test_lumen_dm)
        add_test(NAME test_lumen_dm_install
            COMMAND python3 "${CMAKE_SOURCE_DIR}/tests/test_lumen_dm_install.py"
                "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}" "${CMAKE_COMMAND}")
    endif()

    add_executable(test_result tests/test_result.cpp)
    target_link_libraries(test_result PRIVATE lx.foundation)
    lumen_apply_module_properties(test_result)
    target_include_directories(test_result PRIVATE tests)
    add_test(NAME test_result COMMAND test_result)

    # The configuration file (design-session-and-wm Part 2): lx.config alone, and the
    # documented default file it must parse to the defaults.
    add_executable(test_config tests/test_config.cpp)
    target_link_libraries(test_config PRIVATE lx.config)
    lumen_apply_module_properties(test_config)
    target_compile_definitions(test_config PRIVATE LUMEN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_include_directories(test_config PRIVATE tests)
    add_test(NAME test_config COMMAND test_config)

    # ADR-014 4.2: the [panel] item switches — schema round-trip (descriptor rows, defaults,
    # false parses, live reload) and the documented file's section.
    add_executable(test_panel_config tests/test_panel_config.cpp)
    target_link_libraries(test_panel_config PRIVATE lx.config)
    lumen_apply_module_properties(test_panel_config)
    target_compile_definitions(test_panel_config PRIVATE LUMEN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_include_directories(test_panel_config PRIVATE tests)
    add_test(NAME test_panel_config COMMAND test_panel_config)

    # ADR-013 Phase C: the user layer's splice editor (lx.config:edit).
    add_executable(test_config_edit tests/test_config_edit.cpp)
    target_link_libraries(test_config_edit PRIVATE lx.config)
    lumen_apply_module_properties(test_config_edit)
    target_compile_definitions(test_config_edit PRIVATE LUMEN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_include_directories(test_config_edit PRIVATE tests)
    add_test(NAME test_config_edit COMMAND test_config_edit)

    # Pointer device settings: the configuration → libinput setter calls (recording ops).
    add_executable(test_input_config tests/test_input_config.cpp)
    target_link_libraries(test_input_config PRIVATE lx.compositor lx.input lx.config)
    lumen_apply_module_properties(test_input_config)
    lumen_link_platform(test_input_config)
    target_include_directories(test_input_config PRIVATE tests)
    add_test(NAME test_input_config COMMAND test_input_config)

    # The LUMEN_THEME the compositor exports ([ui] → the value applications start with).
    add_executable(test_theme_env tests/test_theme_env.cpp)
    target_link_libraries(test_theme_env PRIVATE lx.compositor lx.config)
    lumen_apply_module_properties(test_theme_env)
    lumen_link_platform(test_theme_env)
    target_include_directories(test_theme_env PRIVATE tests)
    add_test(NAME test_theme_env COMMAND test_theme_env)

    # The session (design-session-and-wm Part 1): health levels, logind session discovery,
    # the control socket, lumen-session against a fake systemctl.
    add_executable(test_health tests/test_health.cpp)
    target_link_libraries(test_health PRIVATE lx.health)
    lumen_apply_module_properties(test_health)
    target_include_directories(test_health PRIVATE tests)
    add_test(NAME test_health COMMAND test_health)

    add_executable(test_session_discovery tests/test_session_discovery.cpp)
    target_link_libraries(test_session_discovery PRIVATE lx.session)
    lumen_apply_module_properties(test_session_discovery)
    lumen_link_platform(test_session_discovery)
    target_include_directories(test_session_discovery PRIVATE tests)
    add_test(NAME test_session_discovery COMMAND test_session_discovery)

    # Client identification through peer pidfds (SO_PEERPIDFD): the privileged-shell and
    # sandbox checks against an exited peer, and the SO_PEERCRED-only fallback.
    add_executable(test_peer_pidfd tests/test_peer_pidfd.cpp)
    target_link_libraries(test_peer_pidfd PRIVATE lx.wayland.server)
    lumen_apply_module_properties(test_peer_pidfd)
    lumen_link_platform(test_peer_pidfd)
    target_include_directories(test_peer_pidfd PRIVATE tests)
    add_test(NAME test_peer_pidfd COMMAND test_peer_pidfd)

    add_executable(test_fd_limit tests/test_fd_limit.cpp)
    target_link_libraries(test_fd_limit PRIVATE lx.session)
    lumen_apply_module_properties(test_fd_limit)
    lumen_link_platform(test_fd_limit)
    target_include_directories(test_fd_limit PRIVATE tests)
    add_test(NAME test_fd_limit COMMAND test_fd_limit)

    if(LUMEN_HAS_VARLINK)
        add_executable(test_control tests/test_control.cpp)
        target_link_libraries(test_control PRIVATE lx.compositor)
        lumen_apply_module_properties(test_control)
        lumen_link_platform(test_control)
        target_include_directories(test_control PRIVATE tests)
        add_test(NAME test_control COMMAND test_control)
        set_tests_properties(test_control PROPERTIES TIMEOUT 60)
    endif()

    add_test(NAME test_lumen_session
        COMMAND bash "${CMAKE_SOURCE_DIR}/tests/test_lumen_session.sh" "${CMAKE_SOURCE_DIR}"
                "${CMAKE_BINARY_DIR}/test_lumen_session")
    set_tests_properties(test_lumen_session PROPERTIES TIMEOUT 60)

    add_executable(test_logf tests/test_logf.cpp)
    target_link_libraries(test_logf PRIVATE lx.trace)
    lumen_apply_module_properties(test_logf)
    target_include_directories(test_logf PRIVATE tests)
    add_test(NAME test_logf COMMAND test_logf)

    add_executable(test_snapshot tests/test_snapshot.cpp)
    target_link_libraries(test_snapshot PRIVATE lx.scene lx.runtime)
    lumen_apply_module_properties(test_snapshot)
    target_include_directories(test_snapshot PRIVATE tests)
    add_test(NAME test_snapshot COMMAND test_snapshot)

    add_executable(test_primitives tests/test_primitives.cpp)
    target_link_libraries(test_primitives PRIVATE lx.ui lx.scene lx.gfx lx.runtime)
    lumen_apply_module_properties(test_primitives)
    lumen_link_platform(test_primitives)
    target_include_directories(test_primitives PRIVATE tests)
    add_test(NAME test_primitives COMMAND test_primitives)

    add_executable(test_atlas tests/test_atlas.cpp)
    target_link_libraries(test_atlas PRIVATE lx.gfx lx.runtime)
    lumen_apply_module_properties(test_atlas)
    lumen_link_platform(test_atlas)
    target_include_directories(test_atlas PRIVATE tests)
    add_test(NAME test_atlas COMMAND test_atlas)

    # The UI primitive golden images (ADR-010 §8.4): references in tests/golden/ui/*.png,
    # read and written through libpng. LUMEN_UI_GOLDEN_UPDATE=1 rewrites them.
    if(LIBPNG_FOUND)
        add_executable(test_ui_golden tests/test_ui_golden.cpp)
        target_link_libraries(test_ui_golden PRIVATE lx.ui lx.scene lx.gfx lx.runtime lx.a11y
            ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(test_ui_golden)
        lumen_link_platform(test_ui_golden)
        target_include_directories(test_ui_golden PRIVATE tests ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(test_ui_golden PRIVATE
            LUMEN_UI_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden/ui"
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        add_test(NAME test_ui_golden COMMAND test_ui_golden)
        # The component gallery (ADR-010 Phase 3): docs/images/ui-gallery-one-{dark,light}.png
        # are its CPU renderings; --check redraws them (bit for bit) and on GL (G10).
        add_executable(lumen-ui-gallery tests/ui_gallery.cpp)
        target_link_libraries(lumen-ui-gallery PRIVATE lx.ui lx.scene lx.gfx lx.runtime lx.a11y lx.trace
            ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(lumen-ui-gallery)
        lumen_link_platform(lumen-ui-gallery)
        target_include_directories(lumen-ui-gallery PRIVATE tests ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(lumen-ui-gallery PRIVATE
            LUMEN_GALLERY_DIR="${CMAKE_SOURCE_DIR}/docs/images"
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        add_test(NAME ui_gallery COMMAND lumen-ui-gallery --check)
        # The settings app's own face: its real describe() rendered by the CPU UI renderer
        # into a PNG (a dev aid, not a test).
        # The bell-menu anatomy over the real host path: a layer surface and an xdg_popup
        # with the menu's rows (text + quads), for the popup-text damage.
        # An ordinary TU: a module unit cannot hold `main` (its linkage must be external),
        # and CMake rejects a CXX_MODULES entry that provides no interface unit.
        add_executable(popup-probe tests/popup_probe.cpp)
        target_link_libraries(popup-probe PRIVATE lx.ui.host lx.ui lx.wayland.client
            lx.runtime lx.foundation lx.trace lx.text)
        lumen_apply_module_properties(popup-probe)
        lumen_link_platform(popup-probe)
        add_executable(test_shell_menu tests/test_shell_menu.cpp)
        target_link_libraries(test_shell_menu PRIVATE lx.shell lx.compositor lx.ui.host lx.ui
            lx.scene lx.gfx lx.runtime lx.a11y lx.text lx.layout ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(test_shell_menu)
        lumen_link_platform(test_shell_menu)
        target_include_directories(test_shell_menu PRIVATE tests ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(test_shell_menu PRIVATE
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        add_test(NAME test_shell_menu COMMAND test_shell_menu)
        add_executable(lumen-settings-shot tests/settings_shot.cpp)
        target_link_libraries(lumen-settings-shot PRIVATE lx.ui lx.scene lx.gfx lx.runtime
            lx.a11y lx.trace lumen-settings-ui ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(lumen-settings-shot)
        lumen_link_platform(lumen-settings-shot)
        target_include_directories(lumen-settings-shot PRIVATE tests ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(lumen-settings-shot PRIVATE
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        # The Vulkan cases again under VK_LAYER_KHRONOS_validation, which must log no error.
        find_file(LUMEN_VK_VALIDATION_LAYER VkLayer_khronos_validation.json
            PATHS /usr/share/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d
                  /etc/vulkan/explicit_layer.d
            NO_DEFAULT_PATH)
        if(LUMEN_VK_VALIDATION_LAYER)
            add_test(NAME test_ui_golden_vk_validation COMMAND test_ui_golden --filter=vk_)
        endif()
    else()
        message(STATUS "libpng not found — test_ui_golden (UI golden images) not built")
    endif()

    add_executable(test_scene_outputs tests/test_scene_outputs.cpp)
    target_link_libraries(test_scene_outputs PRIVATE lx.scene lx.runtime)
    lumen_apply_module_properties(test_scene_outputs)
    target_include_directories(test_scene_outputs PRIVATE tests)
    add_test(NAME test_scene_outputs COMMAND test_scene_outputs)

    add_executable(test_damage_region tests/test_damage_region.cpp)
    target_link_libraries(test_damage_region PRIVATE lx.scene lx.gfx lx.runtime)
    lumen_apply_module_properties(test_damage_region)
    target_include_directories(test_damage_region PRIVATE tests)
    add_test(NAME test_damage_region COMMAND test_damage_region)

    add_executable(test_window_rules tests/test_window_rules.cpp)
    target_link_libraries(test_window_rules PRIVATE lx.compositor)
    lumen_apply_module_properties(test_window_rules)
    lumen_link_platform(test_window_rules)
    target_include_directories(test_window_rules PRIVATE tests)
    add_test(NAME test_window_rules COMMAND test_window_rules)

    add_executable(test_wm_geometry tests/test_wm_geometry.cpp)
    target_link_libraries(test_wm_geometry PRIVATE lx.compositor)
    lumen_apply_module_properties(test_wm_geometry)
    lumen_link_platform(test_wm_geometry)
    target_include_directories(test_wm_geometry PRIVATE tests)
    add_test(NAME test_wm_geometry COMMAND test_wm_geometry)

    add_executable(test_shm_staging tests/test_shm_staging.cpp)
    target_link_libraries(test_shm_staging PRIVATE lx.compositor)
    lumen_apply_module_properties(test_shm_staging)
    lumen_link_platform(test_shm_staging)
    target_include_directories(test_shm_staging PRIVATE tests)
    add_test(NAME test_shm_staging COMMAND test_shm_staging)

    add_executable(test_positioner tests/test_positioner.cpp)
    target_link_libraries(test_positioner PRIVATE lx.compositor)
    lumen_apply_module_properties(test_positioner)
    lumen_link_platform(test_positioner)
    target_include_directories(test_positioner PRIVATE tests)
    add_test(NAME test_positioner COMMAND test_positioner)

    add_executable(test_data_transfer tests/test_data_transfer.cpp)
    target_link_libraries(test_data_transfer PRIVATE lx.compositor)
    lumen_apply_module_properties(test_data_transfer)
    lumen_link_platform(test_data_transfer)
    target_include_directories(test_data_transfer PRIVATE tests)
    add_test(NAME test_data_transfer COMMAND test_data_transfer)

    add_executable(test_session_pause tests/test_session_pause.cpp)
    target_link_libraries(test_session_pause PRIVATE lx.compositor)
    lumen_apply_module_properties(test_session_pause)
    lumen_link_platform(test_session_pause)
    target_include_directories(test_session_pause PRIVATE tests)
    add_test(NAME test_session_pause COMMAND test_session_pause)

    add_executable(test_viewport_geometry tests/test_viewport_geometry.cpp)
    target_link_libraries(test_viewport_geometry PRIVATE lx.compositor)
    lumen_apply_module_properties(test_viewport_geometry)
    lumen_link_platform(test_viewport_geometry)
    target_include_directories(test_viewport_geometry PRIVATE tests)
    add_test(NAME test_viewport_geometry COMMAND test_viewport_geometry)

    add_executable(test_presentation_feedback tests/test_presentation_feedback.cpp)
    target_link_libraries(test_presentation_feedback PRIVATE lx.compositor)
    lumen_apply_module_properties(test_presentation_feedback)
    lumen_link_platform(test_presentation_feedback)
    target_include_directories(test_presentation_feedback PRIVATE tests)
    add_test(NAME test_presentation_feedback COMMAND test_presentation_feedback)

    add_executable(test_display_power tests/test_display_power.cpp)
    target_link_libraries(test_display_power PRIVATE lx.compositor)
    lumen_apply_module_properties(test_display_power)
    lumen_link_platform(test_display_power)
    target_include_directories(test_display_power PRIVATE tests)
    add_test(NAME test_display_power COMMAND test_display_power)

    add_executable(test_session_lock tests/test_session_lock.cpp)
    target_link_libraries(test_session_lock PRIVATE lx.compositor)
    lumen_apply_module_properties(test_session_lock)
    lumen_link_platform(test_session_lock)
    target_include_directories(test_session_lock PRIVATE tests)
    add_test(NAME test_session_lock COMMAND test_session_lock)

    add_executable(test_text_input tests/test_text_input.cpp)
    target_link_libraries(test_text_input PRIVATE lx.compositor)
    lumen_apply_module_properties(test_text_input)
    lumen_link_platform(test_text_input)
    target_include_directories(test_text_input PRIVATE tests)
    add_test(NAME test_text_input COMMAND test_text_input)

    # Screen capture's Wayland-free parts: policy, damage ring, the CPU render side.
    add_executable(test_capture tests/test_capture.cpp)
    target_link_libraries(test_capture PRIVATE lx.compositor)
    lumen_apply_module_properties(test_capture)
    lumen_link_platform(test_capture)
    target_include_directories(test_capture PRIVATE tests)
    add_test(NAME test_capture COMMAND test_capture)

    # Screen capture on the GL backend against the render node (skips without hardware GL):
    # dma-buf targets, blits and crops, pixel-pack read-backs, the engine end to end.
    add_executable(test_gl_capture tests/test_gl_capture.cpp)
    target_link_libraries(test_gl_capture PRIVATE lx.compositor)
    lumen_apply_module_properties(test_gl_capture)
    lumen_link_platform(test_gl_capture)
    target_include_directories(test_gl_capture PRIVATE tests)
    add_test(NAME test_gl_capture COMMAND test_gl_capture)

    # Screen capture on the Vulkan backend (lavapipe without hardware Vulkan; skips without
    # any): the read-back into shm, a crop.
    add_executable(test_vk_capture tests/test_vk_capture.cpp)
    target_link_libraries(test_vk_capture PRIVATE lx.compositor)
    lumen_apply_module_properties(test_vk_capture)
    lumen_link_platform(test_vk_capture)
    target_include_directories(test_vk_capture PRIVATE tests)
    add_test(NAME test_vk_capture COMMAND test_vk_capture)
    set_tests_properties(test_vk_capture PROPERTIES TIMEOUT 60)

    # xdg-desktop-portal-lumen's pure parts: upright transforms (against lx.gfx's map),
    # layout composition, PNG round trip, file names, user-dirs, chooser lines.
    if(LUMEN_PORTAL_BUILT)
        add_executable(test_portal_compose tests/test_portal_compose.cpp)
        target_link_libraries(test_portal_compose PRIVATE lx.portal lx.gfx)
        lumen_apply_module_properties(test_portal_compose)
        lumen_link_platform(test_portal_compose)
        target_include_directories(test_portal_compose PRIVATE tests)
        add_test(NAME test_portal_compose COMMAND test_portal_compose)

        # The Settings backend's pure half: the appearance mapping, ReadAll's namespace
        # filter, the watch/reload flip detection over a temp configuration directory.
        add_executable(test_portal_settings tests/test_portal_settings.cpp)
        target_link_libraries(test_portal_settings PRIVATE lx.portal lx.config)
        lumen_apply_module_properties(test_portal_settings)
        lumen_link_platform(test_portal_settings)
        target_include_directories(test_portal_settings PRIVATE tests)
        add_test(NAME test_portal_settings COMMAND test_portal_settings)
    endif()

    add_executable(test_content_update tests/test_content_update.cpp)
    target_link_libraries(test_content_update PRIVATE lx.compositor)
    lumen_apply_module_properties(test_content_update)
    lumen_link_platform(test_content_update)
    target_include_directories(test_content_update PRIVATE tests)
    add_test(NAME test_content_update COMMAND test_content_update)

    # Idle tracking and inhibitors (compositor) with lumen-shell's idle policy (shell).
    add_executable(test_idle_notify tests/test_idle_notify.cpp)
    target_link_libraries(test_idle_notify PRIVATE lx.compositor lx.shell)
    lumen_apply_module_properties(test_idle_notify)
    lumen_link_platform(test_idle_notify)
    target_include_directories(test_idle_notify PRIVATE tests)
    add_test(NAME test_idle_notify COMMAND test_idle_notify)

    add_executable(test_keybindings tests/test_keybindings.cpp)
    target_link_libraries(test_keybindings PRIVATE lx.compositor lx.input lx.config)
    lumen_apply_module_properties(test_keybindings)
    lumen_link_platform(test_keybindings)
    target_include_directories(test_keybindings PRIVATE tests)
    add_test(NAME test_keybindings COMMAND test_keybindings)

    add_executable(test_workspaces tests/test_workspaces.cpp)
    # lx.shell's workspace_view (the ext-workspace client side) is tested alongside the
    # compositor-side workspace model here.
    target_link_libraries(test_workspaces PRIVATE lx.compositor lx.shell)
    lumen_apply_module_properties(test_workspaces)
    lumen_link_platform(test_workspaces)
    target_include_directories(test_workspaces PRIVATE tests)
    add_test(NAME test_workspaces COMMAND test_workspaces)

    add_executable(test_toplevel_icon tests/test_toplevel_icon.cpp)
    target_link_libraries(test_toplevel_icon PRIVATE lx.compositor)
    lumen_apply_module_properties(test_toplevel_icon)
    lumen_link_platform(test_toplevel_icon)
    target_include_directories(test_toplevel_icon PRIVATE tests)
    add_test(NAME test_toplevel_icon COMMAND test_toplevel_icon)

    # pointer-constraints' policy: effective regions, confinement, activation (Part C).
    add_executable(test_pointer_constraints tests/test_pointer_constraints.cpp)
    target_link_libraries(test_pointer_constraints PRIVATE lx.compositor)
    lumen_apply_module_properties(test_pointer_constraints)
    lumen_link_platform(test_pointer_constraints)
    target_include_directories(test_pointer_constraints PRIVATE tests)
    add_test(NAME test_pointer_constraints COMMAND test_pointer_constraints)

    add_executable(test_input_serials tests/test_input_serials.cpp)
    target_link_libraries(test_input_serials PRIVATE lx.compositor)
    lumen_apply_module_properties(test_input_serials)
    lumen_link_platform(test_input_serials)
    target_include_directories(test_input_serials PRIVATE tests)
    add_test(NAME test_input_serials COMMAND test_input_serials)

    add_executable(test_dnd_grab tests/test_dnd_grab.cpp)
    target_link_libraries(test_dnd_grab PRIVATE lx.compositor lx.input lx.wayland.server)
    lumen_apply_module_properties(test_dnd_grab)
    lumen_link_platform(test_dnd_grab)
    target_include_directories(test_dnd_grab PRIVATE tests)
    add_test(NAME test_dnd_grab COMMAND test_dnd_grab)

    add_executable(test_output_membership tests/test_output_membership.cpp)
    target_link_libraries(test_output_membership PRIVATE lx.compositor)
    lumen_apply_module_properties(test_output_membership)
    lumen_link_platform(test_output_membership)
    target_include_directories(test_output_membership PRIVATE tests)
    add_test(NAME test_output_membership COMMAND test_output_membership)

    add_executable(test_output_layout tests/test_output_layout.cpp)
    target_link_libraries(test_output_layout PRIVATE lx.compositor)
    lumen_apply_module_properties(test_output_layout)
    lumen_link_platform(test_output_layout)
    target_include_directories(test_output_layout PRIVATE tests)
    add_test(NAME test_output_layout COMMAND test_output_layout)

    add_executable(test_liveness tests/test_liveness.cpp)
    target_link_libraries(test_liveness PRIVATE lx.compositor)
    lumen_apply_module_properties(test_liveness)
    lumen_link_platform(test_liveness)
    target_include_directories(test_liveness PRIVATE tests)
    add_test(NAME test_liveness COMMAND test_liveness)

    add_executable(test_activation_policy tests/test_activation_policy.cpp)
    target_link_libraries(test_activation_policy PRIVATE lx.compositor)
    lumen_apply_module_properties(test_activation_policy)
    lumen_link_platform(test_activation_policy)
    target_include_directories(test_activation_policy PRIVATE tests)
    add_test(NAME test_activation_policy COMMAND test_activation_policy)

    add_executable(test_decoration_geometry tests/test_decoration_geometry.cpp)
    target_link_libraries(test_decoration_geometry PRIVATE lx.compositor)
    lumen_apply_module_properties(test_decoration_geometry)
    lumen_link_platform(test_decoration_geometry)
    target_include_directories(test_decoration_geometry PRIVATE tests)
    add_test(NAME test_decoration_geometry COMMAND test_decoration_geometry)

    # ADR-010 §4.11: the compositor's backends draw the UI primitive stream (CPU, GL).
    add_executable(test_ui_composite tests/test_ui_composite.cpp)
    target_link_libraries(test_ui_composite PRIVATE lx.compositor)
    lumen_apply_module_properties(test_ui_composite)
    lumen_link_platform(test_ui_composite)
    target_include_directories(test_ui_composite PRIVATE tests)
    add_test(NAME test_ui_composite COMMAND test_ui_composite)

    # ADR-010 §4.11, Phase 2: title bars as atlas glyphs on the CPU, GL and Vulkan compositors
    # (references in tests/golden/compositor), and the Vulkan cases under validation.
    if(LIBPNG_FOUND)
        add_executable(test_deco_titles tests/test_deco_titles.cpp)
        target_link_libraries(test_deco_titles PRIVATE lx.compositor ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(test_deco_titles)
        lumen_link_platform(test_deco_titles)
        target_include_directories(test_deco_titles PRIVATE tests ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(test_deco_titles PRIVATE
            LUMEN_DECO_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden/compositor")
        add_test(NAME test_deco_titles COMMAND test_deco_titles)
        if(LUMEN_VK_VALIDATION_LAYER)
            add_test(NAME test_deco_titles_vk_validation COMMAND test_deco_titles --filter=vk_)
        endif()
    endif()

    add_executable(test_layer_arrange tests/test_layer_arrange.cpp)
    target_link_libraries(test_layer_arrange PRIVATE lx.compositor)
    lumen_apply_module_properties(test_layer_arrange)
    lumen_link_platform(test_layer_arrange)
    target_include_directories(test_layer_arrange PRIVATE tests)
    add_test(NAME test_layer_arrange COMMAND test_layer_arrange)

    add_executable(test_surface_tree tests/test_surface_tree.cpp)
    target_link_libraries(test_surface_tree PRIVATE lx.compositor)
    lumen_apply_module_properties(test_surface_tree)
    lumen_link_platform(test_surface_tree)
    target_include_directories(test_surface_tree PRIVATE tests)
    add_test(NAME test_surface_tree COMMAND test_surface_tree)

    add_executable(test_xcursor tests/test_xcursor.cpp)
    target_link_libraries(test_xcursor PRIVATE lx.compositor)
    lumen_apply_module_properties(test_xcursor)
    lumen_link_platform(test_xcursor)
    target_include_directories(test_xcursor PRIVATE tests)
    # The packaged Enlightenment theme, staged to <build>/icons (the pin test
    # puts the icons root on the loader's search path).
    target_compile_definitions(test_xcursor PRIVATE
        LUMEN_CURSOR_THEME_STAGE="${CMAKE_BINARY_DIR}/icons")
    add_dependencies(test_xcursor lumen-cursor-theme)
    add_test(NAME test_xcursor COMMAND test_xcursor)

    add_executable(test_cursor_idle tests/test_cursor_idle.cpp)
    target_link_libraries(test_cursor_idle PRIVATE lx.compositor)
    lumen_apply_module_properties(test_cursor_idle)
    lumen_link_platform(test_cursor_idle)
    target_include_directories(test_cursor_idle PRIVATE tests)
    add_test(NAME test_cursor_idle COMMAND test_cursor_idle)

    add_executable(test_runtime_memory tests/test_runtime_memory.cpp)
    target_link_libraries(test_runtime_memory PRIVATE lx.runtime)
    lumen_apply_module_properties(test_runtime_memory)
    target_include_directories(test_runtime_memory PRIVATE tests)
    add_test(NAME test_runtime_memory COMMAND test_runtime_memory)

    add_executable(test_runtime_psi tests/test_runtime_psi.cpp)
    target_link_libraries(test_runtime_psi PRIVATE lx.runtime)
    lumen_apply_module_properties(test_runtime_psi)
    target_include_directories(test_runtime_psi PRIVATE tests)
    add_test(NAME test_runtime_psi COMMAND test_runtime_psi)

    # The process-wide source table (event_loop::source_capacity()) outliving any one
    # event_loop: a destroyed loop must return its slots, or a later loop in the same
    # process inherits dead sources and a full table whose add_source drops the source.
    add_executable(test_event_loop tests/test_event_loop.cpp)
    target_link_libraries(test_event_loop PRIVATE lx.runtime)
    lumen_apply_module_properties(test_event_loop)
    target_include_directories(test_event_loop PRIVATE tests)
    add_test(NAME test_event_loop COMMAND test_event_loop)

    add_executable(test_input_keymap tests/test_input_keymap.cpp)
    target_link_libraries(test_input_keymap PRIVATE lx.input)
    lumen_apply_module_properties(test_input_keymap)
    lumen_link_platform(test_input_keymap)
    target_include_directories(test_input_keymap PRIVATE tests)
    add_test(NAME test_input_keymap COMMAND test_input_keymap)

    add_executable(test_input_tablet tests/test_input_tablet.cpp)
    target_link_libraries(test_input_tablet PRIVATE lx.input)
    lumen_apply_module_properties(test_input_tablet)
    lumen_link_platform(test_input_tablet)
    target_include_directories(test_input_tablet PRIVATE tests)
    add_test(NAME test_input_tablet COMMAND test_input_tablet)

    add_executable(test_repaint_schedule tests/test_repaint_schedule.cpp)
    target_link_libraries(test_repaint_schedule PRIVATE lx.scheduler)
    lumen_apply_module_properties(test_repaint_schedule)
    lumen_link_platform(test_repaint_schedule)
    target_include_directories(test_repaint_schedule PRIVATE tests)
    add_test(NAME test_repaint_schedule COMMAND test_repaint_schedule)

    add_executable(test_frame_clocks tests/test_frame_clocks.cpp)
    target_link_libraries(test_frame_clocks PRIVATE lx.scheduler)
    lumen_apply_module_properties(test_frame_clocks)
    lumen_link_platform(test_frame_clocks)
    target_include_directories(test_frame_clocks PRIVATE tests)
    add_test(NAME test_frame_clocks COMMAND test_frame_clocks)

    add_executable(test_runtime_task tests/test_runtime_task.cpp)
    target_link_libraries(test_runtime_task PRIVATE lx.runtime)
    lumen_apply_module_properties(test_runtime_task)
    target_include_directories(test_runtime_task PRIVATE tests)
    add_test(NAME test_runtime_task COMMAND test_runtime_task)
    set_tests_properties(test_runtime_task PROPERTIES TIMEOUT 60)

    add_executable(test_import_cache tests/test_import_cache.cpp)
    target_link_libraries(test_import_cache PRIVATE lx.gfx)
    lumen_apply_module_properties(test_import_cache)
    target_include_directories(test_import_cache PRIVATE tests)
    add_test(NAME test_import_cache COMMAND test_import_cache)

    add_executable(test_fence_deadline tests/test_fence_deadline.cpp)
    target_link_libraries(test_fence_deadline PRIVATE lx.gfx)
    lumen_apply_module_properties(test_fence_deadline)
    target_include_directories(test_fence_deadline PRIVATE tests)
    add_test(NAME test_fence_deadline COMMAND test_fence_deadline)

    add_executable(test_device_select tests/test_device_select.cpp)
    target_link_libraries(test_device_select PRIVATE lx.gfx)
    lumen_apply_module_properties(test_device_select)
    lumen_link_platform_parts(test_device_select vulkan)
    target_include_directories(test_device_select PRIVATE tests)
    add_test(NAME test_device_select COMMAND test_device_select)

    add_executable(test_cpu_composite tests/test_cpu_composite.cpp)
    target_link_libraries(test_cpu_composite PRIVATE lx.gfx)
    lumen_apply_module_properties(test_cpu_composite)
    target_include_directories(test_cpu_composite PRIVATE tests)
    add_test(NAME test_cpu_composite COMMAND test_cpu_composite)

    # Downsampling a supersampled (render_scale) buffer on the CPU, GL and Vulkan backends;
    # each one it cannot bring up is skipped.
    add_executable(test_downsample tests/test_downsample.cpp)
    target_link_libraries(test_downsample PRIVATE lx.gfx)
    lumen_apply_module_properties(test_downsample)
    lumen_link_platform(test_downsample)
    target_include_directories(test_downsample PRIVATE tests)
    add_test(NAME test_downsample COMMAND test_downsample)
    set_tests_properties(test_downsample PROPERTIES TIMEOUT 120)

    add_executable(test_gl_composite tests/test_gl_composite.cpp)
    target_link_libraries(test_gl_composite PRIVATE lx.gfx)
    lumen_apply_module_properties(test_gl_composite)
    # GLES, to read the scanout framebuffer raw, independently of read_back.
    lumen_link_platform(test_gl_composite)
    target_include_directories(test_gl_composite PRIVATE tests)
    # Skips itself (passing) when there is no render node or GL is a software rasterizer.
    add_test(NAME test_gl_composite COMMAND test_gl_composite)

    add_executable(bench_frame tests/bench_frame_timing.cpp)
    target_link_libraries(bench_frame PRIVATE lx.gfx)
    lumen_apply_module_properties(bench_frame)
    target_include_directories(bench_frame PRIVATE tests)
    # Timing benchmark — always passes; prints avg ms for CI logs.
    add_test(NAME bench_frame COMMAND bench_frame)
    set_tests_properties(bench_frame PROPERTIES LABELS bench)

    add_executable(bench_composite tests/bench_composite.cpp)
    target_link_libraries(bench_composite PRIVATE lx.gfx lx.scene lx.runtime)
    lumen_apply_module_properties(bench_composite)
    target_include_directories(bench_composite PRIVATE tests)
    add_test(NAME bench_composite COMMAND bench_composite)
    set_tests_properties(bench_composite PROPERTIES LABELS bench)

    # ADR-010 §4.11: render-thread cost of a frame with and without decorations (CPU, GL).
    add_executable(bench_ui_composite tests/bench_ui_composite.cpp)
    target_link_libraries(bench_ui_composite PRIVATE lx.compositor)
    lumen_apply_module_properties(bench_ui_composite)
    lumen_link_platform(bench_ui_composite)
    target_include_directories(bench_ui_composite PRIVATE tests)
    add_test(NAME bench_ui_composite COMMAND bench_ui_composite --frames 60 --warmup 10)
    set_tests_properties(bench_ui_composite PROPERTIES LABELS bench)

    # ADR-010 §8: the UI engine's scenarios S1–S4 through lx.ui, a table and the JSON of
    # §8.5. scripts/ui-bench.sh drives it and keeps the baseline; here it only has to run.
    # Benches carry the `bench` label: the test presets exclude it, `ctest --preset bench` runs
    # them (a plain `-L bench` on top of another preset still meets its exclude).
    # `--client` (tests/bench_ui_client.cpp, Phase 4) runs S1, S5, S7, S9 and S10 as lx.app
    # windows against a headless compositor it starts (lx.compositor, in a child process) and
    # starts lumen-hello for S10.
    add_executable(lumen-ui-bench tests/bench_ui.cpp tests/bench_ui_client.cpp)
    target_link_libraries(lumen-ui-bench PRIVATE lx.app lx.compositor lx.input lx.ui lx.scene
        lx.gfx lx.runtime lx.trace)
    lumen_apply_module_properties(lumen-ui-bench)
    lumen_link_platform(lumen-ui-bench)
    target_include_directories(lumen-ui-bench PRIVATE tests)
    add_dependencies(lumen-ui-bench lumen-hello)
    add_test(NAME bench_ui COMMAND lumen-ui-bench --scenario all --frames 120 --warmup 30)
    set_tests_properties(bench_ui PROPERTIES LABELS bench TIMEOUT 300)
    # The client mode's short run: an idle window (G1) and the hover list (G5) on the CPU tier
    # against the headless compositor; the exit status fails on either gate.
    add_test(NAME bench_ui_client COMMAND lumen-ui-bench --client --short --scenario S1,S5
        --tier cpu --gate G1,G5)
    set_tests_properties(bench_ui_client PROPERTIES LABELS bench TIMEOUT 120)
    # scripts/ui-bench.sh --e2e joins injector, window and compositor logs on the real display;
    # its dry run prints the plan and checks the join on a recorded headless run
    # (tests/bench/e2e-sample) against the numbers lumen-ui-bench computed for it.
    add_test(NAME ui_bench_e2e_dry_run
        COMMAND "${CMAKE_SOURCE_DIR}/scripts/ui-bench.sh" --e2e --dry-run --no-build)
    set_tests_properties(ui_bench_e2e_dry_run PROPERTIES TIMEOUT 30
        ENVIRONMENT "LUMEN_BUILD_DIR=${CMAKE_BINARY_DIR}")

    # The smoke/bench/hygiene harness plumbing, hermetically: build freshness
    # (scripts/build-fresh.sh), injection-node lookup (scripts/inject-devices.sh),
    # seat-session restore, bench warm-up gate, ui-bench --perfetto + broker
    # ticket provenance (ui-bench, drag-smoke, input-smoke, vkmark-bench,
    # optin-check), app-smoke & drag-smoke PSI judge scoping, diff-hygiene.sh,
    # classify-change.py, and inject-input.py's key table and pixel mapping.
    add_test(NAME smoke_harness COMMAND bash "${CMAKE_SOURCE_DIR}/tests/smoke_harness.sh")
    set_tests_properties(smoke_harness PROPERTIES TIMEOUT 60)

    add_executable(test_headless_golden tests/test_headless_golden.cpp)
    target_link_libraries(test_headless_golden PRIVATE lx.gfx)
    lumen_apply_module_properties(test_headless_golden)
    target_include_directories(test_headless_golden PRIVATE tests)
    add_test(NAME test_headless_golden COMMAND test_headless_golden)

    add_executable(test_text_shaping tests/test_text_shaping.cpp)
    target_link_libraries(test_text_shaping PRIVATE lx.text)
    lumen_apply_module_properties(test_text_shaping)
    lumen_link_platform(test_text_shaping)
    target_include_directories(test_text_shaping PRIVATE tests)
    add_test(NAME test_text_shaping COMMAND test_text_shaping)

    add_executable(test_text_raster tests/test_text_raster.cpp)
    target_link_libraries(test_text_raster PRIVATE lx.text)
    lumen_apply_module_properties(test_text_raster)
    lumen_link_platform(test_text_raster)
    target_include_directories(test_text_raster PRIVATE tests)
    target_compile_definitions(test_text_raster PRIVATE
        LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
    add_test(NAME test_text_raster COMMAND test_text_raster)

    add_executable(test_font_matches tests/test_font_matches.cpp)
    target_link_libraries(test_font_matches PRIVATE lx.text)
    lumen_apply_module_properties(test_font_matches)
    lumen_link_platform(test_font_matches)
    target_include_directories(test_font_matches PRIVATE tests)
    target_compile_definitions(test_font_matches PRIVATE
        LUMEN_ASSET_FONT_DIR="${CMAKE_SOURCE_DIR}/assets/fonts")
    add_test(NAME test_font_matches COMMAND test_font_matches)

    add_executable(test_text_lines tests/test_text_lines.cpp)
    target_link_libraries(test_text_lines PRIVATE lx.text)
    lumen_apply_module_properties(test_text_lines)
    lumen_link_platform(test_text_lines)
    target_include_directories(test_text_lines PRIVATE tests)
    add_test(NAME test_text_lines COMMAND test_text_lines)

    # lx.ui:text_node shaping large text on the worker affinity (ADR-010 §4.6).
    add_executable(test_text_node tests/test_text_node.cpp)
    target_link_libraries(test_text_node PRIVATE lx.ui lx.scene lx.gfx lx.runtime)
    lumen_apply_module_properties(test_text_node)
    lumen_link_platform(test_text_node)
    target_include_directories(test_text_node PRIVATE tests)
    add_test(NAME test_text_node COMMAND test_text_node)

    add_executable(test_protocol_bind tests/test_protocol_bind.cpp)
    target_link_libraries(test_protocol_bind PRIVATE lx.compositor)
    lumen_apply_module_properties(test_protocol_bind)
    lumen_link_platform(test_protocol_bind)
    target_include_directories(test_protocol_bind PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_protocol_bind COMMAND test_protocol_bind)
    set_tests_properties(test_protocol_bind PROPERTIES TIMEOUT 30)

    add_executable(test_task_model tests/test_task_model.cpp)
    target_link_libraries(test_task_model PRIVATE lx.shell)
    lumen_apply_module_properties(test_task_model)
    lumen_link_platform(test_task_model)
    target_include_directories(test_task_model PRIVATE tests)
    add_test(NAME test_task_model COMMAND test_task_model)

    # lx.shell.panel (ADR-014 phase 2): the window table's capacity, order and done
    # barrier; the item contract's registry and key mapping; the diff's dirty-rect
    # reporting; and the clock/calendar contracts (moved here from the shell's
    # test_clock.cpp when the in-shell strip died, ADR-014 phase 4 — the shell-side
    # solver and the parity test died with the strip).
    foreach(panel_test test_panel_toplevels test_panel_item test_panel_diff test_panel_clock)
        add_executable(${panel_test} tests/${panel_test}.cpp)
        target_link_libraries(${panel_test} PRIVATE lx.shell.panel)
        lumen_apply_module_properties(${panel_test})
        lumen_link_platform(${panel_test})
        target_include_directories(${panel_test} PRIVATE tests)
        add_test(NAME ${panel_test} COMMAND ${panel_test})
    endforeach()

    # test_panel_clock_popup: the calendar popup's native view behavior — the pins moved
    # here from the shell's test_clock_popup.cpp when the in-shell strip died (ADR-014
    # phase 4); the popup partition survives as lx.shell.panel:calendar_popup (anchored
    # open geometry, pointer/keyboard day select, month navigation, week-number mode,
    # Escape and outside-client dismissal, reopen, the settings serial, the idle popup,
    # the keyboard flip).
    add_executable(test_panel_clock_popup tests/test_panel_clock_popup.cpp)
    target_link_libraries(test_panel_clock_popup PRIVATE lx.compositor lx.shell.panel lx.ui.host)
    lumen_apply_module_properties(test_panel_clock_popup)
    lumen_link_platform(test_panel_clock_popup)
    target_include_directories(test_panel_clock_popup PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_panel_clock_popup COMMAND test_panel_clock_popup)
    set_tests_properties(test_panel_clock_popup PROPERTIES TIMEOUT 90)

    # test_panel_shell_link: the panel's io.lumen.Shell client (:shell_link, §5.3) against
    # the real server partition over a socketpair — the discovery, ToggleLauncher, the
    # LauncherOpen readback and its announced changes, the launch-failure notice (signal
    # and readback), PointerOutput/SetPointerOutput, the 50 ms discovery-probe bound —
    # and the startup pin: the global handler registered before client_.connect binds the
    # session views on the connect's globals (in-process, one virtual output).
    add_executable(test_panel_shell_link tests/test_panel_shell_link.cpp)
    target_link_libraries(test_panel_shell_link PRIVATE lx.shell.panel lx.shell.shared
                                                       lx.compositor)
    lumen_apply_module_properties(test_panel_shell_link)
    lumen_link_platform(test_panel_shell_link)
    target_include_directories(test_panel_shell_link PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_panel_shell_link COMMAND test_panel_shell_link)
    set_tests_properties(test_panel_shell_link PROPERTIES TIMEOUT 120)

    # test_panel_bell: the bell over the same link (ADR-014 §5.2) — the GetState fetch at
    # attach (live scalars, newest-first history, the parse's wire cap), the bell's
    # requests reaching the host (SetDnd, ClearHistory, Forget, Invoke with the caller's
    # token), the panel's own invoke-token branches (no activation, overflow, expiry —
    # the expiry's real tokens mint on the in-process compositor), the Changed-driven
    # refetch, the restart recovery.
    add_executable(test_panel_bell tests/test_panel_bell.cpp)
    target_link_libraries(test_panel_bell PRIVATE lx.shell.panel lx.shell.shared
                                                  lx.compositor)
    lumen_apply_module_properties(test_panel_bell)
    lumen_link_platform(test_panel_bell)
    target_include_directories(test_panel_bell PRIVATE tests)
    add_test(NAME test_panel_bell COMMAND test_panel_bell)
    set_tests_properties(test_panel_bell PROPERTIES TIMEOUT 120)

    # test_panel_blur: the strip's blur ([panel] blur, ext-background-effect-v1) on the
    # panel process — the decision (config + the manager's capabilities choose what
    # create_strip passes, headless) and the request (the manager bound on the strips'
    # own connection, the strips following the decision live through destroy + create,
    # the produced request accepted on the wire; in-process, one virtual output — the
    # subscription the in-shell strip carried at panel.cppm's background_effect field).
    add_executable(test_panel_blur tests/test_panel_blur.cpp)
    target_link_libraries(test_panel_blur PRIVATE lx.shell.panel lx.shell.shared
                                                  lx.compositor)
    lumen_apply_module_properties(test_panel_blur)
    lumen_link_platform(test_panel_blur)
    target_include_directories(test_panel_blur PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_panel_blur COMMAND test_panel_blur)
    set_tests_properties(test_panel_blur PROPERTIES TIMEOUT 120)

    # test_panel_tray: the tray service over the same arrangement (ADR-014 §5.1 — the
    # whole tray_service moved into :tray, the watcher and host names being lumen-panel's
    # in every session since the phase-4 switchover): the pure parts in lx::panel, a GetLayout reply
    # parsed over a socketpair, the exported watcher's methods, properties and signals
    # with the names requested from a stub driver (primary → owned), the host reading an
    # item's properties, and the owner-change cases — queued behind another watcher
    # (host-only, items followed), a new owner re-registering, and the takeover, where
    # the item re-registers and lands exactly once.
    add_executable(test_panel_tray tests/test_panel_tray.cpp)
    target_link_libraries(test_panel_tray PRIVATE lx.shell.panel lx.shell.shared)
    lumen_apply_module_properties(test_panel_tray)
    lumen_link_platform(test_panel_tray)
    target_include_directories(test_panel_tray PRIVATE tests)
    add_test(NAME test_panel_tray COMMAND test_panel_tray)
    set_tests_properties(test_panel_tray PROPERTIES TIMEOUT 120)

    # ADR-014 §1.3: the built lumen-panel must not link lx.shell — the artifact-level pin
    # for the module edge the layer graph refuses at configure time. Runs the script on
    # the binary this tree built.
    add_test(NAME panel_executable_links
        COMMAND bash "${CMAKE_SOURCE_DIR}/tests/test_panel_link.sh"
            "$<TARGET_FILE:lumen-panel>")

    # test_tray: the tray contract (design-session-and-wm N.5, N.6) — the pins moved to
    # lx.shell.panel with the tray_service itself (the phase-3 move): the in-shell :tray
    # partition died with the strip (ADR-014 phase 4).
    add_executable(test_tray tests/test_tray.cpp)
    target_link_libraries(test_tray PRIVATE lx.shell.panel)
    lumen_apply_module_properties(test_tray)
    lumen_link_platform(test_tray)
    target_include_directories(test_tray PRIVATE tests)
    add_test(NAME test_tray COMMAND test_tray)

    # lumen-shell's launcher: desktop entries, the catalog, launching, the launcher layout.
    # test_shell_dbus: io.lumen.Shell (ADR-014 §5.3) over a socketpair — the shell's
    # remaining members after the strip died (launcher link, bell state).
    foreach(shell_test test_desktop_entry test_app_catalog test_app_launch test_launcher_layout
                       test_background test_switcher test_notifications test_icon_theme
                       test_shell_dbus)
        add_executable(${shell_test} tests/${shell_test}.cpp)
        target_link_libraries(${shell_test} PRIVATE lx.shell)
        lumen_apply_module_properties(${shell_test})
        lumen_link_platform(${shell_test})
        target_include_directories(${shell_test} PRIVATE tests)
        add_test(NAME ${shell_test} COMMAND ${shell_test})
    endforeach()
    set_tests_properties(test_app_launch PROPERTIES TIMEOUT 30)

    # Compositor and lx.shell's bridge in one process: the shell side of zlm_policy_bridge_v1
    # against the real server side, with the privilege check configured to accept this binary.
    add_executable(test_shell_bridge tests/test_shell_bridge.cpp)
    target_link_libraries(test_shell_bridge PRIVATE lx.compositor lx.shell lx.ui.host)
    lumen_apply_module_properties(test_shell_bridge)
    lumen_link_platform(test_shell_bridge)
    target_include_directories(test_shell_bridge PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_shell_bridge COMMAND test_shell_bridge)
    set_tests_properties(test_shell_bridge PROPERTIES TIMEOUT 30)

    add_executable(test_protocol_conformance tests/test_protocol_conformance.cpp)
    target_link_libraries(test_protocol_conformance PRIVATE lx.compositor)
    lumen_apply_module_properties(test_protocol_conformance)
    lumen_link_platform(test_protocol_conformance)
    target_include_directories(test_protocol_conformance PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_protocol_conformance COMMAND test_protocol_conformance)
    # design-app-compat-capture Part B: dialogs, icons, bell, xdg-foreign, shortcuts
    # inhibition, data control, security context — in-process, as above.
    add_executable(test_ext_workspace tests/test_ext_workspace.cpp)
    target_link_libraries(test_ext_workspace PRIVATE lx.compositor)
    lumen_apply_module_properties(test_ext_workspace)
    lumen_link_platform(test_ext_workspace)
    target_include_directories(test_ext_workspace PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_ext_workspace COMMAND test_ext_workspace)
    set_tests_properties(test_ext_workspace PROPERTIES TIMEOUT 60)

    # zwlr_foreign_toplevel_management_v1 (wlr-foreign-toplevel-management-unstable-v1): the
    # window list and window requests of bars, in-process with two virtual outputs, as above.
    add_executable(test_foreign_toplevel_management tests/test_foreign_toplevel_management.cpp)
    target_link_libraries(test_foreign_toplevel_management PRIVATE lx.compositor)
    lumen_apply_module_properties(test_foreign_toplevel_management)
    lumen_link_platform(test_foreign_toplevel_management)
    target_include_directories(test_foreign_toplevel_management PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_foreign_toplevel_management COMMAND test_foreign_toplevel_management)
    set_tests_properties(test_foreign_toplevel_management PROPERTIES TIMEOUT 60)

    # zlm_panel_v1 (ADR 014 phase 1): the panel global's session state (capture, the
    # configuration) and the window facts the wlr list lacks — icons, flags, workspaces,
    # creation order over the client's own wlr handles, the deferral rule both ways, the
    # zone-hold owner request and logout — in-process with two virtual outputs, as above.
    add_executable(test_zlm_panel tests/test_zlm_panel.cpp)
    target_link_libraries(test_zlm_panel PRIVATE lx.compositor)
    lumen_apply_module_properties(test_zlm_panel)
    lumen_link_platform(test_zlm_panel)
    target_include_directories(test_zlm_panel PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_zlm_panel COMMAND test_zlm_panel)
    set_tests_properties(test_zlm_panel PROPERTIES TIMEOUT 60)

    # ADR 012: master-stack tiling per workspace, in-process as above.
    add_executable(test_tiling tests/test_tiling.cpp)
    target_link_libraries(test_tiling PRIVATE lx.compositor)
    lumen_apply_module_properties(test_tiling)
    lumen_link_platform(test_tiling)
    target_include_directories(test_tiling PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_tiling COMMAND test_tiling)
    set_tests_properties(test_tiling PROPERTIES TIMEOUT 60)

    # Window animations ([animations]): the spring, the scene's mapping, the ghost's buffer
    # hold, and in-process every frame of open / close / slide / minimize / maximize.
    add_executable(test_window_animations tests/test_window_animations.cpp)
    target_link_libraries(test_window_animations PRIVATE lx.compositor)
    lumen_apply_module_properties(test_window_animations)
    lumen_link_platform(test_window_animations)
    target_include_directories(test_window_animations PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_window_animations COMMAND test_window_animations)
    set_tests_properties(test_window_animations PROPERTIES TIMEOUT 60)

    add_executable(test_window_protocols tests/test_window_protocols.cpp)
    target_link_libraries(test_window_protocols PRIVATE lx.compositor)
    lumen_apply_module_properties(test_window_protocols)
    lumen_link_platform(test_window_protocols)
    target_include_directories(test_window_protocols PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_window_protocols COMMAND test_window_protocols)
    set_tests_properties(test_window_protocols PROPERTIES TIMEOUT 60)

    # ADR-010 Phase 4: lx.wayland.client against the in-process compositor (virtual output at
    # 1.25, a dispatch pump), with an input method on a second connection.
    add_executable(test_wayland_client tests/test_wayland_client.cpp)
    target_link_libraries(test_wayland_client PRIVATE lx.compositor lx.wayland.client)
    lumen_apply_module_properties(test_wayland_client)
    lumen_link_platform(test_wayland_client)
    target_include_directories(test_wayland_client PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_wayland_client COMMAND test_wayland_client)
    set_tests_properties(test_wayland_client PROPERTIES TIMEOUT 60)

    # lx.wayland.client without wlr-layer-shell's glue: the units with a layer gate compiled
    # again with its protocol macro undefined (the linker takes them before the library's) —
    # the not_implemented paths compile, link and run, and the rest of the wrapper is real.
    if(TARGET lumen-protocol-glue AND WAYLAND_CLIENT_FOUND)
        add_executable(test_wayland_client_nolayer tests/test_wayland_client_nolayer.cpp
            modules/lx.wayland.client/display_impl.cc modules/lx.wayland.client/layer_impl.cc
            modules/lx.wayland.client/xdg_impl.cc)
        target_link_libraries(test_wayland_client_nolayer PRIVATE lx.compositor lx.wayland.client
            lumen-protocol-glue)
        lumen_apply_module_properties(test_wayland_client_nolayer)
        lumen_link_platform(test_wayland_client_nolayer)
        lumen_link_platform_parts(test_wayland_client_nolayer wayland_client xkb)
        target_compile_definitions(test_wayland_client_nolayer PRIVATE LUMEN_HAS_PROTOCOL_GLUE=1)
        # The three units are module implementation units of lx.wayland.client (`module
        # lx.wayland.client;`, no partition imports); the BMI path resolves their module
        # declaration against the library target's primary interface here.
        target_compile_options(test_wayland_client_nolayer PRIVATE
            "-fprebuilt-module-path=${CMAKE_BINARY_DIR}/CMakeFiles/lx.wayland.client.dir"
            -ULUMEN_PROTOCOL_WLR_LAYER_SHELL_UNSTABLE_V1)
        add_test(NAME test_wayland_client_nolayer COMMAND test_wayland_client_nolayer)
        set_tests_properties(test_wayland_client_nolayer PROPERTIES TIMEOUT 30)
    endif()

    # ADR-010 Phase 4 stage 2: lx.gfx:swapchain's three tiers against the in-process
    # compositor — golden frames read back from the compositor's side, buffer age, release,
    # resize, explicit sync (a fake kernel timeline on GL), allocations and present cost.
    if(LIBPNG_FOUND)
        add_executable(test_client_swapchain tests/test_client_swapchain.cpp)
        target_link_libraries(test_client_swapchain PRIVATE lx.compositor lx.wayland.client
            lx.ui lx.scene lx.gfx lx.runtime lx.a11y ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(test_client_swapchain)
        lumen_link_platform(test_client_swapchain)
        target_include_directories(test_client_swapchain PRIVATE tests "${LUMEN_GENERATED_DIR}"
            ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(test_client_swapchain PRIVATE
            LUMEN_UI_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden/ui"
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        add_test(NAME test_client_swapchain COMMAND test_client_swapchain)
        set_tests_properties(test_client_swapchain PROPERTIES TIMEOUT 120)
    endif()

    # ADR-010 Phase 4 stage 3: lx.app's window (lumen-hello's tree) against the in-process
    # compositor, the window in a child process: map, hover, click, typing, key repeat, idle,
    # fractional scale with a golden image, resize, steady-frame allocations; cpu and gl.
    if(LIBPNG_FOUND)
        add_executable(test_app_window tests/test_app_window.cpp)
        target_link_libraries(test_app_window PRIVATE lx.compositor lx.wayland.client lx.app
            lumen-hello-ui ${LIBPNG_LINK_LIBRARIES})
        lumen_apply_module_properties(test_app_window)
        lumen_link_platform(test_app_window)
        target_include_directories(test_app_window PRIVATE tests "${LUMEN_GENERATED_DIR}"
            ${LIBPNG_INCLUDE_DIRS})
        target_compile_definitions(test_app_window PRIVATE
            LUMEN_UI_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden/ui")
        add_test(NAME test_app_window COMMAND test_app_window)
        set_tests_properties(test_app_window PROPERTIES TIMEOUT 180)
    endif()

    # ADR-010 Phase 5: lx.ui.host — one context driving two toplevels, a layer-shell panel, a
    # popup on it and an alpha subsurface against the in-process compositor (the client in a
    # child process): routing, sharing, idle, steady-frame allocations; cpu and gl.
    add_executable(test_ui_host tests/test_ui_host.cpp)
    target_link_libraries(test_ui_host PRIVATE lx.compositor lx.wayland.client lx.ui.host)
    lumen_apply_module_properties(test_ui_host)
    lumen_link_platform(test_ui_host)
    target_include_directories(test_ui_host PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_ui_host COMMAND test_ui_host)
    set_tests_properties(test_ui_host PROPERTIES TIMEOUT 180)

    # t1-click-once-anomaly: the once-per-control click repro over the real wire, against
    # lumen-video's own controls tree — the relabeled toggles must take every press pair at
    # the same position (no motion in between), including an edge point that pre-fix falls
    # outside the shrunken control. Only with the player itself (lumen.video.ui). Two
    # registrations: the output scales the anomaly was measured at (the seat ran the window
    # at scale 2).
    if(LUMEN_VIDEO_BUILT)
        add_executable(test_ui_host_click tests/test_ui_host_click.cpp)
        target_link_libraries(test_ui_host_click PRIVATE lx.compositor lx.wayland.client
            lx.ui.host lx.text lumen-video-ui)
        lumen_apply_module_properties(test_ui_host_click)
        lumen_link_platform(test_ui_host_click)
        target_include_directories(test_ui_host_click PRIVATE tests "${LUMEN_GENERATED_DIR}")
        add_test(NAME test_ui_host_click COMMAND test_ui_host_click --scale 1)
        add_test(NAME test_ui_host_click_scale2 COMMAND test_ui_host_click --scale 2)
        set_tests_properties(test_ui_host_click PROPERTIES TIMEOUT 120)
        set_tests_properties(test_ui_host_click_scale2 PROPERTIES TIMEOUT 120)
    endif()

    # ADR-014 phase 2 M2 (t1-panel-hover-repro): the hermetic hover-chain repro — the
    # panel's cell design on an lx.ui.host surface against the in-process compositor,
    # counting every link of router → frame loop → node hover → cell notify → commit, and
    # naming the break the live session's wire only implies.
    add_executable(test_panel_hover_repro tests/test_panel_hover_repro.cpp)
    target_link_libraries(test_panel_hover_repro PRIVATE lx.compositor lx.wayland.client lx.ui.host)
    lumen_apply_module_properties(test_panel_hover_repro)
    lumen_link_platform(test_panel_hover_repro)
    target_include_directories(test_panel_hover_repro PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_panel_hover_repro COMMAND test_panel_hover_repro)
    set_tests_properties(test_panel_hover_repro PROPERTIES TIMEOUT 120)

    # ADR-014 phase 2 M2 (t2-panel-buildui-hover-repro): the same hover repro driving the
    # panel's REAL build path — panel_strip::create → strip_describe → build_ui → the item
    # reducers — on the in-process compositor at the live-calibrated geometry (entries
    # x=130/354 w=220, centers 240/464 at y=16), under the panel's own tick loop shape.
    # Counts the mirrored repro's chain links via the real pipeline's observables and adds
    # the decisive ones: the painted cells' identity/flags/bounds walked at the resolve
    # moment against hit_interactive/hit_node, the resolve_cursor wire shape, and the
    # strip's action sink on a press. A `--vulkan` probe mode reports and never gates.
    add_executable(test_panel_buildui_hover_repro tests/test_panel_buildui_hover_repro.cpp)
    target_link_libraries(test_panel_buildui_hover_repro PRIVATE lx.compositor lx.wayland.client
                                                                 lx.ui.host lx.shell.panel)
    lumen_apply_module_properties(test_panel_buildui_hover_repro)
    lumen_link_platform(test_panel_buildui_hover_repro)
    target_include_directories(test_panel_buildui_hover_repro PRIVATE tests
                                                                 "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_panel_buildui_hover_repro COMMAND test_panel_buildui_hover_repro)
    set_tests_properties(test_panel_buildui_hover_repro PROPERTIES TIMEOUT 180)

    # Part C (design-app-compat-capture): pointer constraints, relative pointer, gestures —
    # in-process against a real compositor with injected relative motion and gestures.
    add_executable(test_pointer_protocols tests/test_pointer_protocols.cpp)
    target_link_libraries(test_pointer_protocols PRIVATE lx.compositor)
    lumen_apply_module_properties(test_pointer_protocols)
    lumen_link_platform(test_pointer_protocols)
    target_include_directories(test_pointer_protocols PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_pointer_protocols COMMAND test_pointer_protocols)
    set_tests_properties(test_pointer_protocols PROPERTIES TIMEOUT 60)

    # Tablet-v2 wire: manager/seat/tablet/tool/pad/groups against the in-process
    # compositor with injected tool and pad events (descriptors, the full tool batch with
    # one frame per batch, pad ring/strip, set_cursor, removed, every destructor, a
    # mid-flight disconnect, a second client).
    add_executable(test_tablet_protocols tests/test_tablet_protocols.cpp)
    target_link_libraries(test_tablet_protocols PRIVATE lx.compositor)
    lumen_apply_module_properties(test_tablet_protocols)
    lumen_link_platform(test_tablet_protocols)
    target_include_directories(test_tablet_protocols PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_tablet_protocols COMMAND test_tablet_protocols)
    set_tests_properties(test_tablet_protocols PROPERTIES TIMEOUT 60)

    # ADR-007 Part 6: zwlr_virtual_pointer_manager_v1 v2 — every request, both errors, the
    # batched axis frame, destroy, and that none of it is user activity — in-process on two
    # virtual outputs.
    add_executable(test_virtual_pointer tests/test_virtual_pointer.cpp)
    target_link_libraries(test_virtual_pointer PRIVATE lx.compositor)
    lumen_apply_module_properties(test_virtual_pointer)
    lumen_link_platform(test_virtual_pointer)
    target_include_directories(test_virtual_pointer PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_virtual_pointer COMMAND test_virtual_pointer)
    set_tests_properties(test_virtual_pointer PROPERTIES TIMEOUT 60)

    # wl_compositor v7: wl_surface.get_release — the global advertised at 7, the release
    # callback answered with the buffer's release (never before its commit), two objects
    # per two requests, the v6 bind still failing closed, the no_buffer error, and a
    # disconnect with live callbacks — in-process on a virtual output.
    add_executable(test_surface_release tests/test_surface_release.cpp)
    target_link_libraries(test_surface_release PRIVATE lx.compositor)
    lumen_apply_module_properties(test_surface_release)
    lumen_link_platform(test_surface_release)
    target_include_directories(test_surface_release PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_surface_release COMMAND test_surface_release)
    set_tests_properties(test_surface_release PROPERTIES TIMEOUT 60)

    # Part D (design-app-compat-capture): screen capture — the toplevel list, output and
    # window capture, every error, the lock, wlr-screencopy — in-process on a virtual output
    # composited on the CPU (frames go only into the capture clients' buffers).
    add_executable(test_capture_protocols tests/test_capture_protocols.cpp)
    target_link_libraries(test_capture_protocols PRIVATE lx.compositor)
    lumen_apply_module_properties(test_capture_protocols)
    lumen_link_platform(test_capture_protocols)
    target_include_directories(test_capture_protocols PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_capture_protocols COMMAND test_capture_protocols)
    set_tests_properties(test_capture_protocols PROPERTIES TIMEOUT 60)
    # ~25 s of round trips and settle waits on a 2-core VM, with jitter: 30 s was marginal.
    set_tests_properties(test_protocol_conformance PROPERTIES TIMEOUT 60)

    # Client contracts on the wire: wl_output and xdg-output values, wl_surface.enter/leave
    # (map, unmap, a late wl_output bind, subsurfaces, popups), against the headless output.
    add_executable(test_output_contract tests/test_output_contract.cpp)
    target_link_libraries(test_output_contract PRIVATE lx.compositor)
    lumen_apply_module_properties(test_output_contract)
    lumen_link_platform(test_output_contract)
    target_include_directories(test_output_contract PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_output_contract COMMAND test_output_contract)
    set_tests_properties(test_output_contract PROPERTIES TIMEOUT 30)

    add_executable(test_multi_output_contract tests/test_multi_output_contract.cpp)
    target_link_libraries(test_multi_output_contract PRIVATE lx.compositor)
    lumen_apply_module_properties(test_multi_output_contract)
    lumen_link_platform(test_multi_output_contract)
    target_include_directories(test_multi_output_contract PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_multi_output_contract COMMAND test_multi_output_contract)
    set_tests_properties(test_multi_output_contract PROPERTIES TIMEOUT 30)

    add_executable(test_render_scale tests/test_render_scale.cpp)
    target_link_libraries(test_render_scale PRIVATE lx.compositor)
    lumen_apply_module_properties(test_render_scale)
    lumen_link_platform(test_render_scale)
    target_include_directories(test_render_scale PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_render_scale COMMAND test_render_scale)
    set_tests_properties(test_render_scale PROPERTIES TIMEOUT 30)

    add_executable(test_hotplug_contract tests/test_hotplug_contract.cpp)
    target_link_libraries(test_hotplug_contract PRIVATE lx.compositor)
    lumen_apply_module_properties(test_hotplug_contract)
    lumen_link_platform(test_hotplug_contract)
    target_include_directories(test_hotplug_contract PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_hotplug_contract COMMAND test_hotplug_contract)
    set_tests_properties(test_hotplug_contract PROPERTIES TIMEOUT 30)

    add_executable(test_output_management_contract tests/test_output_management_contract.cpp)
    target_link_libraries(test_output_management_contract PRIVATE lx.compositor)
    lumen_apply_module_properties(test_output_management_contract)
    lumen_link_platform(test_output_management_contract)
    target_include_directories(test_output_management_contract PRIVATE tests "${LUMEN_GENERATED_DIR}")
    add_test(NAME test_output_management_contract COMMAND test_output_management_contract)
    set_tests_properties(test_output_management_contract PROPERTIES TIMEOUT 60)

    add_executable(test_kms_device tests/test_kms_device.cpp)
    target_link_libraries(test_kms_device PRIVATE lx.drm)
    lumen_apply_module_properties(test_kms_device)
    lumen_link_platform(test_kms_device)
    target_include_directories(test_kms_device PRIVATE tests)
    add_test(NAME test_kms_device COMMAND test_kms_device)

    add_executable(test_drm_gamma tests/test_drm_gamma.cpp)
    target_link_libraries(test_drm_gamma PRIVATE lx.drm)
    lumen_apply_module_properties(test_drm_gamma)
    lumen_link_platform(test_drm_gamma)
    target_include_directories(test_drm_gamma PRIVATE tests)
    add_test(NAME test_drm_gamma COMMAND test_drm_gamma)

    add_executable(test_crtc_alloc tests/test_crtc_alloc.cpp)
    target_link_libraries(test_crtc_alloc PRIVATE lx.drm)
    lumen_apply_module_properties(test_crtc_alloc)
    lumen_link_platform(test_crtc_alloc)
    target_include_directories(test_crtc_alloc PRIVATE tests)
    add_test(NAME test_crtc_alloc COMMAND test_crtc_alloc)

    # The VMware host helper for live hotplug tests (scripts/monitor-smoke.sh): sets the
    # virtual monitors' layout as open-vm-tools does. Built where the vmwgfx uapi header is,
    # never installed.
    include(CheckIncludeFile)
    if(LIBDRM_FOUND)
        set(CMAKE_REQUIRED_INCLUDES ${LIBDRM_INCLUDE_DIRS})
        check_include_file("libdrm/vmwgfx_drm.h" LUMEN_HAS_VMWGFX_DRM_H)
        unset(CMAKE_REQUIRED_INCLUDES)
    endif()
    if(LUMEN_HAS_VMWGFX_DRM_H)
        add_executable(lumen-vmw-layout tests/tools/lumen-vmw-layout.c)
        set_target_properties(lumen-vmw-layout PROPERTIES LINKER_LANGUAGE C)
        target_include_directories(lumen-vmw-layout PRIVATE ${LIBDRM_INCLUDE_DIRS})
        target_link_libraries(lumen-vmw-layout PRIVATE ${LIBDRM_LIBRARIES})
    endif()

    add_executable(test_cvt tests/test_cvt.cpp)
    target_link_libraries(test_cvt PRIVATE lx.drm)
    lumen_apply_module_properties(test_cvt)
    lumen_link_platform(test_cvt)
    add_test(NAME test_cvt COMMAND test_cvt)

    add_executable(test_uevent_parse tests/test_uevent_parse.cpp)
    target_link_libraries(test_uevent_parse PRIVATE lx.drm)
    lumen_apply_module_properties(test_uevent_parse)
    lumen_link_platform(test_uevent_parse)
    target_include_directories(test_uevent_parse PRIVATE tests)
    add_test(NAME test_uevent_parse COMMAND test_uevent_parse)

    add_executable(test_drm_fdinfo tests/test_drm_fdinfo.cpp)
    target_link_libraries(test_drm_fdinfo PRIVATE lx.drm)
    lumen_apply_module_properties(test_drm_fdinfo)
    lumen_link_platform(test_drm_fdinfo)
    target_include_directories(test_drm_fdinfo PRIVATE tests)
    add_test(NAME test_drm_fdinfo COMMAND test_drm_fdinfo)

    add_executable(test_card_select tests/test_card_select.cpp)
    target_link_libraries(test_card_select PRIVATE lx.drm)
    lumen_apply_module_properties(test_card_select)
    target_include_directories(test_card_select PRIVATE tests)
    add_test(NAME test_card_select COMMAND test_card_select)

    foreach(t test_output_scan_diff test_output_policy test_window_migration
              test_output_management test_output_config_store)
        add_executable(${t} tests/${t}.cpp)
        target_link_libraries(${t} PRIVATE lx.compositor)
        lumen_apply_module_properties(${t})
        lumen_link_platform(${t})
        target_include_directories(${t} PRIVATE tests)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()

    # ext-background-effect-v1: the GL and Vulkan blur against a reference computed in the
    # test, the planner's cache, the scene's blur draws (GL skips without a render node).
    add_executable(test_backdrop_blur tests/test_backdrop_blur.cpp)
    target_link_libraries(test_backdrop_blur PRIVATE lx.gfx lx.runtime lx.scene)
    lumen_apply_module_properties(test_backdrop_blur)
    lumen_link_platform(test_backdrop_blur)
    target_include_directories(test_backdrop_blur PRIVATE tests)
    add_test(NAME test_backdrop_blur COMMAND test_backdrop_blur)
    set_tests_properties(test_backdrop_blur PROPERTIES TIMEOUT 120)
    if(LUMEN_VK_VALIDATION_LAYER)
        # The Vulkan cases again under VK_LAYER_KHRONOS_validation, which must log nothing.
        add_test(NAME test_backdrop_blur_vk_validation
                 COMMAND test_backdrop_blur --filter=vulkan)
        set_tests_properties(test_backdrop_blur_vk_validation PROPERTIES TIMEOUT 120 ENVIRONMENT
            "LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=${LUMEN_VK_VALIDATION_LAYER}")
    endif()

    # wp_color_manager_v1: every backend's colour transform against a reference computed in
    # the test (CPU always; GL skips without a render node; Vulkan on lavapipe here).
    add_executable(test_color_management tests/test_color_management.cpp)
    target_link_libraries(test_color_management PRIVATE lx.gfx lx.scene)
    lumen_apply_module_properties(test_color_management)
    lumen_link_platform(test_color_management)
    target_include_directories(test_color_management PRIVATE tests)
    add_test(NAME test_color_management COMMAND test_color_management)
    set_tests_properties(test_color_management PROPERTIES TIMEOUT 120)
    if(LUMEN_VK_VALIDATION_LAYER)
        add_test(NAME test_color_management_vk_validation
                 COMMAND test_color_management --filter=vulkan)
        set_tests_properties(test_color_management_vk_validation PROPERTIES TIMEOUT 120
            ENVIRONMENT
            "LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=${LUMEN_VK_VALIDATION_LAYER}")
    endif()

    add_executable(test_dmabuf_composite tests/test_dmabuf_composite.cpp)
    target_link_libraries(test_dmabuf_composite PRIVATE lx.gfx)
    lumen_apply_module_properties(test_dmabuf_composite)
    lumen_link_platform(test_dmabuf_composite)
    target_include_directories(test_dmabuf_composite PRIVATE tests)
    add_test(NAME test_dmabuf_composite COMMAND test_dmabuf_composite)
    set_tests_properties(test_dmabuf_composite PROPERTIES TIMEOUT 60)

    # NV12 zero-copy dmabuf import: the fourcc→VkFormat map, the hardware import, the
    # derived advertisement. The mapping pins run everywhere; the GPU cases on real Vulkan.
    add_executable(test_dmabuf_nv12 tests/test_dmabuf_nv12.cpp)
    target_link_libraries(test_dmabuf_nv12 PRIVATE lx.gfx gbm)
    lumen_apply_module_properties(test_dmabuf_nv12)
    lumen_link_platform(test_dmabuf_nv12)
    target_include_directories(test_dmabuf_nv12 PRIVATE tests)
    add_test(NAME test_dmabuf_nv12 COMMAND test_dmabuf_nv12)
    set_tests_properties(test_dmabuf_nv12 PROPERTIES TIMEOUT 60)
    if(LUMEN_VK_VALIDATION_LAYER)
        # The import path again under VK_LAYER_KHRONOS_validation, which must log nothing.
        add_test(NAME test_dmabuf_nv12_vk_validation COMMAND test_dmabuf_nv12)
        set_tests_properties(test_dmabuf_nv12_vk_validation PROPERTIES TIMEOUT 60 ENVIRONMENT
            "LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=${LUMEN_VK_VALIDATION_LAYER}")
    endif()

    # ADR-010 §4.8, §5: the theme compiler over the bundled Zed themes, the .lxtheme format,
    # styles, styled boxes, the theme watcher and Lucide icons (SKIP without librsvg).
    add_executable(test_ui_theme tests/test_ui_theme.cpp)
    target_link_libraries(test_ui_theme PRIVATE lx.ui lx.theme lx.scene lx.gfx lx.runtime)
    lumen_apply_module_properties(test_ui_theme)
    lumen_link_platform(test_ui_theme)
    target_include_directories(test_ui_theme PRIVATE tests)
    target_compile_definitions(test_ui_theme PRIVATE
        LUMEN_THEME_SOURCE_JSON="${LUMEN_THEME_SOURCE}"
        LUMEN_TEST_THEME_DIR="${CMAKE_BINARY_DIR}/themes")
    add_dependencies(test_ui_theme lumen-themes)
    add_test(NAME test_ui_theme COMMAND test_ui_theme)

    add_executable(test_ui_reconcile tests/test_ui_reconcile.cpp)
    target_link_libraries(test_ui_reconcile PRIVATE lx.ui)
    lumen_apply_module_properties(test_ui_reconcile)
    lumen_link_platform(test_ui_reconcile)
    target_include_directories(test_ui_reconcile PRIVATE tests)
    add_test(NAME test_ui_reconcile COMMAND test_ui_reconcile)

    # ADR-010 §7 Phase 5: several ui_roots on one UI thread, a ui_context each — damage,
    # overlays, timers and reducers per root; posted and icon-landing damage reach their root.
    add_executable(test_ui_multi_root tests/test_ui_multi_root.cpp)
    target_link_libraries(test_ui_multi_root PRIVATE lx.ui lx.scene lx.gfx lx.text lx.runtime lx.a11y)
    lumen_apply_module_properties(test_ui_multi_root)
    lumen_link_platform(test_ui_multi_root)
    target_include_directories(test_ui_multi_root PRIVATE tests)
    add_test(NAME test_ui_multi_root COMMAND test_ui_multi_root)

    # ADR-010 §7 Phase 3: focus over the retained tree, reducers wired into the root, pointer
    # state and motion, and §5.6's basic components against Zed's sizes and tokens.
    add_executable(test_ui_components tests/test_ui_components.cpp)
    target_link_libraries(test_ui_components PRIVATE lx.ui lx.scene lx.gfx lx.text lx.runtime lx.a11y)
    lumen_apply_module_properties(test_ui_components)
    lumen_link_platform(test_ui_components)
    target_include_directories(test_ui_components PRIVATE tests)
    target_compile_definitions(test_ui_components PRIVATE
        LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
    add_test(NAME test_ui_components COMMAND test_ui_components)

    # ADR-013 Phase A: the value-input controls (slider, segmented, select, stepper, swatch).
    add_executable(test_ui_inputs tests/test_ui_inputs.cpp)
    target_link_libraries(test_ui_inputs PRIVATE lx.ui lx.scene lx.gfx lx.text lx.runtime lx.a11y)
    lumen_apply_module_properties(test_ui_inputs)
    lumen_link_platform(test_ui_inputs)
    target_include_directories(test_ui_inputs PRIVATE tests)
    target_compile_definitions(test_ui_inputs PRIVATE
        LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
    add_test(NAME test_ui_inputs COMMAND test_ui_inputs)

    # lumen-video's overlay controls (lumen.video.ui): the reducer's transitions, the five
    # controls in the described tree, the engine bridge. Only with the player itself.
    if(LUMEN_VIDEO_BUILT)
        add_executable(test_video_ui tests/test_video_ui.cpp)
        target_link_libraries(test_video_ui PRIVATE lx.ui lx.scene lx.gfx lx.text lx.runtime
            lx.a11y lumen-video-ui)
        lumen_apply_module_properties(test_video_ui)
        lumen_link_platform(test_video_ui)
        target_include_directories(test_video_ui PRIVATE tests)
        target_compile_definitions(test_video_ui PRIVATE
            LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
        add_test(NAME test_video_ui COMMAND test_video_ui)
    endif()

    # ADR-013 Phase B: the settings surface — catalog totality, search reachability,
    # pane switching, value edits (lumen.settings_ui).
    add_executable(test_settings_ui tests/test_settings_ui.cpp)
    target_link_libraries(test_settings_ui PRIVATE lx.ui lx.config lx.scene lx.gfx lx.text
        lx.runtime lx.a11y lumen-settings-ui)
    lumen_apply_module_properties(test_settings_ui)
    lumen_link_platform(test_settings_ui)
    target_include_directories(test_settings_ui PRIVATE tests)
    add_test(NAME test_settings_ui COMMAND test_settings_ui)

    add_executable(test_ui_demo tests/test_ui_demo.cpp)
    target_link_libraries(test_ui_demo PRIVATE lx.ui lx.scene lx.runtime lx.foundation lx.gfx lx.text
        lumen-ui-demo-ui)
    lumen_apply_module_properties(test_ui_demo)
    target_include_directories(test_ui_demo PRIVATE tests)
    target_compile_definitions(test_ui_demo PRIVATE
        LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts")
    add_test(NAME test_ui_demo COMMAND test_ui_demo)

    # lumen-perf against EFL's elementary_perf: lumen.perf.core's six tests, motion equations
    # (goldens from the verbatim perf_test_01.c … 06.c), FPS accounting, stdout lines and
    # argument loop, and lumen.perf.ui's pairing of the frame count with the frame ring.
    add_executable(test_lumen_perf tests/test_lumen_perf.cpp)
    target_link_libraries(test_lumen_perf PRIVATE lumen-perf-core lumen-perf-ui)
    lumen_apply_module_properties(test_lumen_perf)
    target_include_directories(test_lumen_perf PRIVATE tests)
    add_test(NAME test_lumen_perf COMMAND test_lumen_perf)

    # lx.layout:flex against Chrome's layout of Taffy's fixtures, and lx.ui's flex container
    # with the per-node measure cache (ADR-010 §4.7).
    add_executable(test_layout_flex tests/test_layout_flex.cpp)
    target_link_libraries(test_layout_flex PRIVATE lx.ui lx.layout lx.scene lx.text lx.runtime)
    lumen_apply_module_properties(test_layout_flex)
    lumen_link_platform(test_layout_flex)
    target_include_directories(test_layout_flex PRIVATE tests)
    add_test(NAME test_layout_flex COMMAND test_layout_flex)

    # lx.layout:grid's solver and lx.ui's grid container (ADR-010 Phase 5 "grid containers").
    add_executable(test_layout_grid tests/test_layout_grid.cpp)
    target_link_libraries(test_layout_grid PRIVATE lx.ui lx.layout lx.scene lx.runtime)
    lumen_apply_module_properties(test_layout_grid)
    lumen_link_platform(test_layout_grid)
    target_include_directories(test_layout_grid PRIVATE tests)
    add_test(NAME test_layout_grid COMMAND test_layout_grid)

    # The drag payload's uri-list helpers (lx.ui:clipboard).
    add_executable(test_clipboard_payload tests/test_clipboard_payload.cpp)
    target_link_libraries(test_clipboard_payload PRIVATE lx.ui lx.runtime)
    lumen_apply_module_properties(test_clipboard_payload)
    lumen_link_platform(test_clipboard_payload)
    target_include_directories(test_clipboard_payload PRIVATE tests)
    add_test(NAME test_clipboard_payload COMMAND test_clipboard_payload)

    # The chrome layer's palette and components (ui-architecture §9's design-system item).
    add_executable(test_ui_chrome tests/test_ui_chrome.cpp)
    target_link_libraries(test_ui_chrome PRIVATE lx.ui lx.layout lx.scene lx.runtime)
    lumen_apply_module_properties(test_ui_chrome)
    lumen_link_platform(test_ui_chrome)
    target_include_directories(test_ui_chrome PRIVATE tests)
    add_test(NAME test_ui_chrome COMMAND test_ui_chrome)

    add_executable(test_kms_vkms tests/test_kms_vkms.cpp)
    target_link_libraries(test_kms_vkms PRIVATE lx.drm)
    lumen_apply_module_properties(test_kms_vkms)
    lumen_link_platform(test_kms_vkms)
    target_include_directories(test_kms_vkms PRIVATE tests)
    add_test(NAME test_kms_vkms COMMAND test_kms_vkms)

    add_executable(test_kms_vulkan_scanout tests/test_kms_vulkan_scanout.cpp)
    target_link_libraries(test_kms_vulkan_scanout PRIVATE lx.drm lx.gfx)
    lumen_apply_module_properties(test_kms_vulkan_scanout)
    lumen_link_platform(test_kms_vulkan_scanout)
    target_include_directories(test_kms_vulkan_scanout PRIVATE tests)
    add_test(NAME test_kms_vulkan_scanout COMMAND test_kms_vulkan_scanout)

    # The present-mode policy (AGENTS.md §5; docs/invariants.md "Present mode"):
    # `resolve_present_mode` per GPU tier, explicit modes unchanged, `output_manager`
    # following the tier with a per-output mode winning.
    add_executable(test_present_mode tests/test_present_mode.cpp)
    target_link_libraries(test_present_mode PRIVATE lx.compositor lx.gfx)
    lumen_apply_module_properties(test_present_mode)
    lumen_link_platform(test_present_mode)
    target_include_directories(test_present_mode PRIVATE tests)
    add_test(NAME test_present_mode COMMAND test_present_mode)

    # The overflow caps (AGENTS.md §5; docs/invariants.md "Overflow caps"): every
    # fixed-capacity structure a test can reach, past its capacity under each
    # `overflow_action` its API offers — never silent unbounded growth. Its last case
    # reads modules/ of this tree: a file there that names an action and that no case
    # drives and its report does not name fails it.
    add_executable(test_overflow_caps tests/test_overflow_caps.cpp)
    target_link_libraries(test_overflow_caps PRIVATE
        lx.ui lx.scene lx.gfx lx.text lx.runtime lx.a11y lx.trace)
    lumen_apply_module_properties(test_overflow_caps)
    lumen_link_platform(test_overflow_caps)
    target_include_directories(test_overflow_caps PRIVATE tests)
    target_compile_definitions(test_overflow_caps PRIVATE
        LUMEN_TEST_FONT_DIR="${CMAKE_SOURCE_DIR}/tests/fonts"
        LUMEN_TEST_MODULES_DIR="${CMAKE_SOURCE_DIR}/modules")
    add_test(NAME test_overflow_caps COMMAND test_overflow_caps)

    # The GPU pools (AGENTS.md §5; docs/invariants.md "GPU pools"): `pipeline_cache` and
    # `timeline_semaphore_pool` handing back what an earlier frame used. The semaphore half
    # brings up a Vulkan device (the sanitizer environment below).
    add_executable(test_gpu_pools tests/test_gpu_pools.cpp)
    target_link_libraries(test_gpu_pools PRIVATE lx.gfx)
    lumen_apply_module_properties(test_gpu_pools)
    lumen_link_platform(test_gpu_pools)
    target_include_directories(test_gpu_pools PRIVATE tests)
    add_test(NAME test_gpu_pools COMMAND test_gpu_pools)

    # The memory-pressure cascade (AGENTS.md §5; docs/invariants.md "Memory-pressure
    # cascade"): a started compositor's own coordinator driving its own import cache and
    # buffer lifecycle. On virtual outputs — no card, no DRM master, no KMS, and (the
    # seat-less start) no logind session and no libinput seat: the fixture is hermetic.
    add_executable(test_memory_pressure_cascade tests/test_memory_pressure_cascade.cpp)
    target_link_libraries(test_memory_pressure_cascade PRIVATE lx.compositor lx.runtime lx.gfx)
    lumen_apply_module_properties(test_memory_pressure_cascade)
    lumen_link_platform(test_memory_pressure_cascade)
    target_include_directories(test_memory_pressure_cascade PRIVATE tests)
    add_test(NAME test_memory_pressure_cascade COMMAND test_memory_pressure_cascade)
    set_tests_properties(test_memory_pressure_cascade PROPERTIES TIMEOUT 90)

    # The seat-less virtual-outputs start: no logind session taken, no real input seat
    # opened, the keymap still compiled. Hermetic — asserts on the compositor's own
    # process, never on the host.
    add_executable(test_seatless_virtual_start tests/test_seatless_virtual_start.cpp)
    target_link_libraries(test_seatless_virtual_start PRIVATE lx.compositor lx.runtime)
    lumen_apply_module_properties(test_seatless_virtual_start)
    lumen_link_platform(test_seatless_virtual_start)
    target_include_directories(test_seatless_virtual_start PRIVATE tests)
    add_test(NAME test_seatless_virtual_start COMMAND test_seatless_virtual_start)
    set_tests_properties(test_seatless_virtual_start PROPERTIES TIMEOUT 90)

    # A sanitizer report must fail the test, not just print to stderr.
    set(LUMEN_TSAN_OPTS "halt_on_error=1")
    set(LUMEN_ASAN_OPTS "halt_on_error=1:abort_on_error=1")
    set(LUMEN_UBSAN_OPTS "halt_on_error=1:print_stacktrace=1")

    # Both suppression files apply everywhere. They are scoped to third-party shared
    # objects by name, so a test that never loads a graphics driver simply matches nothing
    # — and any test that later grows a compositor gets the right behavior without being
    # remembered here. Only the blunt instruments below are opt-in.
    set(LUMEN_SANITIZER_ENV
        "TSAN_OPTIONS=${LUMEN_TSAN_OPTS}:suppressions=${CMAKE_SOURCE_DIR}/tests/sanitizers/tsan.supp"
        "ASAN_OPTIONS=${LUMEN_ASAN_OPTS}"
        "LSAN_OPTIONS=suppressions=${CMAKE_SOURCE_DIR}/tests/sanitizers/lsan.supp"
        "UBSAN_OPTIONS=${LUMEN_UBSAN_OPTS}")

    # Tests that bring up a Vulkan device load the system ICD, whose teardown is not
    # sanitizer-clean. Both concessions below are scoped to these two tests alone, so the
    # rest of the suite keeps full leak and race detection. Analysis in TEST.md.
    set(LUMEN_SANITIZER_ENV_VULKAN_ICD
        # Races among the driver's own threads, suppressed by object name — see
        # tests/sanitizers/tsan.supp for why it is scoped that way and not by symbol.
        "TSAN_OPTIONS=${LUMEN_TSAN_OPTS}:suppressions=${CMAKE_SOURCE_DIR}/tests/sanitizers/tsan.supp"
        "ASAN_OPTIONS=${LUMEN_ASAN_OPTS}"
        # The ICD is dlclose'd before LSan's exit check, so its frames resolve to
        # "<unknown module>" and no `leak:` pattern can match them. Turning off the exit
        # leak check is the only scoping available here; every other ASan check
        # (use-after-free, overflow, out-of-bounds) stays active for these tests.
        "LSAN_OPTIONS=detect_leaks=0"
        "UBSAN_OPTIONS=${LUMEN_UBSAN_OPTS}")

    # Per-test ENVIRONMENT overwrites (it is a whole-list property), so the sanitizer
    # environment is NOT handed out per test above — it is appended to every test once,
    # at the bottom of this file, after the last add_test. Tests that need a different
    # variant of it (the Vulkan-ICD and EGL-display concessions below) are excluded from
    # that append and set their full environment here.
    set(LUMEN_SANITIZER_EXCLUDES "")
    if(TARGET test_client_swapchain)
        # Its Vulkan tier brings up lavapipe: the ICD's teardown needs the Vulkan settings.
        list(APPEND LUMEN_SANITIZER_EXCLUDES test_client_swapchain)
        set_tests_properties(test_client_swapchain PROPERTIES ENVIRONMENT
            "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
    endif()
    if(TARGET test_ui_golden)
        # It brings up a Vulkan device (ui_vk): the ICD's threads and dlclose need the same
        # sanitizer settings as the other Vulkan tests.
        list(APPEND LUMEN_SANITIZER_EXCLUDES test_ui_golden)
        set_tests_properties(test_ui_golden PROPERTIES ENVIRONMENT "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
        if(TEST test_ui_golden_vk_validation)
            list(APPEND LUMEN_SANITIZER_EXCLUDES test_ui_golden_vk_validation)
            set_tests_properties(test_ui_golden_vk_validation PROPERTIES ENVIRONMENT
                "${LUMEN_SANITIZER_ENV_VULKAN_ICD};LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=${LUMEN_VK_VALIDATION_LAYER}")
        endif()
    endif()

    set_tests_properties(test_dmabuf_composite test_dmabuf_nv12 test_kms_vulkan_scanout test_downsample
        PROPERTIES ENVIRONMENT "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
    list(APPEND LUMEN_SANITIZER_EXCLUDES test_dmabuf_composite test_dmabuf_nv12 test_kms_vulkan_scanout test_downsample)
    # It brings up a Vulkan device for its semaphore pool: the ICD's teardown needs the same
    # settings, and a wedged driver must not hang the suite.
    set_tests_properties(test_gpu_pools PROPERTIES TIMEOUT 120
        ENVIRONMENT "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
    list(APPEND LUMEN_SANITIZER_EXCLUDES test_gpu_pools)
    # Bringing up an EGL display leaks the dri2 driver's process-lifetime globals; on
    # this toolchain those frames symbolize to Mesa source paths, so no object-name
    # leak: pattern can match them (the Vulkan ICD's "<unknown module>" case below with
    # a different reason). Same concession, same scope: these tests only.
    set(lumen_gl_display_tests "")
    foreach(gl_display_test IN ITEMS test_gl_capture test_backdrop_blur test_color_management)
        if(TEST ${gl_display_test})
            list(APPEND lumen_gl_display_tests ${gl_display_test})
        endif()
    endforeach()
    if(lumen_gl_display_tests)
        set_tests_properties(${lumen_gl_display_tests} PROPERTIES ENVIRONMENT
            "TSAN_OPTIONS=${LUMEN_TSAN_OPTS}:suppressions=${CMAKE_SOURCE_DIR}/tests/sanitizers/tsan.supp;ASAN_OPTIONS=${LUMEN_ASAN_OPTS};LSAN_OPTIONS=detect_leaks=0;UBSAN_OPTIONS=${LUMEN_UBSAN_OPTS}")
        list(APPEND LUMEN_SANITIZER_EXCLUDES ${lumen_gl_display_tests})
    endif()
    if(TARGET test_deco_titles)
        list(APPEND LUMEN_SANITIZER_EXCLUDES test_deco_titles)
        set_tests_properties(test_deco_titles PROPERTIES ENVIRONMENT "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
        if(TEST test_deco_titles_vk_validation)
            # The validation layer embeds SPIRV-Tools, whose internal std::stable_sort
            # allocates its temp buffer with nothrow operator new and frees it with
            # operator delete — ASan classifies that third-party pair as an
            # alloc-dealloc-mismatch and no object-name suppression exists for an ASan
            # mismatch (every Lumen-owned pair of that shape is fixed; plain
            # test_deco_titles keeps the full check). Disabled for this opt-in
            # validation run only.
            list(APPEND LUMEN_SANITIZER_EXCLUDES test_deco_titles_vk_validation)
            set_tests_properties(test_deco_titles_vk_validation PROPERTIES ENVIRONMENT
                "${LUMEN_SANITIZER_ENV_VULKAN_ICD};ASAN_OPTIONS=${LUMEN_ASAN_OPTS}:alloc_dealloc_mismatch=0;LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=${LUMEN_VK_VALIDATION_LAYER}")
        endif()
    endif()
endif()

# ── Fuzzers ──────────────────────────────────────────────────────────────────
#
# Opt-in and clang-only. The compositor's socket is its one untrusted input, so the
# request-dispatch path is the boundary worth fuzzing.
if(LUMEN_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "LUMEN_BUILD_FUZZERS requires clang (libFuzzer)")
    endif()

    add_executable(fuzz_wayland_dispatch tests/fuzz_wayland_dispatch.cpp)
    # Seeds that reach past the header into real dispatch — see tests/fuzz/corpus/README.
    file(COPY "${CMAKE_SOURCE_DIR}/tests/fuzz/corpus" DESTINATION "${CMAKE_BINARY_DIR}")
    target_link_libraries(fuzz_wayland_dispatch PRIVATE lx.compositor)
    lumen_apply_module_properties(fuzz_wayland_dispatch)
    lumen_link_platform(fuzz_wayland_dispatch)
    target_include_directories(fuzz_wayland_dispatch PRIVATE tests "${LUMEN_GENERATED_DIR}")
    # address+fuzzer, not fuzzer alone: a memory-safety bug in protocol handling is the
    # thing worth finding here, and without ASan most of them are silent.
    target_compile_options(fuzz_wayland_dispatch PRIVATE -fsanitize=fuzzer,address -g)
    target_link_options(fuzz_wayland_dispatch PRIVATE -fsanitize=fuzzer,address)

    # A short run in CI is a smoke test, not a campaign — it catches a harness that stopped
    # building or immediately crashes, while real fuzzing runs long and out of band.
    add_test(NAME fuzz_wayland_dispatch_smoke
        COMMAND fuzz_wayland_dispatch "${CMAKE_BINARY_DIR}/corpus"
                -max_total_time=10 -rss_limit_mb=2048)
    set_tests_properties(fuzz_wayland_dispatch_smoke PROPERTIES TIMEOUT 120
        ENVIRONMENT "${LUMEN_SANITIZER_ENV_VULKAN_ICD}")
    # Its full environment is set above; the base append below must not re-enable the
    # leak check the Vulkan ICD variant turns off.
    list(APPEND LUMEN_SANITIZER_EXCLUDES fuzz_wayland_dispatch_smoke)
endif()

# No test reads the user's configuration file (~/.config/lumen/config.toml): every test
# starts from the defaults unless it points LUMEN_CONFIG at a file of its own.
get_property(_lumen_tests DIRECTORY PROPERTY TESTS)
if(_lumen_tests)
    set_property(TEST ${_lumen_tests} APPEND PROPERTY ENVIRONMENT "LUMEN_CONFIG=0")
endif()

# The sanitizer environment for every test, appended once here — after the last add_test,
# so no per-test ENVIRONMENT assignment (a whole-list overwrite) can drop it silently.
# This is what makes "the suppression files apply everywhere" true: a test that brings up
# a graphics driver gets the third-party race suppressions without being remembered in a
# list. The tests whose sanitizer environment is a different variant set their full
# environment explicitly above and are listed in LUMEN_SANITIZER_EXCLUDES — appending the
# base variant would re-enable the very check their variant turns off (the last
# assignment of a variable wins).
if(LUMEN_BUILD_TESTS AND LUMEN_SANITIZER_ENV)
    if(LUMEN_SANITIZER_EXCLUDES)
        list(REMOVE_ITEM _lumen_tests ${LUMEN_SANITIZER_EXCLUDES})
    endif()
    set_property(TEST ${_lumen_tests} APPEND PROPERTY ENVIRONMENT ${LUMEN_SANITIZER_ENV})
endif()

message(STATUS "Lumen ${PROJECT_VERSION} — C++${CMAKE_CXX_STANDARD} — ${CMAKE_CXX_COMPILER_ID}")
