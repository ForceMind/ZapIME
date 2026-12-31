#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# A separate development artifact. The normal APK stays model-free.
set -euo pipefail
[[ "$GITHUB_ACTIONS" == true && "$GITHUB_RUN_ID" =~ ^[0-9]+$ ]]
tools="$ANDROID_SDK_ROOT/build-tools/35.0.0"
out=target/android-personal
mkdir -p "$out/assets"
cp target/ZapIME-XASR-model.zip "$out/assets/zapime-xasr.zip"
for abi in arm64-v8a x86_64; do
  base="target/android-$abi"
  cp "$base/base.apk" "$out/$abi-base.apk"
  (cd "$out" && zip -0q "$abi-base.apk" assets/zapime-xasr.zip)
  "$tools/zipalign" -P 16 -f 4 "$out/$abi-base.apk" "$out/$abi-aligned.apk"
  "$tools/apksigner" sign --ks target/android-dev.keystore --ks-pass pass:android --key-pass pass:android \
    --out "$out/$abi.apk" "$out/$abi-aligned.apk"
  "$tools/apksigner" verify "$out/$abi.apk"
  "$tools/zipalign" -c -P 16 4 "$out/$abi.apk"
  python3 scripts/check_personal_apk.py "$base/ZapIME-0.1.0-dev-$abi.apk" "$out/$abi.apk"
  sha256sum "$out/$abi.apk"
done
