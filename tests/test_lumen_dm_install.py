"""Verify display-manager packaging and install-time provisioning without touching the host.

Three shapes are proven (ADR-015, amended 2026-12-08 — the split-VT broker IS the
display manager):
- the canonical sources in deploy/lumen-dm/broker/ carry the display-manager contract:
  the broker unit (canonical lumen-dm.service, no self-conflict) and the broker config
  (VT1 greeter / VT7 session, no initial_session);
- packaging (DESTDIR): the Lumen install stages the sysusers fragment and nothing
  display-manager-shaped beyond it — the unit and greetd config belong to the broker
  package — and the provision defers to the target machine;
- a real /usr install: the provision creates the greeter account, enables the manager
  only when the broker package is present (manual makepkg step when not), refuses a
  foreign display-manager alias and fixes the default target — against fake
  systemctl / systemd-sysusers binaries and fixture probe paths, never the host's.
"""

import configparser
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib


def install_script(source, build, cmake, destdir, prefix):
    env = dict(os.environ, DESTDIR=str(destdir))
    script = destdir / "stage.cmake"
    lines = {
        "CMAKE_INSTALL_PREFIX": prefix,
        "LUMEN_SOURCE_DIR": source,
        "LUMEN_BINARY_DIR": build,
        "LUMEN_STAGE_DIR": destdir / "templates",
        "LUMEN_BINDIR_REL": "bin",
        "LUMEN_LIBEXECDIR_REL": "libexec",
        "LUMEN_DATADIR_REL": "share",
        "LUMEN_DM_BUILT": "ON",
        "LUMEN_SYSTEMD_SYSUSERS_DIR_USR": "/usr/lib/sysusers.d",
    }
    script.write_text(
        "".join(f"set({key} [==[{value}]==])\n" for key, value in lines.items())
        + f"include([==[{source / 'cmake/LumenInstallSession.cmake'}]==])\n"
    )
    return subprocess.run([cmake, "-P", str(script)], env=env, check=True,
                          capture_output=True, text=True)


def check(source, build, cmake, prefix):
    with tempfile.TemporaryDirectory(prefix="lumen-dm-install-") as scratch:
        destdir = Path(scratch)
        proc = install_script(source, build, cmake, destdir, prefix)
        sysusers = destdir / f"{prefix[1:]}/lib/sysusers.d/lumen-dm.conf"

        # The install stages the greeter account (the broker config runs the same
        # lumen-dm user) — and nothing else display-manager-shaped: the unit and
        # greetd config are the broker package's payloads.
        assert sysusers.read_text().splitlines()[-1].startswith("u lumen-dm ")
        assert not list(destdir.rglob("lumen-dm.service")), "install staged the manager unit"
        assert not list(destdir.rglob("display-manager.service")), "install enabled the manager"
        assert not list(destdir.rglob("greetd.toml")), "install staged the greetd config"
        assert "packaging install" in proc.stdout, proc.stdout


def check_canonical_sources(source):
    """The broker package's unit + config are the display manager's contract."""
    unit = configparser.ConfigParser(interpolation=None)
    assert unit.read(source / "deploy/lumen-dm/broker/lumen-dm.service")
    assert unit["Install"]["Alias"] == "display-manager.service"
    assert unit["Unit"]["Conflicts"] == (
        "getty@tty1.service getty@tty7.service greetd.service"
    )
    assert "lumen-dm.service" not in unit["Unit"]["Conflicts"], "self-conflict"
    assert unit["Service"]["UMask"] == "0077"
    assert unit["Service"]["ExecStart"] == (
        "/usr/libexec/lumen-greetd-split-vt --config /etc/lumen-dm/greetd.toml"
    )

    greetd = tomllib.loads((source / "deploy/lumen-dm/broker/greetd.toml").read_text())
    assert greetd["terminal"] == {"vt": 1, "switch": True, "user_vt": 7}
    assert greetd["general"]["source_profile"] is False
    assert "initial_session" not in greetd, "user_vt forbids autologin"
    assert greetd["default_session"]["user"] == "lumen-dm"
    assert greetd["default_session"]["command"] == (
        "/usr/libexec/lumen-dm /usr/bin/lumen-session --split-vt"
    )

    pkgbuild = (source / "deploy/lumen-dm/broker/PKGBUILD").read_text()
    assert "backup=('etc/lumen-dm/greetd.toml')" in pkgbuild
    assert "usr/lib/systemd/system/lumen-dm.service" in pkgbuild
    assert "greetd-split-vt.toml" not in pkgbuild, "stale config name in PKGBUILD"
    assert "lumen-dm-split-vt" not in pkgbuild, "stale unit name in PKGBUILD"


