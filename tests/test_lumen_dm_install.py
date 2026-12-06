"""Verify display-manager packaging and install-time provisioning without touching the host.

Two shapes are proven:
- packaging (DESTDIR): files land under the staging tree and nothing is provisioned;
- a real /usr install: the provision script creates the greeter account, registers the
  unit as display-manager and fixes the default target — against fake systemctl /
  systemd-sysusers binaries and fixture probe paths, never the host's.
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
        "LUMEN_SYSTEMD_SYSTEM_UNIT_DIR_USR": "/usr/lib/systemd/system",
        "LUMEN_SYSTEMD_SYSUSERS_DIR_USR": "/usr/lib/sysusers.d",
    }
    script.write_text(
        "".join(f"set({key} [==[{value}]==])\n" for key, value in lines.items())
        + f"include([==[{source / 'cmake/LumenInstallSession.cmake'}]==])\n"
    )
    subprocess.run([cmake, "-P", str(script)], env=env, check=True)


def check(source, build, cmake, prefix):
    with tempfile.TemporaryDirectory(prefix="lumen-dm-install-") as scratch:
        destdir = Path(scratch)
        install_script(source, build, cmake, destdir, prefix)
        sysconf = "/etc" if prefix == "/usr" else f"{prefix}/etc"
        config = f"{sysconf}/lumen-dm"
        system_unit = destdir / f"{prefix[1:]}/lib/systemd/system/lumen-dm.service"
        sysusers = destdir / f"{prefix[1:]}/lib/sysusers.d/lumen-dm.conf"
        etc = destdir / config[1:]

        unit = configparser.ConfigParser(interpolation=None)
        assert unit.read(system_unit)
        assert unit["Install"]["Alias"] == "display-manager.service"
        assert unit["Unit"]["Conflicts"] == "getty@tty1.service"
        assert unit["Unit"]["StartLimitBurst"] == "5"
        assert unit["Service"]["UMask"] == "0077"
        assert unit["Service"]["ExecStart"] == f"greetd --config {config}/greetd.toml"
        assert not list(destdir.rglob("display-manager.service")), "install enabled the manager"
        assert sysusers.read_text().splitlines()[-1].startswith("u lumen-dm ")

        # The ADR-014 opt-in drop-in: shipped with the empty ExecStart= reset and the
        # prefix-correct absolute path — the two things a hand-rolled version forgets.
        optin = (destdir / f"{prefix[1:]}/share/lumen/examples"
                 / "lumen-shell-optin.conf").read_text().splitlines()
        assert optin[-2:] == ["ExecStart=", f"ExecStart={prefix}/bin/lumen-shell --no-panel"]

        greetd = tomllib.loads((etc / "greetd.toml").read_text())
        assert greetd["terminal"] == {"vt": 1, "switch": True}
        assert greetd["general"]["source_profile"] is False
        assert "initial_session" not in greetd, "install must not configure autologin"
        assert greetd["default_session"]["user"] == "lumen-dm"
        assert greetd["default_session"]["command"] == (
            f"{prefix}/libexec/lumen-dm {prefix}/bin/lumen-session"
        )
        assert not (etc / "weston.ini").exists()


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
                  alias=None, alias_target="gdm.service", default="multi-user.target"):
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

        # A fresh console-login machine: everything provisioned, default switched.
        proc, state = run(scratch / "fresh")
        assert proc.returncode == 0, proc.stderr
        log = (state / "log").read_text()
        assert_enabled(state, log)
        assert "systemctl set-default graphical.target" in log
        assert (state / "default").read_text().strip() == "graphical.target"
        assert "WARNING" not in proc.stderr
        assert "greeter takes VT1" in proc.stdout

        # Already graphical: enable, but the default target is left alone.
        proc, state = run(scratch / "graphical", default="graphical.target")
        assert proc.returncode == 0, proc.stderr
        log = (state / "log").read_text()
        assert "systemctl set-default" not in log
        assert_enabled(state, log)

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
    check_provision(source_dir, str(cmake_path))
