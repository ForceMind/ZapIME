#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Current-user TSF experiment; never runs on local/self-hosted machines."""
import os
from pathlib import Path
import subprocess
import sys
import ctypes
import tempfile
import time
import uuid


def print_trace():
    trace = Path(tempfile.gettempdir()) / f"zapime-ui-{os.environ['GITHUB_RUN_ID']}.log"
    if trace.is_file():
        with trace.open("r", encoding="utf-8") as stream:
            print(stream.read(4096), flush=True)


def fluent_pages(directory):
    from ctypes import wintypes
    ui = ctypes.WinDLL("user32")
    ui.FindWindowW.restype = wintypes.HWND
    ui.GetDlgItem.restype = wintypes.HWND
    manager = "ZapIME.LibraryManager"
    if ui.FindWindowW(manager, None):
        raise SystemExit("Unexpected existing manager")
    image = directory / ("ZapIMEHost-" + (directory / "current.txt").read_text().splitlines()[0] + ".exe")
    proc = subprocess.Popen([str(image), "--settings"], cwd=directory,
                            env={**os.environ, "ZAPIME_TEST_LIBRARY_ID": uuid.uuid4().hex})
    window = None
    try:
        for page in (301, 302, 303, 304, 306, 305, 101, 308, 102, 307):
            if window:
                target = ui.GetDlgItem(window, page)
                if not target or not ui.PostMessageW(window, 0x111, page, wintypes.HWND(target)):
                    raise SystemExit("Navigation target not available")
            end = time.monotonic() + 8
            while time.monotonic() < end:
                if proc.poll() is not None:
                    raise SystemExit(f"Manager exited before layout {page} code={proc.returncode:#x}")
                found = ui.FindWindowW(manager, None)
                if found:
                    owner = wintypes.DWORD()
                    ui.GetWindowThreadProcessId(wintypes.HWND(found), ctypes.byref(owner))
                    if owner.value != proc.pid or (window and found != window.value):
                        raise SystemExit("Unexpected manager owner")
                    window = wintypes.HWND(found)
                    if (ui.GetPropW(window, "ZapIME.FluentReady") == page
                            and ui.IsWindowVisible(window) and ui.IsWindowEnabled(wintypes.HWND(ui.GetDlgItem(window, 307)))):
                        break
                time.sleep(0.05)
            else:
                raise SystemExit(f"Manager layout timed out {page}")
            print(f"PASS WinUI layout {page}", flush=True)
    finally:
        if window and proc.poll() is None:
            ui.PostMessageW(window, 0x10, 0, 0)
        try:
            proc.wait(timeout=5)
        finally:
            print_trace()
    if proc.returncode:
        raise SystemExit(f"Manager shutdown failed {proc.returncode:#x}")


