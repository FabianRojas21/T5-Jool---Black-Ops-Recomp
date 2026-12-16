#!/bin/bash
# tools/t5/build_android.sh - builds the T5Jool 0.9 APK (arm64) on the OpenBLOPS-NX base.
#
# Uses the Android SDK/NDK, SDL2, DXVK, libadrenotools and lsfg-vk prepared by T5Jool 0.8's
# tools/android/setup.sh (in $T5_DEPS, default ~/t5jool-android). Adds, once, in $T5_DEPS/prefix-t5:
#   FFmpeg   WMA and Bink decoders + libswresample (sounds and cinematics)
#   zstd     static (compressed zones)
# Then: the engine twice (libmain.so Campaign/Zombies, libmain_mp.so Multiplayer), the zone converter
# (libt5convert.so, libt5kbzpack.so), every library into build-android/jnilibs, and the APK with Gradle.
#   tools/t5/build_android.sh            -> out/T5Jool-v<ver>-arm64-v8.2.apk
#   T5_ARMV80=1 tools/t5/build_android.sh -> out/T5Jool-v<ver>-arm64.apk, generic ARMv8.0-A (older CPUs:
#                                            Cortex-A53/A57/A72/A73, Snapdragon 835 and earlier, Helio, Exynos 9)
#   tools/t5/build_android.sh both [install] -> both APKs (install puts the v8.2 one on the device)
# Each variant has its own build folders, so building the other one later does not rebuild everything.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
# The release key password, asked once and checked with keytool before anything is built: a wrong one used to
# fail only at the end, in Gradle's packageRelease, after the whole engine build.
ask_key_password() {
    [ -f "$KEYSTORE" ] || return 0
    local tries=0
    while :; do
        if [ -z "${T5_KEYSTORE_PASSWORD:-}" ]; then
            printf "Release key password (%s): " "$KEYSTORE" > /dev/tty
            IFS= read -r -s T5_KEYSTORE_PASSWORD < /dev/tty
            echo > /dev/tty
        fi
        if ! command -v keytool > /dev/null || keytool -list -keystore "$KEYSTORE" -storepass "$T5_KEYSTORE_PASSWORD" > /dev/null 2>&1; then
            export T5_KEYSTORE_PASSWORD
            return 0
        fi
        echo "Wrong password for $KEYSTORE" > /dev/tty
        unset T5_KEYSTORE_PASSWORD
        tries=$((tries + 1))
        [ $tries -lt 3 ] || { echo "Release key password not accepted three times: stopping"; exit 1; }
    done
}
KEYSTORE=${T5_KEYSTORE:-$HOME/.t5jool/t5jool-release.jks}
ask_key_password
if [ "${1:-}" = "both" ]; then
    T5_ARMV80=1 "$0"
    env -u T5_ARMV80 "$0" "${@:2}"
    exit 0
fi
DEPS=${T5_DEPS:-$HOME/t5jool-android}
SDK=${ANDROID_HOME:-$DEPS/sdk}
NDK_VER=27.2.12479018
API=29
NDK=$SDK/ndk/$NDK_VER
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64
CMAKE=$SDK/cmake/3.22.1/bin/cmake
NINJA=$SDK/cmake/3.22.1/bin/ninja
CC=$TC/bin/aarch64-linux-android$API-clang
CXX=$TC/bin/aarch64-linux-android$API-clang++
PREFIX=$DEPS/prefix
EXTRA=$DEPS/prefix-t5
SRC=$DEPS/src
BUILD=$DEPS/build
JOBS=$(nproc)
OUT=$ROOT/build-android
JNI=$OUT/jnilibs/arm64-v8a
VER=$(sed -n 's/^#define T5JOOL_VERSION "\(.*\)"/\1/p' "$ROOT/src/t5jool_version.h")
step() { echo; echo "==== $* ===="; }

for f in "$PREFIX/lib/libSDL2.so" "$PREFIX/lib/libdxvk_d3d9.so" "$CXX"; do
    [ -e "$f" ] || { echo "Missing $f: run T5Jool 0.8's tools/android/setup.sh first"; exit 1; }
done
ANDROID_CMAKE=(-G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake"
               -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
               -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON)
# Android 15+ devices can run with 16 KB memory pages (Android 16 and 17 phones among them): every native
# library has to be linked for them (-z max-page-size=16384), or the app cannot load it there.
PAGE16K="-Wl,-z,max-page-size=16384"
page16k() { # page16k <file.so>: true when every LOAD segment is aligned to 16 KB or more
    local a
    for a in $("$TC/bin/llvm-readelf" -lW "$1" 2>/dev/null | awk '$1=="LOAD"{print $NF}'); do
        [ $((a)) -ge 16384 ] || return 1
    done
    return 0
}
# SDL2 and DXVK come from tools/android/setup.sh: made again there when they were built for 4 KB pages
if ! page16k "$PREFIX/lib/libSDL2.so" || ! page16k "$PREFIX/lib/libdxvk_d3d9.so" \
   || { [ -f "$PREFIX/lib/liblsfg-vk.so" ] && ! page16k "$PREFIX/lib/liblsfg-vk.so"; }; then
    step "SDL2, DXVK and lsfg-vk again, for 16 KB pages"
    bash "$ROOT/tools/android/setup.sh"
