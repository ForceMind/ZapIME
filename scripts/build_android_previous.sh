#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Host-only upgrade. Use the prior Java, resources and manifest with the same
# native libraries, dictionaries and notices. Never request a real signing key.
set -euo pipefail
[[ "$GITHUB_ACTIONS" == true && "$GITHUB_RUN_ID" =~ ^[0-9]+$ ]]
old=target/previous-host/platforms/android
out=target/android-previous
current=target/android-x86_64
tools="$ANDROID_SDK_ROOT/build-tools/35.0.0"
jar="$ANDROID_SDK_ROOT/platforms/android-36/android.jar"
mkdir -p "$out"/{classes,dex}
python3 scripts/android_account_login_config.py "$old/AndroidManifest.xml" "$out/AndroidManifest.xml" \
  "$out/generated/org/zapime/android/AccountLoginDeployment.java"
"$tools/aapt2" compile --dir "$old/res" -o "$out/resources.zip"
"$tools/aapt2" link -o "$out/base.apk" --manifest "$out/AndroidManifest.xml" -I "$jar" \
  -A "$current/assets" "$out/resources.zip" --java "$out/generated"
find "$old/java" "$out/generated" -name '*.java' > "$out/sources"
javac -source 8 -target 8 -encoding UTF-8 -classpath "$jar" -d "$out/classes" @"$out/sources"
find "$out/classes" -name '*.class' > "$out/inputs"
"$tools/d8" --lib "$jar" --min-api 28 --output "$out/dex" @"$out/inputs"
(cd "$out/dex" && zip -q ../base.apk classes.dex)
(cd "$current" && zip -q ../android-previous/base.apk lib/x86_64/*.so)
"$tools/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
"$tools/apksigner" sign --ks target/android-dev.keystore --ks-pass pass:android --key-pass pass:android \
  --out "$out/previous.apk" "$out/aligned.apk"
for apk in "$out/previous.apk" "$current/ZapIME-0.1.0-dev-x86_64.apk"; do
  "$tools/apksigner" verify --print-certs "$apk" | grep 'certificate SHA-256 digest:' > "$apk.cert"
done
cmp "$out/previous.apk.cert" "$current/ZapIME-0.1.0-dev-x86_64.apk.cert"
