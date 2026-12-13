#!/usr/bin/env bash
# Build the VST3 bundle for Android ARM64 (aarch64-android):
#
#   IndigenousOrchestra_OBCT.vst3/
#     Contents/
#       aarch64-android/
#         IndigenousOrchestra_OBCT.so      <- ELF64, AArch64, Android (bionic)
#
# Needs:  Android NDK (r26+ recommended), CMake >= 3.20, and a checkout of the VST3 SDK:
#   git clone --recursive https://github.com/steinbergmedia/vst3sdk.git
#
#   export ANDROID_NDK_HOME=/path/to/android-ndk
#   export VST3_SDK_ROOT=/path/to/vst3sdk
#   ./build_android.sh
set -euo pipefail
cd "$(dirname "$0")"

NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${ANDROID_NDK:-}}}"
[ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] || { echo "error: set ANDROID_NDK_HOME to your NDK directory" >&2; exit 1; }
[ -f "${VST3_SDK_ROOT:-/nonexistent}/pluginterfaces/base/funknown.h" ] || { echo "error: set VST3_SDK_ROOT to a vst3sdk checkout (git clone --recursive https://github.com/steinbergmedia/vst3sdk.git)" >&2; exit 1; }

API="${ANDROID_API:-26}"
BUILD="${BUILD_DIR:-build-android-arm64}"
NAME="${OBCT_BUNDLE_NAME:-IndigenousOrchestra_OBCT}"

cmake -S . -B "$BUILD" \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM="android-$API" \
  -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release \
  -DVST3_SDK_ROOT="$VST3_SDK_ROOT" \
  -DOBCT_BUNDLE_NAME="$NAME"
cmake --build "$BUILD" --parallel

SO="$BUILD/$NAME.vst3/Contents/aarch64-android/$NAME.so"
[ -f "$SO" ] || { echo "error: expected output not found: $SO" >&2; exit 1; }

# ---- verify what we actually produced --------------------------------------------------
BIN="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)"
READELF="$BIN/llvm-readelf"; NM="$BIN/llvm-nm"
HDR="$("$READELF" -h "$SO")"
echo "$HDR" | grep -E "Class|Machine|Type"
grep -q "ELF64"   <<<"$HDR" || { echo "FAIL: not ELF64" >&2; exit 1; }
grep -q "AArch64" <<<"$HDR" || { echo "FAIL: not AArch64" >&2; exit 1; }
grep -q "DYN"     <<<"$HDR" || { echo "FAIL: not a shared object" >&2; exit 1; }
SYMS="$("$NM" -D --defined-only "$SO")"
for s in GetPluginFactory ModuleEntry ModuleExit; do
  grep -qE " T $s\$" <<<"$SYMS" || { echo "FAIL: exported symbol $s missing" >&2; exit 1; }
done
echo "exports: GetPluginFactory, ModuleEntry, ModuleExit  OK"
# Android 15+ devices may use 16 KB pages: every LOAD segment must be aligned to >= 0x4000
ALIGN_OK=1
while read -r a; do [ $((a)) -ge 16384 ] || ALIGN_OK=0; done < <("$READELF" -lW "$SO" | awk '$1=="LOAD" {print $NF}')
[ "$ALIGN_OK" = 1 ] && echo "LOAD alignment >= 16 KB  OK" || echo "WARN: a LOAD segment is aligned below 16 KB"
echo
echo "built: $BUILD/$NAME.vst3"
find "$BUILD/$NAME.vst3" -type f | sed 's/^/  /'