fi
# FFmpeg (below) the same
for f in "$EXTRA/lib/libavcodec.so" "$EXTRA/lib/libavutil.so" "$EXTRA/lib/libswresample.so"; do
    [ -f "$f" ] && ! page16k "$f" && rm -f "$EXTRA/lib/libswresample.so"
done

# ------------------------------------------------------------------------------ FFmpeg (WMA + Bink)
step "FFmpeg with the WMA and Bink decoders"
[ -d "$SRC/ffmpeg/.git" ] || git clone --depth 1 --branch n6.1.2 https://github.com/FFmpeg/FFmpeg.git "$SRC/ffmpeg"
if [ ! -f "$EXTRA/lib/libswresample.so" ]; then
    rm -rf "$BUILD/ffmpeg-t5" && mkdir -p "$BUILD/ffmpeg-t5"
    (cd "$BUILD/ffmpeg-t5" && "$SRC/ffmpeg/configure" --prefix="$EXTRA" --target-os=android --arch=aarch64 --cpu=armv8-a \
        --enable-cross-compile --cc="$CC" --cxx="$CXX" --ar="$TC/bin/llvm-ar" --nm="$TC/bin/llvm-nm" \
        --ranlib="$TC/bin/llvm-ranlib" --strip="$TC/bin/llvm-strip" --enable-pic --enable-shared --disable-static \
        --extra-ldflags="$PAGE16K" \
        --disable-programs --disable-doc --disable-everything \
        --enable-decoder=wmav1,wmav2,wmapro,bink,binkaudio_dct,binkaudio_rdft \
        --disable-avformat --disable-avdevice --disable-avfilter --disable-swscale --enable-swresample \
        --disable-postproc --disable-network)
    # names without the version number: only "lib*.so" files go in the APK
    sed -i 's/^SLIBNAME_WITH_VERSION=.*/SLIBNAME_WITH_VERSION=$(SLIBNAME)/; s/^SLIBNAME_WITH_MAJOR=.*/SLIBNAME_WITH_MAJOR=$(SLIBNAME)/; s/^SLIB_INSTALL_NAME=.*/SLIB_INSTALL_NAME=$(SLIBNAME)/; s/^SLIB_INSTALL_LINKS=.*/SLIB_INSTALL_LINKS=/' "$BUILD/ffmpeg-t5/ffbuild/config.mak"
    make -C "$BUILD/ffmpeg-t5" -j "$JOBS"
    make -C "$BUILD/ffmpeg-t5" install
fi

# --------------------------------------------------------------------------------------------- zstd
step "zstd"
[ -d "$SRC/zstd/.git" ] || git clone --depth 1 --branch v1.5.6 https://github.com/facebook/zstd.git "$SRC/zstd"
if [ ! -f "$EXTRA/lib/libzstd.a" ]; then
    "$CMAKE" -S "$SRC/zstd/build/cmake" -B "$BUILD/zstd" "${ANDROID_CMAKE[@]}" -DCMAKE_INSTALL_PREFIX="$EXTRA" \
        -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF > /dev/null
    "$CMAKE" --build "$BUILD/zstd" -j "$JOBS"
    "$CMAKE" --install "$BUILD/zstd" > /dev/null
fi

# ------------------------------------------------------------------------------------------ glslang
# GLSL to SPIR-V for the native Vulkan renderer (src/nx/nx_d3d9_vk.cpp), static, without the optimizer or HLSL
step "glslang"
GLSLANG_TAG=16.6.0
[ -d "$SRC/glslang/.git" ] || git clone --depth 1 --branch $GLSLANG_TAG https://github.com/KhronosGroup/glslang.git "$SRC/glslang"
if [ ! -f "$EXTRA/lib/libglslang.a" ]; then
    "$CMAKE" -S "$SRC/glslang" -B "$BUILD/glslang" "${ANDROID_CMAKE[@]}" -DCMAKE_INSTALL_PREFIX="$EXTRA" \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DENABLE_GLSLANG_BINARIES=OFF \
        -DGLSLANG_TESTS=OFF -DBUILD_EXTERNAL=OFF -DENABLE_SPVREMAPPER=OFF -DGLSLANG_ENABLE_INSTALL=ON > /dev/null
    "$CMAKE" --build "$BUILD/glslang" -j "$JOBS"
    "$CMAKE" --install "$BUILD/glslang" > /dev/null
fi