def main():
    if not (os.name == "nt" and os.environ.get("GITHUB_ACTIONS") == "true"
            and os.environ.get("RUNNER_ENVIRONMENT") == "github-hosted"
            and os.environ.get("GITHUB_RUN_ID", "").isdigit()
            and os.environ.get("GITHUB_RUN_ATTEMPT", "").isdigit()):
        raise SystemExit("Dedicated GitHub-hosted Windows runner required; no profile changes made")
    directory = Path(__file__).resolve().parents[1] / "target/windows-native/Release"
    executable = directory / "ZapIMEWindowsProfileProbe.exe"
    refused = subprocess.run([str(executable)], cwd=directory,
                             env={**os.environ, "RUNNER_ENVIRONMENT": "self-hosted"},
                             capture_output=True, text=True, timeout=15)
    (directory / "profile-probe-guard.log").write_text(refused.stdout + refused.stderr, encoding="utf-8")
    if refused.returncode != 1 or "dedicated_github_hosted_runner_required" not in refused.stderr:
        raise SystemExit("Executable did not reject the self-hosted environment before registry access")
    print("PASS actual executable refusal in self-hosted environment before registry access", flush=True)
    fixture = Path(__file__).resolve().parent / "windows_profile_language_fixture.ps1"
    powershell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    fixture_command = [str(powershell), "-NoLogo", "-NoProfile", "-NonInteractive", "-File", str(fixture)]
    language_refused = subprocess.run(fixture_command, cwd=directory,
                                     env={**os.environ, "RUNNER_ENVIRONMENT": "self-hosted"},
                                     capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=15)
    (directory / "profile-language-guard.log").write_text(language_refused.stdout + language_refused.stderr, encoding="utf-8")
    if language_refused.returncode != 1 or "dedicated_github_hosted_runner_required_language_fixture" not in language_refused.stderr:
        raise SystemExit("Language fixture did not reject self-hosted before current-user settings access")
    print("PASS actual language-fixture refusal in self-hosted environment before language settings access", flush=True)
    # The installed login entry now also launches a long-lived process. Do not
    # wait for inherited stdout/stderr pipes after the fixture itself exits.
    # Preserve the partial log on timeout, including the last completed gate.
    log = directory / "profile-probe.log"
    sys.stdout.reconfigure(encoding="utf-8")
    try:
        with log.open("wb") as stream:
            result = subprocess.run(fixture_command, cwd=directory, stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=330)
    except subprocess.TimeoutExpired:
        raise SystemExit("TSF language/profile fixture timed out; cleanup and language restoration are NOT verified")
    finally:
        output = log.read_text(encoding="utf-8", errors="replace")
        print(output, end="", flush=True)
        print_trace()
    lines = set(output.splitlines())
    if (result.returncode != 0 or "profile_probe cleanup=PASS" not in lines
            or "profile_probe editor_cleanup=PASS" not in lines
            or "PASS independent RichEdit TSF composition, candidate 1 and committed text after blur" not in lines
            or "PASS Chrome TSF candidate continuity, commit and exit" not in lines
            or "PASS Edge TSF candidate continuity, commit and exit" not in lines
            or "PASS held Shift UI and unchanged Chinese mode" not in lines
            or "PASS left and right bare Shift switch English and Chinese" not in lines
            or "PASS mixed preedit, Shift+Space and shifted punctuation" not in lines
            or "PASS W1 Chinese and English marks, decimal, operators and punctuation toggle" not in lines
            or "PASS W1 symbol paging, keypad and keyboard candidate navigation" not in lines
            or "PASS W2 move, delete, edit and preserve the trailing syllable" not in lines
            or "PASS W2 RichEdit click inside preedit and correct middle syllable" not in lines
            or "PASS W2 W3 sentence selection and continuation or cancellation in RichEdit" not in lines
            or "PASS W4 exact personal candidate, confirmed learning and private exclusion" not in lines
            or "PASS W13.2 RichEdit private exclusion, selected span, moved target, append once and caret insert" not in lines
            or "PASS W13.2 Chrome selected span, exact request and single append with caret" not in lines
            or "PASS W13.2 Chrome rich Ctrl+A, exact selection, one append and terminal caret" not in lines
            or "PASS W4 candidate right click, Escape, pin and undo" not in lines
            or "PASS W5 independent Chinese search, single paste, stale record and caret change" not in lines
            or "PASS W5 explicit clipboard save in hosted fixture" not in lines
            or "PASS W6 manager general, fuzzy, appearance, conflict and page reset" not in lines
            or "PASS W6 privacy management, active version and stale settings recovery" not in lines
            or "PASS W6 live vertical paging, DPI, remapping and pending learning opt-out" not in lines
            or "PASS hosted clipboard opt-in, no backfill, local capture, no echo and opt-out" not in lines
            or "PASS W4 W5 manager add word, pin, favorite and clear temporary only" not in lines
            or "PASS Escape, Enter raw, Backspace and Caps Lock passthrough" not in lines
            or "PASS Shift+Left, Ctrl+A and no selection overwrite" not in lines
            or "PASS candidate DPI 144, edge placement, narrow pages and palettes" not in lines
            or "PASS candidate mode hints, immediate dismissal and timeout" not in lines
            or "PASS continuous candidate updates without hiding, including backspace and explicit dismissal" not in lines
            or "PASS candidate expand and collapse, extra row selection and first row digits" not in lines
            or "PASS same editor and TSF image, service replacement and invalid release fallback" not in lines
            or "PASS active protocol-4 legacy shortcut, same editor, new host preview and single TSF insert, global rebind" not in lines
            or "PASS W11 W12 confirmed RichEdit commit, recovery and aggregate isolation" not in lines
            or "PASS W7 deferred switch and verified persistent rollback" not in lines
            or "PASS W7 update and version management status=19" not in lines
            or "PASS W7 install, signed updates, cancellation, retention and explicit removal" not in lines
            or "PASS W8/S7 synthetic account state views, scoped consent, server switching and versioned conflict choices" not in lines
            or "PASS S7 native server address page and disabled login before detection" not in lines
            or "PASS W8 native short phrase add and database readback" not in lines
            or "PASS candidate keyboard and mouse pages, stale clicks, selection and blur" not in lines
            or "PASS global shortcut without TIP or recording, full preview, stale caret, direct insert, unchanged clipboard" not in lines
            or "PASS independent clipboard: login, duplicate launch, no backfill, capture without UI or TIP, opt-out exit" not in lines
            or "PASS temporary Chinese user-language fixture restored and verified" not in output):
        raise SystemExit("TSF profile registration/activation/cleanup failed; inspect raw profile-probe.log")
    # The journal and layout probes create isolated roots. Neither owns their
    # common parent, whose absence is required for the clean TSF installation.
    subprocess.run([str(directory / "ZapIMEJournalTests.exe")], cwd=directory,
                   check=True, timeout=30)
    fluent_pages(directory)
    # Model tests create their own isolated user directories, only after the
    # clean installation gate has finished and removed its registration.
    subprocess.run(["dotnet", str(directory.parents[1] / "windows-model-tests/bin/ModelTests/release/ModelTests.dll")],
                   check=True, timeout=40)
    subprocess.run(["pwsh", "-NoProfile", "-File", str(Path(__file__).with_name("windows_model_smoke.ps1"))],
                   check=True, timeout=65)
    print("PASS disposable-runner profile guard, process activation, RichEdit typing and cleanup")


if __name__ == "__main__":
    main()
