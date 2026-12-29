# Install-time configuration of the session files (design-session-and-wm S.9): the systemd
# user units, the wayland-sessions entry, lumen-session and the portal files name absolute
# paths of the installed binaries, so they are configured here, at install time, against
# the prefix being installed to — `cmake --install build --prefix DIR` gives DIR's paths,
# and nothing is written outside DIR (plus $DESTDIR).
#
# Set by the install(CODE) before this script: LUMEN_SOURCE_DIR, LUMEN_BINARY_DIR,
# LUMEN_STAGE_DIR, LUMEN_UNIT_DIR_OVERRIDE, LUMEN_SYSTEMD_UNIT_DIR_USR, LUMEN_PORTAL_BUILT,
# LUMEN_DM_BUILT, LUMEN_SYSTEMD_SYSUSERS_DIR_USR,
# LUMEN_BINDIR_REL, LUMEN_LIBEXECDIR_REL, LUMEN_DATADIR_REL.

set(_prefix "${CMAKE_INSTALL_PREFIX}")
set(LUMEN_BINDIR "${_prefix}/${LUMEN_BINDIR_REL}")
set(LUMEN_PORTAL_EXEC "${_prefix}/${LUMEN_LIBEXECDIR_REL}/xdg-desktop-portal-lumen")
if(LUMEN_UNIT_DIR_OVERRIDE)
    set(_unit_dir "${LUMEN_UNIT_DIR_OVERRIDE}")
elseif(_prefix STREQUAL "/usr" AND LUMEN_SYSTEMD_UNIT_DIR_USR)
    set(_unit_dir "${LUMEN_SYSTEMD_UNIT_DIR_USR}")
else()
    set(_unit_dir "${_prefix}/lib/systemd/user")
endif()
if(_prefix STREQUAL "/usr")
    set(_sysconf "/etc")
else()
    set(_sysconf "${_prefix}/etc")
endif()
set(_data "${_prefix}/${LUMEN_DATADIR_REL}")
set(LUMEN_DEFAULT_CONFIG "${_data}/lumen/config.toml")

file(MAKE_DIRECTORY "${LUMEN_STAGE_DIR}")
function(lumen_stage src name)
    configure_file("${LUMEN_SOURCE_DIR}/${src}" "${LUMEN_STAGE_DIR}/${name}" @ONLY)
endfunction()

lumen_stage(deploy/systemd/lumen-compositor.service.in lumen-compositor.service)
lumen_stage(deploy/systemd/lumen-shell.service.in lumen-shell.service)
# The panel's unit (ADR-014 §1.4/§6, the phase-4 switchover): staged and installed
# like the shell's, part of the default session — the compositor pulls it in with
# `Wants=lumen-panel.service`.
lumen_stage(deploy/systemd/lumen-panel.service.in lumen-panel.service)
file(INSTALL DESTINATION "${_unit_dir}" TYPE FILE FILES
    "${LUMEN_STAGE_DIR}/lumen-compositor.service"
    "${LUMEN_STAGE_DIR}/lumen-shell.service"
    "${LUMEN_STAGE_DIR}/lumen-panel.service"
    "${LUMEN_SOURCE_DIR}/deploy/systemd/lumen-shutdown.target")

lumen_stage(deploy/wayland-sessions/lumen.desktop.in lumen.desktop)
file(INSTALL DESTINATION "${_data}/wayland-sessions" TYPE FILE FILES
    "${LUMEN_STAGE_DIR}/lumen.desktop")

# The launcher finds these in XDG_DATA_DIRS and their binaries on PATH. The install
# script gets the build tree through LUMEN_BINARY_DIR (not CMAKE_BINARY_DIR).
file(INSTALL DESTINATION "${_data}/applications" TYPE FILE FILES
    "${LUMEN_BINARY_DIR}/share/applications/org.lumen.Settings.desktop"
    "${LUMEN_BINARY_DIR}/share/applications/org.lumen.UIDemo.desktop"
    "${LUMEN_BINARY_DIR}/share/applications/org.lumen.Performance.desktop")

lumen_stage(scripts/lumen-session.in lumen-session)
file(INSTALL DESTINATION "${LUMEN_BINDIR}" TYPE PROGRAM FILES "${LUMEN_STAGE_DIR}/lumen-session")

if(LUMEN_PORTAL_BUILT)
    lumen_stage(deploy/systemd/xdg-desktop-portal-lumen.service.in xdg-desktop-portal-lumen.service)
    lumen_stage(deploy/portal/org.freedesktop.impl.portal.desktop.lumen.service.in
        org.freedesktop.impl.portal.desktop.lumen.service)
    lumen_stage(deploy/xdg/xdg-desktop-portal-wlr/Lumen.in Lumen)
    file(INSTALL DESTINATION "${_unit_dir}" TYPE FILE FILES
        "${LUMEN_STAGE_DIR}/xdg-desktop-portal-lumen.service")
    file(INSTALL DESTINATION "${_data}/dbus-1/services" TYPE FILE FILES
        "${LUMEN_STAGE_DIR}/org.freedesktop.impl.portal.desktop.lumen.service")
    file(INSTALL DESTINATION "${_sysconf}/xdg/xdg-desktop-portal-wlr" TYPE FILE FILES
        "${LUMEN_STAGE_DIR}/Lumen")
endif()

if(LUMEN_DM_BUILT)
    set(_sysusers_dir "${_prefix}/lib/sysusers.d")
    if(_prefix STREQUAL "/usr" AND LUMEN_SYSTEMD_SYSUSERS_DIR_USR)
        set(_sysusers_dir "${LUMEN_SYSTEMD_SYSUSERS_DIR_USR}")
    endif()
    # The display manager itself is the split-VT broker package (ADR-015, amended
    # 2026-12-08): its PKGBUILD installs the canonical lumen-dm.service and
    # /etc/lumen-dm/greetd.toml, so this install stages only the greeter account —
    # the broker's config runs the same lumen-dm user — and runs the provision.
    file(INSTALL DESTINATION "${_sysusers_dir}" TYPE FILE FILES
        "${LUMEN_SOURCE_DIR}/deploy/lumen-dm/lumen-dm.conf")
    # Provisioning (ADR-015 install contract): everything `systemctl enable` used to
    # demand by hand — greeter account, unit registration, graphical default — runs at
    # install time, when this install IS the system's (/usr, no DESTDIR). The script
    # exits early with the manual steps whenever that is not the case.
    lumen_stage(cmake/LumenDmProvision.cmake lumen-dm-provision.cmake)
    set(LUMEN_DM_SYSUSERS_CONF "${_sysusers_dir}/lumen-dm.conf")
    include("${LUMEN_STAGE_DIR}/lumen-dm-provision.cmake")
endif()
