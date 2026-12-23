#!/usr/bin/env sh
# Build the whole MultiOpen project with a mingw-w64 compatible toolchain.
# Tested with llvm-mingw (clang wrappers); MSYS2 mingw-w64 gcc wrappers work too.
set -e
cd "$(dirname "$0")/.."

if ! command -v x86_64-w64-mingw32-clang >/dev/null 2>&1 && \
   ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
  for d in "$HOME"/.cache/tools/opt/llvm-mingw-*/bin "$HOME"/.local/opt/llvm-mingw-*/bin; do
    if [ -x "$d/x86_64-w64-mingw32-clang" ]; then
      PATH="$d:$PATH"
      export PATH
      break
    fi
  done
fi

if command -v x86_64-w64-mingw32-clang >/dev/null 2>&1; then
  X64_CC=${X64_CC:-x86_64-w64-mingw32-clang}
  X86_CC=${X86_CC:-i686-w64-mingw32-clang}
else
  X64_CC=${X64_CC:-x86_64-w64-mingw32-gcc}
  X86_CC=${X86_CC:-i686-w64-mingw32-gcc}
fi
X64_WINDRES=${X64_WINDRES:-x86_64-w64-mingw32-windres}

OUT=build/out
OBJ=build/obj
LANG="-DUNICODE -D_UNICODE"
mkdir -p "$OUT" "$OBJ"

echo "[1/6] payload64.dll"
$X64_CC -O2 -Wall -Wextra -fno-stack-protector -fno-builtin -ffreestanding -nostdlib \
  $LANG -Isrc/payload -Ithird_party/minhook/include -shared \
  src/payload/*.c third_party/minhook/src/*.c third_party/minhook/src/hde/*.c \
  -lntdll -lkernel32 -luser32 -Wl,--entry=mo_dll_entry -o "$OUT/payload64.dll"

echo "[2/6] payload32.dll"
$X86_CC -O2 -Wall -Wextra -fno-stack-protector -fno-builtin -ffreestanding -nostdlib \
  $LANG -Isrc/payload -Ithird_party/minhook/include -shared \
  src/payload/*.c third_party/minhook/src/*.c third_party/minhook/src/hde/*.c \
  -lntdll -lkernel32 -luser32 -Wl,--entry=_mo_dll_entry@12 -o "$OUT/payload32.dll"

echo "[3/6] Inject32.exe"
$X86_CC -O2 -Wall -Wextra $LANG -mwindows -static -o "$OUT/Inject32.exe" \
  src/inject32/main.c -lshell32 -luser32

echo "[4/6] resources"
$X64_WINDRES --codepage=65001 -Isrc/host -Isrc/common -i src/host/host.rc -o "$OBJ/host_res.o"
$X64_WINDRES --codepage=65001 -Isrc/common -i build/embed.rc -o "$OBJ/embed.o"

echo "[5/6] MultiOpen.exe"
$X64_CC -O2 -Wall -Wextra $LANG -Isrc/host -Isrc/common -mwindows -municode -static \
  src/host/*.c "$OBJ/host_res.o" "$OBJ/embed.o" \
  -lcomdlg32 -lshell32 -luser32 -ladvapi32 -lgdi32 -o "$OUT/MultiOpen.exe"

echo "[6/6] test target"
mkdir -p build/test-out
$X64_CC -O2 -Wall -Wextra $LANG -municode -static -o build/test-out/SingleInstanceDemo64.exe \
  tests/demo/single_instance.c -lshell32 -ladvapi32
$X86_CC -O2 -Wall -Wextra $LANG -municode -static -o build/test-out/SingleInstanceDemo32.exe \
  tests/demo/single_instance.c -lshell32 -ladvapi32

echo "OK:"
ls -l "$OUT" build/test-out
