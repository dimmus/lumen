# lumen-dm install-time provisioning (ADR-015): the greeter account, unit registration
# and graphical default — the steps the README used to demand by hand — happen in the
# install itself. Everything the logic probes is a plain variable so the test harness
# can drive it against fakes (tests/test_lumen_dm_install.py): the sysusers fragment,
# the systemctl binary and the systemd-state/alias probes.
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

if(NOT LUMEN_DM_SYSTEMCTL OR NOT EXISTS "${LUMEN_DM_SYSTEMD_RUNNING}")
    message(WARNING
        "lumen-dm: booted systemd system manager not detected — finish by hand:\n"
        "  sudo systemd-sysusers ${LUMEN_DM_SYSUSERS_CONF}\n"
        "  sudo systemctl daemon-reload && sudo systemctl enable lumen-dm.service")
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
    "lumen-dm: enabled — the greeter takes VT1 on the next boot. Keep a working text "
    "login (Ctrl+Alt+F2) as the recovery path; journalctl -b -u lumen-dm.service "
    "diagnoses a failed start.")
