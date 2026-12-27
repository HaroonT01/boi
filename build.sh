#!/bin/bash
# Builds build/bo1-client.exe, build/bo1-client.dll, and build/XINPUT1_3.dll.
set -euo pipefail
cd "$(dirname "$0")"
LLVM=${LLVM:-$HOME/waw/tools/toolchain/bin}
MINGW=${MINGW:-$HOME/waw/tools/mingw-w64}
SYS=$MINGW/i686-w64-mingw32
CXX=("$LLVM/clang++" --target=i686-w64-mingw32 -std=c++20 -O2 -Wall -Wextra -Werror -nostdinc++
  -resource-dir "$MINGW/lib/clang/23" -isystem "$MINGW/generic-w64-mingw32/include/c++/v1"
  -isystem "$("$LLVM/clang" -print-resource-dir)/include" -isystem "$MINGW/generic-w64-mingw32/include"
  -fuse-ld=lld --ld-path="$LLVM/ld.lld" -rtlib=compiler-rt -unwindlib=libunwind -stdlib=libc++
  -B"$SYS/lib" -L"$SYS/lib" -static)
mkdir -p build
"${CXX[@]}" -Isrc -shared src/*.cpp src/loader/*.cpp src/utils/*.cpp src/component/*.cpp \
  src/demonware/*.cpp src/demonware/servers/*.cpp src/demonware/services/*.cpp \
  src/xinput1_3.def -luser32 -o build/bo1-client.dll
cp build/bo1-client.dll build/XINPUT1_3.dll
"${CXX[@]}" -shared src/stub/steam_api.cpp src/stub/steam_api.def -o build/steam_api.dll
"${CXX[@]}" src/launcher/main.cpp -lshell32 -o build/bo1-client.exe
if [ "${1:-}" = tests ]; then
  "$LLVM/lld-link" /lib /nologo /machine:x86 /def:tests/host.def /out:build/libhost.a
  "${CXX[@]}" tests/host.cpp build/libhost.a -o build/host.exe
  "${CXX[@]}" tests/host_plain.cpp -o build/host_plain.exe
fi
echo "built: build/bo1-client.exe, build/bo1-client.dll, build/XINPUT1_3.dll, build/steam_api.dll"
