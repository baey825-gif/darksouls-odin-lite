#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# 단계별로 부른다: ./build.sh source | engine | dxvk | fast | korean | app | all
# 만든 앱에는 게임 코드에서 나온 부분(libodinfast.so)과 게임 글(한글 묶음)이 들어간다. 자기 기기에만 쓰고 배포하지 않는다.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; cd "$HERE"
[ -f config.env ] || { echo "config.env.example 을 config.env 로 복사해 경로를 적으십시오."; exit 1; }
. ./config.env
APP="$WORK/Bonfire"; JNI="$APP/app/src/main/jniLibs/arm64-v8a"; TC="$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"; JOBS="${JOBS:-4}"

source_() {   # 원본 v0.6.2 를 받고 고침을 얹는다
  [ -d "$APP/.git" ] && { echo "$APP 이 이미 있습니다."; return; }
  mkdir -p "$WORK"; git clone --branch v0.6.2 --depth 1 https://github.com/dfdx047/Bonfire.git "$APP"
  for p in "$HERE"/patches/*.patch; do git -C "$APP" apply --whitespace=nowarn "$p"; echo "넣음 $(basename "$p")"; done
  cp -r "$HERE/overlay/." "$APP/"; echo "sdk.dir=$ANDROID_HOME" > "$APP/local.properties"
  # 엔진의 libSDL3.so 와 짝이 맞는 자바 파일. 원본은 external/ 을 저장소에 넣지 않는다.
  local j=android-project/app/src/main/java d="$APP/external/rexglue-sdk/thirdparty/sdl3"
  git clone --depth 1 --filter=blob:none --sparse --branch release-3.4.14 https://github.com/libsdl-org/SDL.git "$WORK/SDL"
  git -C "$WORK/SDL" sparse-checkout set "$j"; mkdir -p "$d/$j"; cp -r "$WORK/SDL/$j/." "$d/$j/"
}
engine() { python3 tools/extract_engine.py "$BONFIRE_APK" "$JNI"; }
dxvk() {      # 그래픽 부품 (DXVK native 1.9.2b 를 받아 고쳐 컴파일)
  python3 "$APP/pc/ports/dxvk_android/fx/fx_shaders.py"   # 원본 저장소의 .gitignore 때문에 fx/generated 가 빠져 있다
  ANDROID_NDK="$ANDROID_NDK" JOBS="$JOBS" bash "$APP/pc/ports/dxvk_android/build.sh"
  mkdir -p "$JNI"; "$TC/llvm-strip" --strip-unneeded -o "$JNI/libdxvk_android.so" "$APP/pc/build/dxvk1/build/libdxvk_android.so"
}
fast() {      # 자기 실행 파일의 함수를 옮겨 컴파일 (LLVM 21 이 따로 필요하다)
  local b="$WORK/fast" v="${LLVM_VER:-21}" x="$GAME_DIR/DARKSOULS.exe"; mkdir -p "$b" "$JNI"; rm -f "$b"/*.o "$b"/*.bc; cp fast/* "$b/"
  python3 tools/recomp/recomp.py "$x" "$b/hot.inc"
  python3 tools/recomp/frames.py "$x" "$b" tools/recomp/private.txt > "$b/frames.txt"
  ( cd "$b"
    # shellcheck disable=SC2046
    "clang++-$v" -O1 -std=c++17 $("llvm-config-$v" --cxxflags | sed 's/-std=[^ ]*//') -fexceptions privopt.cpp -o privopt $("llvm-config-$v" --ldflags --libs --system-libs)
    export F="-mcpu=cortex-a78 -ffp-contract=off -fno-strict-aliasing -fwrapv -fno-math-errno -fno-trapping-math -fPIC -fvisibility=hidden -w -std=gnu11"
    export NDKCC="$TC/aarch64-linux-android29-clang" CC21="clang-$v" F2="--target=aarch64-linux-android29 --sysroot=$TC/../sysroot -fno-vectorize -fno-slp-vectorize -fno-unwind-tables -fno-asynchronous-unwind-tables"
    # n: NDK 로 바로 컴파일. p: 스택 틀을 없애는 함수 (C -> bitcode -> privopt -> .o)
    one() { set -euo pipefail; if [ "$1" = n ]; then shift; "$NDKCC" -c $F "$@"
      else "$CC21" -O2 $F2 $F -DPART=99 -DPRIV="$2" "$4" -emit-llvm -c fast.c -o "r$3.bc"; ./privopt "r$3.bc" "r$3.o.bc" > "r$3.txt" 2>&1
        "$CC21" "$5" --target=aarch64-linux-android29 -mcpu=cortex-a78 -ffp-contract=off -fPIC -fno-vectorize -fno-slp-vectorize -c "r$3.o.bc" -o "r$3.o"; fi; }
    export -f one
    { for k in 0 1 2 3 4 5; do echo "n -O2 -DPART=$k fast.c -o f$k.o"; echo "n -O1 -DPART=$k -DCHECK fast.c -o k$k.o"; done
      for k in $(seq 0 11); do echo "p $k p$k -DNOTHING -O2"; echo "p $k k$k -DCHECK -O1"; done
      for f in host fmodhost osnd; do echo "n -O2 $f.c -o $f.o"; done; } | xargs -P "$JOBS" -I{} bash -c 'one {}'
    if grep -h '^no' r*.txt; then echo "스택 틀을 없애지 못한 함수가 있습니다. tools/recomp/private.txt 에서 빼고 다시 하십시오."; exit 1; fi
    printf '{ global: odin_fast_install; odin_fast_mode; odin_fmod_pause; Java_*; local: *; };\n' > map
    "$NDKCC" -shared -Wl,--version-script=map -Wl,-z,max-page-size=16384 -o libodinfast.so f?.o k?.o r*.o host.o fmodhost.o osnd.o -Wl,-z,defs -laaudio -llog -lm )
  "$TC/llvm-strip" --strip-unneeded -o "$JNI/libodinfast.so" "$b/libodinfast.so"
}
korean() { python3 tools/korean/build_pc.py "$GAME_DIR" "$APP/app/src/main/assets/ptbr/ds1_pc"; }
app() {
  ( cd "$APP"; ANDROID_HOME="$ANDROID_HOME" bash ./gradlew :app:assembleRelease --console=plain )
  ls -la "$APP/app/build/outputs/apk/release/app-release.apk"
}
case "${1:-}" in
  source) source_;; engine|dxvk|fast|korean|app) "$1";; all) source_; engine; dxvk; fast; app;;
  *) sed -n 3,4p "$0"; exit 1;;
esac
