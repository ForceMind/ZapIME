#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""In-place update on the ephemeral CI emulator, before the clean input gates."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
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
files = "/sdcard/Android/data/org.zapime.android.test/files/"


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


def checkpoint(job, name):
    # Leave the same Activity and instrumentation alive while the host changes
    # settings. Only this test APK produces the two synthetic screenshots.
    for _ in range(160):
        if job.done():
            job.result()
            raise SystemExit("Setup probe finished before " + name)
        if run("shell", "if test -s " + files + name + "; then echo ready; fi") == "ready":
            return
        time.sleep(.2)
    raise SystemExit("Missing setup checkpoint " + name)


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
        run("install", "-r", "target/android-personal/x86_64.apk")
        if "versionCode=5 " not in run("shell", "dumpsys", "package", package):
            raise SystemExit("Missing new version")
        if ime not in run("shell", "ime", "list", "-s").splitlines():
            raise SystemExit("Lost IME enablement during upgrade")
        run("shell", "ime", "disable", ime)
        with ThreadPoolExecutor(max_workers=1) as worker:
            job = worker.submit(probe, "setup")
            checkpoint(job, "upgrade-disabled.png")
            run("shell", "ime", "enable", ime)
            if ime not in run("shell", "ime", "list", "-s").splitlines():
                raise SystemExit("IME was not enabled by the system")
            checkpoint(job, "upgrade-enabled.png")
            select(ime)
            job.result()
        if "android.permission.RECORD_AUDIO: granted=true" in run("shell", "dumpsys", "package", package):
            raise SystemExit("Microphone granted during automatic model preparation")
    finally:
        select(system)
        run("pull", files + ".", str(output))
    print("PASS A0 upgrade 2 -> 5 with enabled keyboard, retained layout and home trial")
