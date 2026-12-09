# lumen-dm install-time provisioning (ADR-015, amended 2026-12-08): the greeter account,
# unit registration and graphical default — the steps the README used to demand by hand —
# happen in the install itself. The display manager is the split-VT broker package
# (lumen-greetd-split-vt): it owns the canonical lumen-dm.service and
# /etc/lumen-dm/greetd.toml, so this provision enables the manager only when that package
# is installed and prints the exact makepkg step when it is not — the payloads are
# verified by content, because a pre-amendment plain install leaves plain-shaped files
# at the same paths. Everything the logic probes is a plain variable so the test harness
# can drive it against fakes (tests/test_lumen_dm_install.py): the sysusers fragment,
# the systemctl binary, the systemd-state/alias probes and the broker binary/config/unit
# paths.
#
# Skipped, with the manual steps printed, whenever this install is not the system's:
# packaging trees (DESTDIR) provision on the target machine, not in the staging area.

if(DEFINED ENV{DESTDIR} AND NOT "$ENV{DESTDIR}" STREQUAL "")
    message(STATUS
        "lumen-dm: packaging install (DESTDIR set) — apply lumen-dm.conf with "
        "systemd-sysusers and enable lumen-dm.service on the target machine")
    return()
endif()

if(NOT LUMEN_DM_SYSUSERS_CONF)
    set(LUMEN_DM_SYSUSERS_CONF "/usr/lib/sysusers.d/lumen-dm.conf")
endif()
if(NOT LUMEN_DM_SYSTEMCTL)
    find_program(LUMEN_DM_SYSTEMCTL systemctl)
endif()
if(NOT LUMEN_DM_SYSTEMD_RUNNING)
    set(LUMEN_DM_SYSTEMD_RUNNING "/run/systemd/system")
endif()
if(NOT LUMEN_DM_ALIAS)
    set(LUMEN_DM_ALIAS "/etc/systemd/system/display-manager.service")
endif()
# The broker package's payloads (deploy/lumen-dm/broker/PKGBUILD installs them to /usr).
if(NOT LUMEN_DM_BROKER_BIN)
    set(LUMEN_DM_BROKER_BIN "/usr/libexec/lumen-greetd-split-vt")
endif()
if(NOT LUMEN_DM_BROKER_CONFIG)
    set(LUMEN_DM_BROKER_CONFIG "/etc/lumen-dm/greetd.toml")
endif()
# The broker package also installs the canonical unit; its ExecStart names the broker.
if(NOT LUMEN_DM_BROKER_UNIT)
    set(LUMEN_DM_BROKER_UNIT "/usr/lib/systemd/system/lumen-dm.service")
endif()

if(NOT LUMEN_DM_SYSTEMCTL OR NOT EXISTS "${LUMEN_DM_SYSTEMD_RUNNING}")
    message(WARNING
        "lumen-dm: booted systemd system manager not detected — finish by hand:\n"
        "  sudo systemd-sysusers ${LUMEN_DM_SYSUSERS_CONF}\n"
        "  install deploy/lumen-dm/broker (makepkg -si), then "
        "sudo systemctl daemon-reload && sudo systemctl enable lumen-dm.service")
    return()
endif()

# The greeter account, idempotently. Without it greetd cannot run the greeter user,
# so a failure here is fatal for the provision — say so and stop.
execute_process(COMMAND systemd-sysusers "${LUMEN_DM_SYSUSERS_CONF}"
    RESULT_VARIABLE _dm_result
    ERROR_VARIABLE _dm_stderr
    OUTPUT_QUIET)
if(_dm_result)
    message(WARNING
        "lumen-dm: systemd-sysusers failed (exit ${_dm_result}) ${_dm_stderr}\n"
        "create the greeter account by hand: sudo systemd-sysusers ${LUMEN_DM_SYSUSERS_CONF}")
    return()
endif()

# The split-VT broker package gates everything else: without the patched greetd there
# is no unit to enable — the plain same-VT manager was removed with the amendment.
# The payloads are verified by content, not existence: a host migrating from a
# pre-amendment plain install plus an old (pre-0.10.3-2) broker package has files at
# both paths whose unit still ExecStarts stock greetd and whose config still runs the
# same-VT session — enabling lumen-dm.service over those would report the split-VT
# handoff while booting the removed plain manager.
if(NOT EXISTS "${LUMEN_DM_BROKER_BIN}" OR NOT EXISTS "${LUMEN_DM_BROKER_CONFIG}"
        OR NOT EXISTS "${LUMEN_DM_BROKER_UNIT}")
    message(WARNING
        "lumen-dm: the split-VT broker is missing (${LUMEN_DM_BROKER_BIN}, "
        "${LUMEN_DM_BROKER_CONFIG} or ${LUMEN_DM_BROKER_UNIT} not found) — nothing to "
        "enable yet. Build and "
        "install it, then re-run this install or enable by hand:\n"
        "  cd <lumen-source>/deploy/lumen-dm/broker && makepkg -si\n"
        "  sudo systemctl daemon-reload && sudo systemctl enable lumen-dm.service")
    return()
endif()

