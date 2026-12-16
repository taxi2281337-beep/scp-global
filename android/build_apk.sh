#!/usr/bin/env bash
set -euo pipefail

ANDROID_SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [ -z "$ANDROID_SDK" ]; then
  echo "ERROR: ANDROID_HOME / ANDROID_SDK_ROOT is not set."
  exit 1
fi

FIREBASE_HOST="${FIREBASE_HOST:-}"
FIREBASE_ROOT="${FIREBASE_ROOT:-/scp_global}"
FIREBASE_WEB_API_KEY="${FIREBASE_WEB_API_KEY:-}"
VERSION_NAME="${VERSION_NAME:-5.5.0}"
VERSION_CODE="${VERSION_CODE:-55}"

if [ -z "$FIREBASE_HOST" ] || [ -z "$FIREBASE_WEB_API_KEY" ]; then
  echo "ERROR: Set FIREBASE_HOST and FIREBASE_WEB_API_KEY environment variables."
  exit 1
fi

BUILD_TOOLS=$(ls -d "$ANDROID_SDK"/build-tools/* | sort -V | tail -n 1)
PLATFORM=$(ls -d "$ANDROID_SDK"/platforms/android-* | sort -V | tail -n 1)
ANDROID_JAR="$PLATFORM/android.jar"

echo "Using build-tools: $BUILD_TOOLS"
echo "Using platform:    $PLATFORM"

rm -rf build
mkdir -p build/res_flat build/gen/com/scpglobal/overlay build/classes build/dex

cat > build/gen/com/scpglobal/overlay/BuildConfig.java <<EOF
package com.scpglobal.overlay;

public final class BuildConfig {
    private BuildConfig() {}
    public static final String FIREBASE_HOST = "${FIREBASE_HOST}";
    public static final String FIREBASE_ROOT = "${FIREBASE_ROOT}";
    public static final String WEB_API_KEY   = "${FIREBASE_WEB_API_KEY}";
    public static final String VERSION_NAME  = "${VERSION_NAME}";
}
EOF

echo "[1/6] Compiling resources (aapt2 compile)..."
"$BUILD_TOOLS/aapt2" compile --dir app/src/main/res -o build/res_flat/res.zip

echo "[2/6] Linking resources & generating R.java (aapt2 link)..."
"$BUILD_TOOLS/aapt2" link \
  -I "$ANDROID_JAR" \
  --manifest app/src/main/AndroidManifest.xml \
  --min-sdk-version 24 \
  --target-sdk-version 34 \
  --version-code "$VERSION_CODE" \
  --version-name "$VERSION_NAME" \
  --java build/gen \
  --auto-add-overlay \
  -o build/app-unaligned.apk \
  build/res_flat/res.zip

echo "[3/6] Compiling Java sources (javac)..."
find app/src/main/java build/gen -name "*.java" > build/sources.txt
javac -source 1.8 -target 1.8 -encoding UTF-8 -bootclasspath "$ANDROID_JAR" -d build/classes @build/sources.txt

echo "[4/6] Converting bytecode to DEX (d8)..."
mapfile -t CLASS_FILES < <(find build/classes -name "*.class")
"$BUILD_TOOLS/d8" --min-api 24 --lib "$ANDROID_JAR" --output build/dex "${CLASS_FILES[@]}"
(cd build/dex && zip -q -j ../app-unaligned.apk classes.dex)

echo "[5/6] Aligning APK (zipalign)..."
"$BUILD_TOOLS/zipalign" -f -p 4 build/app-unaligned.apk build/app-aligned.apk

echo "[6/6] Signing APK (apksigner)..."
KEYSTORE="${ANDROID_KEYSTORE_PATH:-}"
KEY_ALIAS="${ANDROID_KEY_ALIAS:-}"
KS_PASS="${ANDROID_KEYSTORE_PASS:-}"
KEY_PASS="${ANDROID_KEY_PASS:-$KS_PASS}"

if [ -z "$KEYSTORE" ] || [ ! -f "$KEYSTORE" ]; then
  if [ "${ALLOW_DEV_KEYSTORE:-0}" = "1" ]; then
    echo "WARN: Using ephemeral dev keystore (ALLOW_DEV_KEYSTORE=1). Do not use for production updates!"
    KEYSTORE="build/dev-debug.jks"
    KEY_ALIAS="devkey"
    KS_PASS="devpass123"
    KEY_PASS="devpass123"
    keytool -genkeypair -noprompt \
      -keystore "$KEYSTORE" -alias "$KEY_ALIAS" \
      -keyalg RSA -keysize 2048 -validity 365 \
      -storepass "$KS_PASS" -keypass "$KEY_PASS" \
      -dname "CN=SCPGlobalDev, O=Dev, C=US"
  else
    echo "ERROR: ANDROID_KEYSTORE_PATH missing. Provide a release keystore or set ALLOW_DEV_KEYSTORE=1 for local testing."
    exit 1
  fi
fi

"$BUILD_TOOLS/apksigner" sign \
  --ks "$KEYSTORE" \
  --ks-key-alias "$KEY_ALIAS" \
  --ks-pass "pass:${KS_PASS}" \
  --key-pass "pass:${KEY_PASS}" \
  --out build/SCPGlobal-Android.apk \
  build/app-aligned.apk

"$BUILD_TOOLS/apksigner" verify build/SCPGlobal-Android.apk
ls -lh build/SCPGlobal-Android.apk
echo "SUCCESS: build/SCPGlobal-Android.apk"