# ------------------------------------------------------------------------------------------- engine
V82=ON; [ -n "${T5_ARMV80:-}" ] && V82=OFF
VARIANT=$( [ $V82 = ON ] && echo "" || echo "-generic" )
for mode in sp mp; do
    SP=ON; [ $mode = mp ] && SP=OFF
    # local split-screen (experimental, two pads on a TV): Zombies only, behind a launcher switch
    SPLIT=$SP
    step "Engine: $( [ $mode = sp ] && echo 'Campaign and Zombies (libmain.so)' || echo 'Multiplayer (libmain_mp.so)' ), ARMv8.2 $V82"
    B=$OUT/build-$mode$VARIANT
    "$CMAKE" -S "$ROOT" -B "$B" "${ANDROID_CMAKE[@]}" -DT5_SP=$SP -DKISAK_DIRECT_CONNECT=ON -DKISAK_EXPERIMENTAL_SPLITSCREEN=$SPLIT -DT5_ARMV82=$V82 \
        -DT5_ANDROID_DEPS="$PREFIX" -DT5_ANDROID_EXTRA="$EXTRA" -DT5_ANDROID_SOURCES="$SRC" > /dev/null
    LC_ALL=C "$NINJA" -k 0 -C "$B" KisakBlack main_hook hook_impl file_redirect_hook gsl_alloc_hook 2>&1 \
        | grep -E "error|FAILED|undefined|multiple definition|ld:" | head -60 || true
    [ -f "$B/lib$( [ $mode = sp ] && echo main || echo main_mp ).so" ] || { echo "Engine build failed (see above)"; exit 1; }
done

# ---------------------------------------------------------------------------------- zone converter
step "Zone converter"
mkdir -p "$OUT/tools"
"$CXX" -O2 -std=c++17 -w -fPIE -pie -static-libstdc++ $PAGE16K "$ROOT/tools/ffconv/convert.cpp" -o "$OUT/tools/libt5convert.so" -lz
"$CXX" -O2 -std=c++17 -w -fPIE -pie -static-libstdc++ $PAGE16K -I"$EXTRA/include" "$ROOT/tools/ffconv/kbzpack.cpp" \
    "$EXTRA/lib/libzstd.a" -o "$OUT/tools/libt5kbzpack.so"

# ------------------------------------------------------------------------------------ jniLibs + APK
step "APK"
rm -rf "$OUT/jnilibs" && mkdir -p "$JNI"
STRIP=$TC/bin/llvm-strip
for f in "$OUT/build-sp$VARIANT/libmain.so" "$OUT/build-mp$VARIANT/libmain_mp.so"; do
    cp "$f" "$OUT/$(basename "$f" .so)$VARIANT-symbols.so"   # with symbols, for crash reports
    "$STRIP" --strip-debug -o "$JNI/$(basename "$f")" "$f"
done
find "$OUT/build-sp$VARIANT/libadrenotools" -name "lib*.so" -exec cp {} "$JNI/" \; 2>/dev/null || true
cp "$OUT/tools/libt5convert.so" "$OUT/tools/libt5kbzpack.so" "$JNI/"
cp -L "$PREFIX/lib/libSDL2.so" "$PREFIX/lib/libdxvk_d3d9.so" "$JNI/"
[ -f "$PREFIX/lib/liblsfg-vk.so" ] && cp -L "$PREFIX/lib/liblsfg-vk.so" "$JNI/"
cp -L "$EXTRA/lib/libavcodec.so" "$EXTRA/lib/libavutil.so" "$EXTRA/lib/libswresample.so" "$JNI/"
ls -la "$JNI"
BAD=""
for f in "$JNI"/*.so; do page16k "$f" || BAD="$BAD $(basename "$f")"; done
if [ -n "$BAD" ]; then
    echo "Built for 4 KB pages, would not load on Android 16+ devices with 16 KB pages:$BAD"
    exit 1
fi

# Gradle 8.9 needs Java 17-22
if [ -z "${JAVA_HOME:-}" ]; then
    JMAJ=$(java -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -1)
    if [ "${JMAJ:-0}" -gt 22 ]; then
        for j in /usr/lib/jvm/java-21-openjdk-* /usr/lib/jvm/java-17-openjdk-*; do
            [ -x "$j/bin/java" ] && { export JAVA_HOME="$j"; break; }
        done
    fi
fi
export T5_DEPS=$DEPS ANDROID_HOME=$SDK
echo "sdk.dir=$SDK" > "$ROOT/android/local.properties"
# 0.24: Android 17 SDK (compileSdk 37) and the build tools AGP 9.3 asks for, if setup.sh ran before
# (the Android 17 platform package is named android-37.0; an old sdkmanager does not list it)
if ! ls -d "$SDK"/platforms/android-37* >/dev/null 2>&1 || [ ! -d "$SDK/build-tools/36.0.0" ]; then
    yes | "$SDK/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$SDK" --licenses >/dev/null || true
    "$SDK/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$SDK" "platforms;android-37.0" "build-tools;36.0.0"
fi
chmod +x "$ROOT/android/gradlew"
(cd "$ROOT/android" && ./gradlew --no-daemon -q assembleRelease)
mkdir -p "$ROOT/out"
NAME=T5Jool-v$VER-arm64$( [ $V82 = ON ] && echo -v8.2 || true ).apk
cp "$ROOT/android/app/build/outputs/apk/release/app-release.apk" "$ROOT/out/$NAME"
echo
echo "APK: out/$NAME"
ADB=$SDK/platform-tools/adb
if [ "${1:-}" = "install" ] && "$ADB" get-state >/dev/null 2>&1; then
    "$ADB" install -r "$ROOT/out/$NAME" | tail -1
fi
