#!/usr/bin/env bash
# Build a local Android APK. No Gradle project or Internet permission.
set -euo pipefail
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to the extracted NDK}"
: "${ANDROID_BUILD_TOOLS:?Set ANDROID_BUILD_TOOLS to the SDK build-tools directory}"
: "${ANDROID_JAR:?Set ANDROID_JAR to the platform android.jar}"
: "${WGPU_ANDROID_ROOT:?Set WGPU_ANDROID_ROOT to the wgpu-native matching Android release}"
if [[ $# != 2 ]]; then echo "Usage: $0 CLIP_DIRECTORY OUTPUT_DIRECTORY" >&2; exit 2; fi
src=$(cd "$(dirname "$0")/.." && pwd)
assets=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)
temp=$(mktemp -d "$out/staging.XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
height=${CANIS_ANDROID_RENDER_HEIGHT:-720}
case "$height" in
    360|450|540|720) ;;
    *) echo "Expected render height 360, 450, 540 or 720" >&2; exit 2 ;;
esac
abi=${ANDROID_ABI:-x86_64}
case "$abi" in
    arm64-v8a) triple=aarch64-linux-android ;;
    x86_64) triple=x86_64-linux-android ;;
    *) echo "Unsupported Android ABI $abi" >&2; exit 2 ;;
esac
mkdir -p "$temp/assets" "$temp/lib/$abi"
compiler="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin/${triple}29-clang++"
"$compiler" -DCANIS_ANDROID_RENDER_HEIGHT="$height" -std=c++17 -O3 -static-libstdc++ -shared -fPIC -I"$WGPU_ANDROID_ROOT/include" \
    "$src/Renderer.cpp" "$src/android/Activity.cpp" -L"$WGPU_ANDROID_ROOT/lib" -lwgpu_native \
    -landroid -llog -Wl,-z,max-page-size=16384 -o "$temp/lib/$abi/libswitchyard.so"
cp "$WGPU_ANDROID_ROOT/lib/libwgpu_native.so" "$temp/lib/$abi/"
cp "$assets"/{scene,combat,sprites}.bin "$src/Blockout.wgsl" "$temp/assets/"
if [[ ${CANIS_WEBGPU_POST_STUDY:-0} == 1 ]]; then
    cp "$src/PostProcess.wgsl" "$temp/assets/"
fi
"$ANDROID_BUILD_TOOLS/aapt2" link --manifest "$src/android/AndroidManifest.xml" \
    -I "$ANDROID_JAR" -o "$temp/base.apk"
(cd "$temp" && zip -q -1 base.apk lib/$abi/*.so assets/*)
"$ANDROID_BUILD_TOOLS/zipalign" -f 4 "$temp/base.apk" "$temp/aligned.apk"
# Disposable local test certificate. Never use this key for distribution.
if [[ ! -e "$out/test.jks" ]]; then
    keytool -genkeypair -keystore "$out/test.jks" -alias probe -keyalg RSA -keysize 2048 \
        -validity 30 -dname 'CN=Canis local renderer test' -storepass android -keypass android
fi
"$ANDROID_BUILD_TOOLS/apksigner" sign --ks "$out/test.jks" --ks-pass pass:android \
    --out "$out/switchyard.apk" "$temp/aligned.apk"
"$ANDROID_BUILD_TOOLS/apksigner" verify "$out/switchyard.apk"
echo "Verified $out/switchyard.apk"
