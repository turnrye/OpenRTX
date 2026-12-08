#!/bin/sh
#
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Package the Android build of the emulator into a debug-signed APK, using
# only the Android SDK build tools (no Gradle).
#
#     scripts/android_package.sh <build dir> <SDL2 source dir> <SDL2 prefix>
#
# ANDROID_HOME must point at an SDK with build tools and a platform, and
# ANDROID_NDK_HOME at the NDK the library was built with.

set -e

BUILD="$1"
SDL_SRC="$2"
SDL_PREFIX="$3"

if [ -z "$SDL_PREFIX" ] || [ -z "$ANDROID_HOME" ] || [ -z "$ANDROID_NDK_HOME" ]; then
    echo "Error: missing arguments, ANDROID_HOME or ANDROID_NDK_HOME"
    exit 1
fi

TOOLS=$(ls -d "$ANDROID_HOME"/build-tools/* | sort -V | tail -1)
JAR=$(ls -d "$ANDROID_HOME"/platforms/*/android.jar | sort -V | tail -1)
LIBCXX="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
JAVA_SRC="$(dirname "$0")/../platform/targets/linux/android"
OUT="$BUILD/apk"

rm -rf "$OUT"
mkdir -p "$OUT/classes" "$OUT/dex" "$OUT/pkg/lib/arm64-v8a"

cat > "$OUT/AndroidManifest.xml" << 'EOF'
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openrtx.emulator"
    android:versionCode="1"
    android:versionName="spike">
    <uses-sdk android:minSdkVersion="26" android:targetSdkVersion="34" />
    <uses-feature android:glEsVersion="0x00020000" />
    <uses-feature android:name="android.hardware.location.gps"
        android:required="false" />
    <uses-permission android:name="android.permission.ACCESS_FINE_LOCATION" />
    <uses-permission android:name="android.permission.ACCESS_COARSE_LOCATION" />
    <!-- M17 reflector link and its microphone -->
    <uses-permission android:name="android.permission.INTERNET" />
    <uses-permission android:name="android.permission.RECORD_AUDIO" />
    <application android:label="OpenRTX"
        android:icon="@mipmap/ic_launcher"
        android:hasCode="true"
        android:extractNativeLibs="true"
        android:theme="@style/OpenRTX">
        <activity android:name="org.openrtx.emulator.OpenRTXActivity"
            android:launchMode="singleInstance"
            android:configChanges="orientation|screenSize|keyboard|keyboardHidden"
            android:exported="true">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
EOF

"$TOOLS/aapt2" compile --dir "$JAVA_SRC/res" -o "$OUT/res.zip"
"$TOOLS/aapt2" link -o "$OUT/base.apk" --manifest "$OUT/AndroidManifest.xml" \
    -I "$JAR" "$OUT/res.zip"

javac -nowarn --release 8 -cp "$JAR" -d "$OUT/classes" \
    "$SDL_SRC"/android-project/app/src/main/java/org/libsdl/app/*.java \
    "$JAVA_SRC"/org/openrtx/emulator/*.java

find "$OUT/classes" -name '*.class' > "$OUT/classes.txt"
"$TOOLS/d8" --lib "$JAR" --min-api 26 --output "$OUT/dex" @"$OUT/classes.txt"

cp "$BUILD/libmain.so" "$SDL_PREFIX/lib/libSDL2.so" "$LIBCXX" \
    "$OUT/pkg/lib/arm64-v8a/"
cp "$OUT/dex/classes.dex" "$OUT/pkg/"
cp "$OUT/base.apk" "$OUT/unaligned.apk"
(cd "$OUT/pkg" && zip -q -r ../unaligned.apk classes.dex lib)

"$TOOLS/zipalign" -f -P 16 4 "$OUT/unaligned.apk" "$OUT/aligned.apk"

# The Android debug keystore, shared with the other SDK tools, so that a
# rebuilt APK installs over the previous one.
KEYSTORE="$HOME/.android/debug.keystore"
if [ ! -f "$KEYSTORE" ]; then
    mkdir -p "$HOME/.android"
    keytool -genkeypair -keystore "$KEYSTORE" -storepass android \
        -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 \
        -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
fi

"$TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android \
    --out "$BUILD/openrtx_android.apk" "$OUT/aligned.apk"
"$TOOLS/apksigner" verify --verbose "$BUILD/openrtx_android.apk" | head -6
ls -la "$BUILD/openrtx_android.apk"
