#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
build=target/android-sync-http-tests
mkdir -p "$build/classes"
fixture="$build/fixture-$$.p12"
trap 'rm -f "$fixture"' EXIT
keytool -genkeypair -alias fixture -keyalg RSA -keysize 2048 -validity 2 -dname 'CN=localhost' -ext 'SAN=dns:localhost' -storetype PKCS12 -keystore "$fixture" -storepass changeit -keypass changeit -noprompt >/dev/null 2>&1
"${JAVAC:-javac}" -source 8 -target 8 -encoding UTF-8 -d "$build/classes" \
  platforms/android/java/org/zapime/android/{AccountFormRules,AccountLoginProtocol,SyncHttp,SyncWorker}.java \
  platforms/android/tests/jvm/{AccountFormRulesSmoke,AccountLoginProtocolSmoke,SyncHttpSmoke,SyncKeyHttpSmoke,SyncTransferHttpSmoke,SyncWorkerSmoke}.java
"${JAVA:-java}" -cp "$build/classes" org.zapime.android.AccountFormRulesSmoke
"${JAVA:-java}" -cp "$build/classes" org.zapime.android.AccountLoginProtocolSmoke
# Desktop OpenJDK strips Origin by default. Allow the Android request header
# only in this loopback fixture. The server still requires the exact origin.
"${JAVA:-java}" -Dsun.net.http.allowRestrictedHeaders=true --add-modules jdk.httpserver -cp "$build/classes" org.zapime.android.SyncHttpSmoke "$fixture" "$build/report.json"
"${JAVA:-java}" -cp "$build/classes" org.zapime.android.SyncWorkerSmoke

"${JAVA:-java}" --add-modules jdk.httpserver -cp "$build/classes" org.zapime.android.SyncKeyHttpSmoke "$fixture" "$build/key-descriptor-report.json"

"${JAVA:-java}" --add-modules jdk.httpserver -cp "$build/classes" org.zapime.android.SyncTransferHttpSmoke "$fixture" "$build/transfer-report.json"