# ── Provisioning against fakes ───────────────────────────────────────────────

FAKE_SYSTEMCTL = """#!/usr/bin/env bash
S="$FAKE_DM_STATE"
echo "systemctl $*" >>"$S/log"
case "$1" in
  get-default) cat "$S/default" ;;
  set-default) echo "$2" >"$S/default" ;;
  enable) touch "$S/enabled" ;;
  daemon-reload) touch "$S/reloaded" ;;
esac
exit 0
"""

FAKE_SYSUSERS = """#!/usr/bin/env bash
S="$FAKE_DM_STATE"
echo "systemd-sysusers $*" >>"$S/log"
touch "$S/user-created"
exit 0
"""


def provision_run(source, cmake, work, *, destdir=None, running=True,
                  alias=None, alias_target="gdm.service", default="multi-user.target",
                  broker_bin=True, broker_unit=True, broker_config=True,
                  unit_text=None, config_text=None, config_pacnew_text=None):
    """Run cmake/LumenDmProvision.cmake once against the fixture; return (proc, state)."""
    bin_dir = work / "bin"
    state = work / "state"
    bin_dir.mkdir(parents=True, exist_ok=True)
    state.mkdir(parents=True, exist_ok=True)
    (bin_dir / "systemctl").write_text(FAKE_SYSTEMCTL)
    (bin_dir / "systemd-sysusers").write_text(FAKE_SYSUSERS)
    for name in ("systemctl", "systemd-sysusers"):
        (bin_dir / name).chmod(0o755)
    (state / "default").write_text(f"{default}\n")
    if running:
        (state / "running").touch()
    if alias is not None:
        alias.parent.mkdir(parents=True, exist_ok=True)
        alias.symlink_to(work / alias_target)

    # The broker package's payloads, probed where the fixture says they live.
    # Each payload toggles independently so dropping any OR branch fails the test.
    broker_root = state / "broker"
    if broker_bin:
        (broker_root / "libexec").mkdir(parents=True, exist_ok=True)
        broker_bin_path = broker_root / "libexec" / "lumen-greetd-split-vt"
        broker_bin_path.write_text("#!/bin/true\n")
    else:
        broker_bin_path = state / "absent" / "lumen-greetd-split-vt"

    if broker_unit:
        (broker_root / "systemd").mkdir(parents=True, exist_ok=True)
        broker_unit_path = broker_root / "systemd" / "lumen-dm.service"
        if unit_text is None:
            unit_text = (source / "deploy/lumen-dm/broker/lumen-dm.service").read_text()
        broker_unit_path.write_text(unit_text)
    else:
        broker_unit_path = state / "absent" / "lumen-dm.service"

    if broker_config:
        (broker_root / "etc" / "lumen-dm").mkdir(parents=True, exist_ok=True)
        broker_config_path = broker_root / "etc" / "lumen-dm" / "greetd.toml"
        if config_text is None:
            config_text = (source / "deploy/lumen-dm/broker/greetd.toml").read_text()
        broker_config_path.write_text(config_text)
        if config_pacnew_text is not None:
            broker_config_path.with_name("greetd.toml.pacnew").write_text(config_pacnew_text)
    else:
        broker_config_path = state / "absent" / "etc" / "lumen-dm" / "greetd.toml"

    conf = work / "sysusers" / "lumen-dm.conf"
    conf.parent.mkdir(parents=True, exist_ok=True)
    conf.write_text("u lumen-dm - \"Lumen login greeter\" / /usr/bin/nologin\n")

    env = dict(os.environ)
    env["PATH"] = f"{bin_dir}:{env.get('PATH', '')}"
    env["FAKE_DM_STATE"] = str(state)
    env.pop("DESTDIR", None)
    if destdir is not None:
        env["DESTDIR"] = str(destdir)
    script = work / "provision.cmake"
    lines = {
        "LUMEN_DM_SYSUSERS_CONF": conf,
        "LUMEN_DM_SYSTEMD_RUNNING": state / ("running" if running else "absent"),
        "LUMEN_DM_ALIAS": alias if alias is not None else state / "no-alias",
        "LUMEN_DM_BROKER_BIN": broker_bin_path,
        "LUMEN_DM_BROKER_UNIT": broker_unit_path,
        "LUMEN_DM_BROKER_CONFIG": broker_config_path,
    }
    script.write_text(
        "".join(f"set({key} [==[{value}]==])\n" for key, value in lines.items())
        + f"include([==[{source / 'cmake/LumenDmProvision.cmake'}]==])\n"
    )
    proc = subprocess.run([cmake, "-P", str(script)], env=env,
                          capture_output=True, text=True)
    return proc, state


