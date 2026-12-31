#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""In-place update on the ephemeral CI emulator, before the clean input gates."""
from pathlib import Path
import subprocess
import sys
import time
from android_ci_device import dedicated_ci, diagnostic_args, system_keyboard
from android_offline_uid import offline_product

adb = [sys.argv[1], "-s", sys.argv[2]]
if not dedicated_ci(adb):
    raise SystemExit("CI emulator only")
package = "org.zapime.android"
ime = package + "/.ZapInputMethodService"
output = Path("target/upgrade-evidence")
output.mkdir(parents=True, exist_ok=True)


def run(*args):
    return subprocess.check_output(adb + list(args), text=True, timeout=120).strip()


def probe(mode):
    result = run("shell", "am", "instrument", "-w", *diagnostic_args(adb),
                 "-e", "a0_mode", mode, package + ".test/.SmokeInstrumentation")
    print(result, flush=True)
    if "PASS A0 " + mode not in result:
        raise SystemExit("A0 failed: " + mode)


def select(method):
    run("shell", "ime", "enable", method)
    run("shell", "ime", "set", method)
    for _ in range(40):
        if run("shell", "settings", "get", "secure", "default_input_method") == method:
            return
        time.sleep(.25)
    raise SystemExit("System IME selection did not settle")


with offline_product(adb, output):
    system, _ = system_keyboard(adb)
    if "versionCode=2 " not in run("shell", "dumpsys", "package", package):
        raise SystemExit("Unexpected previous package")
    run("install", "-r", "target/android-tests/ZapIME-tests.apk")
    run("shell", "settings", "put", "secure", "show_ime_with_hard_keyboard", "1")
    try:
        select(ime)
        probe("previous")
        select(system)
        run("install", "-r", "target/android-x86_64/ZapIME-0.1.0-dev-x86_64.apk")
        if "versionCode=3 " not in run("shell", "dumpsys", "package", package):
            raise SystemExit("Missing new version")
        if ime not in run("shell", "ime", "list", "-s").splitlines():
            raise SystemExit("Lost IME enablement during upgrade")
        run("shell", "ime", "disable", ime)
        probe("disabled")
        run("shell", "ime", "enable", ime)
        probe("enabled")
        select(ime)
        probe("selected")
    finally:
        select(system)
        run("pull", "/sdcard/Android/data/org.zapime.android.test/files/.", str(output))
    print("PASS A0 upgrade 2 -> 3 with enabled keyboard, retained layout and home trial")
