@echo off
rem Build MultiOpen on Windows with llvm-mingw or MSYS2 mingw-w64.
rem Requires x86_64-w64-mingw32-clang + i686-w64-mingw32-clang (or the -gcc
rem variants) and x86_64-w64-mingw32-windres on PATH.
setlocal
cd /d "%~dp0\.."

if not defined X64_CC (
  where x86_64-w64-mingw32-clang >nul 2>nul
  if not errorlevel 1 (
    set "X64_CC=x86_64-w64-mingw32-clang"
    set "X86_CC=i686-w64-mingw32-clang"
  ) else (
    set "X64_CC=x86_64-w64-mingw32-gcc"
    set "X86_CC=i686-w64-mingw32-gcc"
  )
)
if not defined X86_CC set "X86_CC=i686-w64-mingw32-clang"
if not defined X64_WINDRES set "X64_WINDRES=x86_64-w64-mingw32-windres"

if not exist build\out mkdir build\out
if not exist build\obj mkdir build\obj
if not exist build\test-out mkdir build\test-out

set "LANG=-DUNICODE -D_UNICODE"
set "PAYLOAD_FLAGS=-O2 -Wall -Wextra -fno-stack-protector -fno-builtin -ffreestanding -nostdlib -DUNICODE -D_UNICODE -Isrc/payload -Ithird_party/minhook/include"
set "PAYLOAD_SRC=src\payload\dllmain.c src\payload\payload.c src\payload\util.c src\payload\diag.c src\payload\hook_framework.c src\payload\nt_hooks.c src\payload\file_hooks.c src\payload\reg_hooks.c src\payload\proc_hooks.c src\payload\win_hooks.c src\payload\propagate.c third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde32.c third_party\minhook\src\hde\hde64.c"

echo [1/6] payload64.dll
%X64_CC% %PAYLOAD_FLAGS% -shared %PAYLOAD_SRC% -lntdll -lkernel32 -luser32 -Wl,--entry=mo_dll_entry -o build\out\payload64.dll
if errorlevel 1 exit /b 1

echo [2/6] payload32.dll
%X86_CC% %PAYLOAD_FLAGS% -shared %PAYLOAD_SRC% -lntdll -lkernel32 -luser32 -Wl,--entry=_mo_dll_entry@12 -o build\out\payload32.dll
if errorlevel 1 exit /b 1

echo [3/6] Inject32.exe
%X86_CC% -O2 -Wall -Wextra -DUNICODE -D_UNICODE -mwindows -static -o build\out\Inject32.exe src\inject32\main.c -lshell32 -luser32
if errorlevel 1 exit /b 1

echo [4/6] resources
%X64_WINDRES% --codepage=65001 -Isrc/host -Isrc/common -i src\host\host.rc -o build\obj\host_res.o
if errorlevel 1 exit /b 1
%X64_WINDRES% --codepage=65001 -Isrc/common -i build\embed.rc -o build\obj\embed.o
if errorlevel 1 exit /b 1

echo [5/6] MultiOpen.exe
%X64_CC% -O2 -Wall -Wextra -DUNICODE -D_UNICODE -Isrc/host -Isrc/common -mwindows -municode -static src\host\app.c src\host\cli.c src\host\config.c src\host\env.c src\host\inject.c src\host\log.c src\host\main.c src\host\payload.c src\host\process.c src\host\ui.c src\host\util.c build\obj\host_res.o build\obj\embed.o -lcomdlg32 -lshell32 -luser32 -ladvapi32 -lgdi32 -o build\out\MultiOpen.exe
if errorlevel 1 exit /b 1

echo [6/6] test target
%X64_CC% -O2 -Wall -Wextra -DUNICODE -D_UNICODE -municode -static -o build\test-out\SingleInstanceDemo64.exe tests\demo\single_instance.c -lshell32 -ladvapi32
if errorlevel 1 exit /b 1
%X86_CC% -O2 -Wall -Wextra -DUNICODE -D_UNICODE -municode -static -o build\test-out\SingleInstanceDemo32.exe tests\demo\single_instance.c -lshell32 -ladvapi32
if errorlevel 1 exit /b 1

echo OK
dir build\out
dir build\test-out
endlocal