file(STRINGS "${LUMEN_DM_BROKER_UNIT}" _dm_unit_lines
    REGEX "^[ \t]*ExecStart[ \t]*=[ \t]*[-@:+!]*([^ \t]*/)?lumen-greetd-split-vt([ \t]|$)")
file(STRINGS "${LUMEN_DM_BROKER_CONFIG}" _dm_config_user_vt
    REGEX "^[ \t]*user_vt[ \t]*=[ \t]*[1-9][0-9]*([ \t]*(#.*)?)?$")
file(STRINGS "${LUMEN_DM_BROKER_CONFIG}" _dm_config_split_vt
    REGEX "^[ \t]*command[ \t]*=[ \t]*[\"'][^\"']*--split-vt")
if("${_dm_unit_lines}" STREQUAL ""
        OR "${_dm_config_user_vt}" STREQUAL ""
        OR "${_dm_config_split_vt}" STREQUAL "")
    # The 2026-12-09 notebook trap: the broker package's config arrived as a
    # .pacnew beside the live plain one (pacman cannot overwrite an unowned
    # file), so the broker ran the plain config and every login showed the
    # console. When that file exists, name the exact merge command — a prose
    # hint scrolled past once already.
    set(_dm_pacnew_hint "")
    if(EXISTS "${LUMEN_DM_BROKER_CONFIG}.pacnew")
        set(_dm_pacnew_hint
            "\n  the broker's config arrived as ${LUMEN_DM_BROKER_CONFIG}.pacnew — merge it now:\n"
            "  sudo mv \"${LUMEN_DM_BROKER_CONFIG}.pacnew\" \"${LUMEN_DM_BROKER_CONFIG}\"")
    endif()
    message(WARNING
        "lumen-dm: the files at ${LUMEN_DM_BROKER_UNIT} and ${LUMEN_DM_BROKER_CONFIG} "
        "are not the split-VT broker's (the unit's ExecStart must run "
        "lumen-greetd-split-vt; the config must set user_vt and pass --split-vt) — "
        "a pre-amendment plain install is in the way. Reinstall the broker package "
        "over it, then re-run this install or enable "
        "by hand:"
        "${_dm_pacnew_hint}\n"
        "  cd <lumen-source>/deploy/lumen-dm/broker && makepkg -si\n"
        "  sudo systemctl daemon-reload && sudo systemctl enable lumen-dm.service")
    return()
endif()

# The alias is the display-manager contract. Another manager owning it is the one case
# the install must not force (README): print the exact switch instead of clobbering.
# IS_SYMLINK alongside EXISTS: a dangling alias is still an owner, not an empty slot.
if(EXISTS "${LUMEN_DM_ALIAS}" OR IS_SYMLINK "${LUMEN_DM_ALIAS}")
    execute_process(COMMAND readlink -f "${LUMEN_DM_ALIAS}"
        OUTPUT_VARIABLE _dm_owner
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    get_filename_component(_dm_owner "${_dm_owner}" NAME)
    if(NOT _dm_owner STREQUAL "lumen-dm.service")
        message(WARNING
            "lumen-dm: display-manager.service belongs to ${_dm_owner} — lumen-dm NOT "
            "enabled. To switch: sudo systemctl disable --now ${_dm_owner} && "
            "sudo systemctl enable lumen-dm.service")
        return()
    endif()
endif()

execute_process(COMMAND "${LUMEN_DM_SYSTEMCTL}" daemon-reload
    RESULT_VARIABLE _dm_result ERROR_QUIET OUTPUT_QUIET)
if(_dm_result)
    message(WARNING
        "lumen-dm: systemctl daemon-reload failed (exit ${_dm_result}) — run it by hand "
        "before enabling lumen-dm.service")
    return()
endif()

execute_process(COMMAND "${LUMEN_DM_SYSTEMCTL}" enable lumen-dm.service
    RESULT_VARIABLE _dm_result
    ERROR_VARIABLE _dm_stderr
    OUTPUT_QUIET)
if(_dm_result)
    message(WARNING
        "lumen-dm: systemctl enable lumen-dm.service failed (exit ${_dm_result}) ${_dm_stderr}")
    return()
endif()

# A machine whose default target is multi-user boots to console logins only; the
# display manager is pulled in by graphical.target.
execute_process(COMMAND "${LUMEN_DM_SYSTEMCTL}" get-default
    OUTPUT_VARIABLE _dm_default
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _dm_default MATCHES "^graphical\\.target$")
    execute_process(COMMAND "${LUMEN_DM_SYSTEMCTL}" set-default graphical.target
        RESULT_VARIABLE _dm_result ERROR_QUIET OUTPUT_QUIET)
    if(_dm_result)
        message(WARNING
            "lumen-dm: could not set graphical.target (exit ${_dm_result}) — run: "
            "sudo systemctl set-default graphical.target")
    else()
        message(STATUS "lumen-dm: default target ${_dm_default} -> graphical.target")
    endif()
endif()

message(STATUS
    "lumen-dm: enabled — the greeter takes VT1 on the next boot and the session runs on "
    "VT7. Keep a working text login on VT2 (Ctrl+Alt+F2) as the recovery path; "
    "journalctl -b -u lumen-dm.service diagnoses a failed start.")
