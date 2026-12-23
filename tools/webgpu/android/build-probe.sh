#!/usr/bin/env bash
# Build a local x86_64 emulator APK. No Gradle project or Internet permission.
set -euo pipefail
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to the extracted NDK}"
: "${ANDROID_BUILD_TOOLS:?Set ANDROID_BUILD_TOOLS to the SDK build-tools directory}"
: "${ANDROID_JAR:?Set ANDROID_JAR to the platform android.jar}"
: "${WGPU_ANDROID_ROOT:?Set WGPU_ANDROID_ROOT to the wgpu-native Android x86_64 release}"
if [[ $# != 2 ]]; then echo "Usage: $0 CLIP_DIRECTORY OUTPUT_DIRECTORY" >&2; exit 2; fi
src=$(cd "$(dirname "$0")/.." && pwd)
assets=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
temp=$(mktemp -d "$out/staging.XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
mkdir -p "$temp"/{assets,lib/x86_64}
compiler="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android29-clang++"
"$compiler" -std=c++17 -O3 -static-libstdc++ -shared -fPIC -I"$WGPU_ANDROID_ROOT/include" \
    "$src/Renderer.cpp" "$src/android/Activity.cpp" -L"$WGPU_ANDROID_ROOT/lib" -lwgpu_native \
    -landroid -llog -Wl,-z,max-page-size=16384 -o "$temp/lib/x86_64/libswitchyard.so"
cp "$WGPU_ANDROID_ROOT/lib/libwgpu_native.so" "$temp/lib/x86_64/"
cp "$assets"/{scene,combat,sprites}.bin "$src/Blockout.wgsl" "$temp/assets/"
"$ANDROID_BUILD_TOOLS/aapt2" link --manifest "$src/android/AndroidManifest.xml" \
    -I "$ANDROID_JAR" -o "$temp/base.apk"
(cd "$temp" && zip -q -1 base.apk lib/x86_64/*.so assets/*)
"$ANDROID_BUILD_TOOLS/zipalign" -f 4 "$temp/base.apk" "$temp/aligned.apk"
# Disposable local test certificate. Never use this key for distribution.
if [[ ! -e "$out/test.jks" ]]; then
    keytool -genkeypair -keystore "$out/test.jks" -alias probe -keyalg RSA -keysize 2048 \
        -validity 30 -dname 'CN=Canis local emulator test' -storepass android -keypass android
fi
"$ANDROID_BUILD_TOOLS/apksigner" sign --ks "$out/test.jks" --ks-pass pass:android \
    --out "$out/switchyard.apk" "$temp/aligned.apk"
"$ANDROID_BUILD_TOOLS/apksigner" verify "$out/switchyard.apk"
echo "Verified $out/switchyard.apk"
