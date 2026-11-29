#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin && ${GITHUB_ACTIONS:-} == true && ${RUNNER_ENVIRONMENT:-} == github-hosted &&
   ${GITHUB_RUN_ID:-} =~ ^[0-9]+$ && ${GITHUB_RUN_ATTEMPT:-} =~ ^[0-9]+$ ]] || {
  echo 'Ephemeral GitHub macOS runner required; refuses local user input-source changes' >&2
  exit 78
}
destination="$HOME/Library/Input Methods/ZapIME.app"
[[ ! -e "$destination" ]] || { echo 'Refusing existing ZapIME installation' >&2; exit 78; }
probe=target/macos-test/InputProbe.app
mkdir -p "$probe/Contents/MacOS" "$(dirname "$destination")"
cat > "$probe/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>org.zapime.test.InputProbe</string>
<key>CFBundleExecutable</key><string>InputProbe</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleName</key><string>ZapIME Input Probe</string>
<key>NSPrincipalClass</key><string>NSApplication</string>
</dict></plist>
PLIST
xcrun clang++ -std=c++17 -fobjc-arc platforms/macos/tests/NativeInputSmoke.mm \
  -framework AppKit -framework Carbon -o "$probe/Contents/MacOS/InputProbe"
codesign --force --sign - "$probe"
cp -R target/macos/ZapIME.app "$destination"
cleanup() {
  # Only the input-method process installed by this isolated CI job may be terminated.
  /usr/bin/pkill -f "^$destination/Contents/MacOS/ZapIME$" || true
  rm -rf "$destination"
}
trap cleanup EXIT
"$probe/Contents/MacOS/InputProbe" --register-only "$destination"
if "$probe/Contents/MacOS/InputProbe" --editor "$destination"; then
  exit 0
else
  probe_status=$?
fi

# Only this product's events in the isolated runner are relevant to the failure.
# A missing diagnostic must preserve the editor's result.
python3 - <<'PY' || true
import subprocess

predicate = (
    '(process == "imklaunchagent" OR process == "TextInputMenuAgent" OR '
    'process == "lsd" OR process == "runningboardd" OR process == "ZapIME") AND '
    'eventMessage CONTAINS[c] "org.zapime.inputmethod.ZapIME"'
)
try:
    result = subprocess.run(
        ["/usr/bin/log", "show", "--last", "2m", "--style", "compact", "--info",
         "--predicate", predicate],
        capture_output=True, text=True, errors="replace", timeout=12,
    )
except subprocess.TimeoutExpired:
    print("IMK system trace unavailable: query timed out")
else:
    events = [line for line in result.stdout.splitlines() if "org.zapime.inputmethod.zapime" in line.lower()]
    print(f"IMK system trace status={result.returncode} matchingEvents={len(events)}")
    for line in events[:40]:
        print(line[:300])
PY
exit "$probe_status"
