#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
sdk=${ANDROID_SDK_ROOT:?Set ANDROID_SDK_ROOT to the Android SDK}
abi=${1:-arm64-v8a}
case "$abi" in
  arm64-v8a) rust_target=aarch64-linux-android; compiler=aarch64-linux-android28-clang ;;
  x86_64) rust_target=x86_64-linux-android; compiler=x86_64-linux-android28-clang ;;
  *) echo 'Supported ABIs: arm64-v8a, x86_64' >&2; exit 1 ;;
esac
ndk="$sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin"
tools="$sdk/build-tools/35.0.0"
android_jar="$sdk/platforms/android-36/android.jar"
[[ -x "$ndk/$compiler" && -x "$tools/aapt2" && -f "$android_jar" ]] || { echo 'Android API 36, build-tools 35 and NDK 28.2.13676358 required' >&2; exit 1; }
python3 scripts/verify_upstream.py
python3 scripts/generate_voicekey_catalog.py --check
python3 scripts/fetch_resources.py
# 构建密钥只用于开发包；正式签名在发布阶段另行配置。
export PATH="$ndk:$PATH"
linker_var="CARGO_TARGET_$(echo "$rust_target" | tr '[:lower:]-' '[:upper:]_')_LINKER"
cc_var="CC_${rust_target//-/_}"
export "$linker_var=$ndk/$compiler" "$cc_var=$ndk/$compiler"
cargo build --locked -p zapime-core --release --target "$rust_target"
build="$root/target/android-$abi"
rm -rf "$build"
mkdir -p "$build"/{classes,dex,assets/dictionary,assets/licenses,lib/"$abi"}
cp target/resources/* "$build/assets/dictionary/"
cp LICENSE "$build/assets/licenses/GPL-3.0.txt"
cp third_party/licenses/* "$build/assets/licenses/"
cp third_party/NOTICE.txt "$build/assets/NOTICE.txt"
mkdir -p "$build/assets/voice-licenses"
cat > "$build/assets/voice-licenses/voicekey-source.txt" <<'EOF'
VoiceKey by J3n5en and contributors
Source: https://github.com/J3n5en/voicekey
Pinned source version: 3ba017826eef7fac405198510b03859eb5b6c8c4
Imported as a separate Git submodule under vendor/voicekey.
Use of the author's code is authorized by the project owner, who
confirmed the author's permission. Separate third-party acoustic model
and proprietary service API rights are not granted by that permission.
No VoiceKey third-party model data is bundled into the APK.
This Android build uses only the optional offline recognizer adapter.
EOF
python3 scripts/collect_rust_notices.py "$rust_target" "$build/assets/rust-licenses"
cp "target/$rust_target/release/libzapime_core.so" "$build/lib/$abi/"
bash scripts/build_android_voice.sh "$abi" "$build"
bash scripts/build_android_candidates.sh "$abi" "$build"
# Optional VoiceKey Rust JNI is a separate dynamic library. No third-party
# model weights, reverse-engineered cloud clients or microphone recording are
# automatically activated by its presence.
# Offline-only adapter directly uses the pinned VoiceKey wtlocal Rust kernels.
# VoiceKey cloud protocol core and Opus dependencies are NOT compiled here.
# Stable NEON alternative to the upstream unstable AArch64 dot-product
# intrinsic, without assuming all ARM64 CPUs have dotprod.
RUSTFLAGS="-C link-arg=-Wl,-z,max-page-size=16384" \
  cargo build --locked --release --manifest-path integrations/voicekey/Cargo.toml --target "$rust_target"
python3 scripts/collect_rust_notices.py "$rust_target" "$build/assets/voicekey-rust-licenses" --manifest-path integrations/voicekey/Cargo.toml --root-package zapime-voicekey-adapter
voicekey_so="$root/integrations/voicekey/target/$rust_target/release/libzapime_voicekey_adapter.so"
[[ -s "$voicekey_so" ]] || { echo "VoiceKey JNI library missing" >&2; exit 1; }
cp "$voicekey_so" "$build/lib/$abi/libzapime_voicekey_adapter.so"
for method in allocate start accept finish cancel close checkModel releaseCache; do
  symbol="Java_org_zapime_android_NativeVoiceKey_$method"
  "$ndk/llvm-nm" -D "$voicekey_so" | grep -Fq "$symbol" || { echo "Missing VoiceKey JNI export: $symbol" >&2; exit 1; }
done
"$ndk/llvm-readelf" -l "$build/lib/$abi/libzapime_voicekey_adapter.so" | \
  awk '/LOAD/{if ($NF != "0x4000" && $NF != "0x10000" ) {print "Unexpected LOAD alignment:",$NF; exit 1}}'
"$tools/aapt2" compile --dir platforms/android/res -o "$build/resources.zip"
login_config_args=()
if [[ -n "${ZAPIME_ANDROID_OIDC_CONFIG:-}" && -n "${ZAPIME_ANDROID_ACCOUNT_CONFIG:-}" ]]; then
  echo 'Specify a single public Android account configuration' >&2
  exit 1
fi
account_config="${ZAPIME_ANDROID_ACCOUNT_CONFIG:-${ZAPIME_ANDROID_OIDC_CONFIG:-}}"
if [[ -n "$account_config" ]]; then
  login_config_args=(--config "$account_config")
fi
python3 scripts/android_account_login_config.py platforms/android/AndroidManifest.xml "$build/AndroidManifest.xml" \
  "$build/generated/org/zapime/android/AccountLoginDeployment.java" "${login_config_args[@]}"
"$tools/aapt2" link -o "$build/base.apk" --manifest "$build/AndroidManifest.xml" -I "$android_jar" -A "$build/assets" "$build/resources.zip" --java "$build/generated"
find platforms/android/java "$build/generated" -name '*.java' > "$build/java-sources.txt"
javac -source 8 -target 8 -encoding UTF-8 -classpath "$android_jar" -d "$build/classes" @"$build/java-sources.txt"
find "$build/classes" -name '*.class' > "$build/classes.txt"
"$tools/d8" --lib "$android_jar" --min-api 28 --output "$build/dex" @"$build/classes.txt"
cp "$build/dex/classes.dex" "$build/classes.dex"
(cd "$build" && zip -q -u base.apk classes.dex lib/"$abi"/*.so)
"$tools/zipalign" -P 16 -f 4 "$build/base.apk" "$build/aligned.apk"
key="$root/target/android-dev.keystore"
if [[ ! -f "$key" ]]; then
  keytool -genkeypair -keystore "$key" -storepass android -keypass android -alias zapime-dev -dname 'CN=ZapIME Development' -keyalg RSA -keysize 2048 -validity 3650 >/dev/null 2>&1
fi
"$tools/apksigner" sign --ks "$key" --ks-pass pass:android --key-pass pass:android --out "$build/ZapIME-0.1.0-dev-$abi.apk" "$build/aligned.apk"
"$tools/apksigner" verify --verbose "$build/ZapIME-0.1.0-dev-$abi.apk"
"$tools/zipalign" -c -P 16 4 "$build/ZapIME-0.1.0-dev-$abi.apk"
python3 scripts/check_apk.py "$build/ZapIME-0.1.0-dev-$abi.apk" "$tools/aapt2"