def check_provision(source, cmake):
    def run(work, **kw):
        return provision_run(source, cmake, work, **kw)

    def assert_enabled(state, log):
        assert "systemd-sysusers" in log and (state / "user-created").exists()
        assert "systemctl daemon-reload" in log and (state / "reloaded").exists()
        assert "systemctl enable lumen-dm.service" in log and (state / "enabled").exists()

    with tempfile.TemporaryDirectory(prefix="lumen-dm-provision-") as scratch:
        scratch = Path(scratch)

        # A fresh console-login machine with the broker installed: everything
        # provisioned, default switched.
        proc, state = run(scratch / "fresh")
        assert proc.returncode == 0, proc.stderr
        log = (state / "log").read_text()
        assert_enabled(state, log)
        assert "systemctl set-default graphical.target" in log
        assert (state / "default").read_text().strip() == "graphical.target"
        assert "WARNING" not in proc.stderr
        assert "greeter takes VT1" in proc.stdout and "VT7" in proc.stdout

        # Already graphical: enable, but the default target is left alone.
        proc, state = run(scratch / "graphical", default="graphical.target")
        assert proc.returncode == 0, proc.stderr
        log = (state / "log").read_text()
        assert "systemctl set-default" not in log
        assert_enabled(state, log)

        # Missing broker payloads — each checked independently so weakening OR to AND
        # or dropping any probe fails. The greeter account is still created (seat-
        # independent), nothing is enabled, and the exact makepkg step is printed.
        for case, kw in (
            ("nobroker-bin", {"broker_bin": False}),
            ("nobroker-unit", {"broker_unit": False}),
            ("nobroker-config", {"broker_config": False}),
        ):
            proc, state = run(scratch / case, **kw)
            assert proc.returncode == 0, proc.stderr
            log = (state / "log").read_text()
            assert "systemd-sysusers" in log and (state / "user-created").exists()
            assert "systemctl" not in log, f"{case}: enabled without complete broker"
            assert "makepkg" in proc.stderr and "lumen-dm.service" in proc.stderr
            assert "lumen-greetd-split-vt" in proc.stderr

        # Migration from a pre-amendment plain install plus an old broker package: all
        # three files exist, but the unit or config is still plain-shaped. Must refuse
        # to enable instead of silently enabling the removed plain service.
        plain_unit = "[Unit]\nDescription=Lumen DM\n[Service]\nExecStart=greetd --config /etc/lumen-dm/greetd.toml\n"
        plain_cfg = "[terminal]\nvt = 1\nswitch = true\n[default_session]\ncommand = \"/usr/libexec/lumen-dm /usr/bin/lumen-session\"\nuser = \"lumen-dm\"\n"
        no_user_vt_cfg = "[terminal]\nvt = 1\n[default_session]\ncommand = \"/usr/libexec/lumen-dm /usr/bin/lumen-session --split-vt\"\n"
        no_split_flag_cfg = "[terminal]\nvt = 1\nuser_vt = 7\n[default_session]\ncommand = \"/usr/libexec/lumen-dm /usr/bin/lumen-session\"\n"
        for case, kw in (
            ("stale-plain-both", {"unit_text": plain_unit, "config_text": plain_cfg}),
            ("stale-plain-unit", {"unit_text": plain_unit}),
            ("stale-no-user-vt", {"config_text": no_user_vt_cfg}),
            ("stale-no-split-flag", {"config_text": no_split_flag_cfg}),
        ):
            proc, state = run(scratch / case, **kw)
            assert proc.returncode == 0, proc.stderr
            log = (state / "log").read_text()
            assert "systemd-sysusers" in log and (state / "user-created").exists()
            assert "systemctl" not in log, f"{case}: enabled over stale plain payload"
            assert "makepkg" in proc.stderr and "pre-amendment" in proc.stderr

        # The 2026-12-09 notebook trap: the broker's config arrived as .pacnew
        # beside the live plain one (pacman cannot overwrite an unowned file), so
        # the broker ran the plain config and every login showed the console.
        # With the pacnew present the provision names the exact merge command;
        # without one, only the generic reinstall step appears.
        broker_cfg = (source / "deploy/lumen-dm/broker/greetd.toml").read_text()
        proc, state = run(scratch / "stale-with-pacnew",
                          config_text=plain_cfg, config_pacnew_text=broker_cfg)
        assert proc.returncode == 0, proc.stderr
        assert "greetd.toml.pacnew" in proc.stderr and "sudo mv" in proc.stderr, proc.stderr

        proc, state = run(scratch / "stale-plain-live", config_text=plain_cfg)
        assert proc.returncode == 0, proc.stderr
        assert "makepkg" in proc.stderr
        # The case directory name must not carry the word: it reaches the
        # assertion through CMake's "Call Stack" line, not through the message.
        assert "pacnew" not in proc.stderr, f"generic hint leaked a pacnew mention:\n{proc.stderr}"

        # Another manager owns the display-manager alias: refuse to clobber it.
        alias = scratch / "owned" / "etc-systemd" / "display-manager.service"
        proc, state = run(scratch / "owned", alias=alias)
        assert proc.returncode == 0, proc.stderr
        log = (state / "log").read_text()
        assert "systemctl enable" not in log, "install forced the alias over another manager"
        assert "systemd-sysusers" in log  # account creation is seat-independent
        assert "gdm.service" in proc.stderr and "NOT" in proc.stderr

        # Reinstall over our own alias: enable stays idempotent.
        alias = scratch / "reinstall" / "etc-systemd" / "display-manager.service"
        proc, state = run(scratch / "reinstall",
                          alias=alias, alias_target="lumen-dm.service")
        assert proc.returncode == 0, proc.stderr
        assert_enabled(state, (state / "log").read_text())

        # Packaging tree: nothing is executed on the build host.
        proc, state = run(scratch / "pkg", destdir=scratch / "pkg" / "destdir")
        assert proc.returncode == 0, proc.stderr
        assert not (state / "log").exists(), "provisioning ran inside a DESTDIR install"
        assert "packaging install" in proc.stdout

        # No booted systemd: loud manual steps, no commands issued.
        proc, state = run(scratch / "nosystemd", running=False)
        assert proc.returncode == 0, proc.stderr
        assert not (state / "log").exists(), "provisioning ran without a system manager"
        assert "finish by hand" in proc.stderr


if __name__ == "__main__":
    source_dir, build_dir, cmake_path = map(Path, sys.argv[1:])
    check(source_dir, build_dir, str(cmake_path), "/usr")
    check(source_dir, build_dir, str(cmake_path), "/opt/lumen")
    check_canonical_sources(source_dir)
    check_provision(source_dir, str(cmake_path))
