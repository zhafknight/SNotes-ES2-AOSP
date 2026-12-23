#!/usr/bin/env bash
# One-time setup for SNotes ES2+AOSP.
#
# Installs what the build needs into .deps/ (ignored by git) and makes your own
# signing key in keys/. Nothing outside this folder is changed.
#   - Apktool 3.0.3 (checked against its SHA-256)
#   - Android SDK command-line tools, then build-tools, a platform and the NDK
#     through Google's sdkmanager (you accept Google's licences yourself)
#   - keys/snotes.jks with a random password in keys/keystore.properties
#
# Already have an SDK? Export ANDROID_HOME (and ANDROID_NDK_HOME) first and
# setup reuses it when it has build-tools, a platform and an NDK.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
DEPS=$ROOT/.deps
mkdir -p "$DEPS" "$ROOT/keys"

APKTOOL_VER=3.0.3
APKTOOL_SHA256=dbf930b076c6b9be08d57c449cacefc3bdd6b71ebd59b3066fc0e1f5b14f9423
SDK_PACKAGES=("build-tools;35.0.0" "platforms;android-35" "ndk;27.3.13750724")
REPO_XML=https://dl.google.com/android/repository/repository2-3.xml

say() { printf '\n== %s\n' "$*"; }
die() { printf 'setup: %s\n' "$*" >&2; exit 1; }

say "Checking host tools"
for t in java javac keytool zip unzip curl python3; do
    command -v "$t" >/dev/null || die "please install $t (a JDK 17 or newer provides java, javac and keytool)"
done
jv=$(java -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -1)
[ "${jv:-0}" -ge 17 ] || die "Java 17 or newer is needed (found ${jv:-unknown})"
command -v adb >/dev/null || echo "note: adb not found; you need it only to install on the device"

say "Apktool $APKTOOL_VER"
if [ ! -f "$DEPS/apktool.jar" ]; then
    curl -fL --retry 3 -o "$DEPS/apktool.jar.part" \
        "https://github.com/iBotPeaches/Apktool/releases/download/v$APKTOOL_VER/apktool_$APKTOOL_VER.jar"
    echo "$APKTOOL_SHA256  $DEPS/apktool.jar.part" | sha256sum -c - >/dev/null \
        || { rm -f "$DEPS/apktool.jar.part"; die "Apktool download failed its SHA-256 check"; }
    mv "$DEPS/apktool.jar.part" "$DEPS/apktool.jar"
fi
echo "ok: $DEPS/apktool.jar"

say "Android SDK and NDK"
have_sdk() {
    local s=$1
    ls -d "$s"/build-tools/*/lib/d8.jar >/dev/null 2>&1 &&
    ls -d "$s"/platforms/android-*/android.jar >/dev/null 2>&1 &&
    { [ -n "${ANDROID_NDK_HOME:-}" ] || ls -d "$s"/ndk/*/toolchains >/dev/null 2>&1; }
}
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
if [ -n "$SDK" ] && have_sdk "$SDK"; then
    echo "ok: using your SDK at $SDK"
else
    SDK=$DEPS/android-sdk
    SDKMANAGER=$SDK/cmdline-tools/latest/bin/sdkmanager
    if [ ! -x "$SDKMANAGER" ]; then
        read -r ZIP SHA1 < <(curl -fsSL "$REPO_XML" | python3 -I -c '
import sys, xml.etree.ElementTree as ET
root = ET.fromstring(sys.stdin.read())
for p in root.iter("remotePackage"):
    if p.get("path") != "cmdline-tools;latest":
        continue
    for a in p.iter("archive"):
        os_ = a.findtext("host-os")
        url = a.findtext("complete/url")
        if os_ == "linux" or (url and "linux" in url):
            print(url, a.findtext("complete/checksum")); sys.exit()
sys.exit("cmdline-tools for linux not found")')
        curl -fL --retry 3 -o "$DEPS/cmdline-tools.zip" "https://dl.google.com/android/repository/$ZIP"
        echo "$SHA1  $DEPS/cmdline-tools.zip" | sha1sum -c - >/dev/null || die "SDK tools download failed its checksum"
        rm -rf "$DEPS/cmdline-tools.tmp" && mkdir -p "$DEPS/cmdline-tools.tmp" "$SDK/cmdline-tools"
        unzip -q "$DEPS/cmdline-tools.zip" -d "$DEPS/cmdline-tools.tmp"
        rm -rf "$SDK/cmdline-tools/latest"
        mv "$DEPS/cmdline-tools.tmp/cmdline-tools" "$SDK/cmdline-tools/latest"
        rm -rf "$DEPS/cmdline-tools.tmp" "$DEPS/cmdline-tools.zip"
    fi
    echo "Google's sdkmanager will now show its licences; read them and answer y to continue."
    "$SDKMANAGER" --sdk_root="$SDK" --licenses
    "$SDKMANAGER" --sdk_root="$SDK" "${SDK_PACKAGES[@]}"
    have_sdk "$SDK" || die "SDK packages did not install"
    echo "ok: $SDK"
fi

say "Signing key"
if [ ! -f "$ROOT/keys/snotes.jks" ]; then
    PW=$(python3 -I -c 'import secrets; print(secrets.token_urlsafe(24))')
    ( umask 077; printf 'password=%s\n' "$PW" > "$ROOT/keys/keystore.properties" )
    keytool -genkeypair -keystore "$ROOT/keys/snotes.jks" -storetype PKCS12 -alias snotes \
        -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=SNotes ES2 AOSP local build" \
        -storepass "$PW" -keypass "$PW" >/dev/null
    chmod 600 "$ROOT/keys/snotes.jks"
    echo "made keys/snotes.jks. Back up keys/: a different key means uninstalling Notes (and losing local notes) to update."
else
    echo "ok: keys/snotes.jks already exists"
fi

say "Result"
ANDROID_HOME=$SDK python3 "$ROOT/tools/snotes.py" doctor || true
cat <<EOF

Next: put the Samsung Notes APK (armeabi-v7a build) in orig/, then
  python3 tools/snotes.py all orig/<notes>.apk
  python3 tools/snotes.py install out/notes-<version>-es2.apk
EOF
