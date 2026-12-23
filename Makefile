# MultiOpen build
#
# Cross-compiles the whole project with llvm-mingw (clang) or a mingw-w64
# toolchain whose wrappers are named x86_64-w64-mingw32-gcc /
# i686-w64-mingw32-gcc. Override the compiler variables on the make command
# line, e.g.:
#   make X64_CC=x86_64-w64-mingw32-gcc X86_CC=i686-w64-mingw32-gcc \
#        X64_WINDRES=x86_64-w64-mingw32-windres
#
# Outputs:
#   build/out/payload64.dll   x64 payload
#   build/out/payload32.dll   x86 payload
#   build/out/Inject32.exe    x86 injection relay
#   build/out/MultiOpen.exe   single-file host (payloads embedded)

X64_CC ?= x86_64-w64-mingw32-clang
X86_CC ?= i686-w64-mingw32-clang
X64_WINDRES ?= x86_64-w64-mingw32-windres

OUT := build/out
OBJ := build/obj
LANG := -DUNICODE -D_UNICODE

PAYLOAD_SRC := $(wildcard src/payload/*.c) $(wildcard third_party/minhook/src/*.c) \
               $(wildcard third_party/minhook/src/hde/*.c)
PAYLOAD_INC := -Isrc/payload -Ithird_party/minhook/include
PAYLOAD_FLAGS := -O2 -Wall -Wextra -fno-stack-protector -fno-builtin \
                 -ffreestanding -nostdlib $(LANG) $(PAYLOAD_INC)

HOST_SRC := $(wildcard src/host/*.c)
HOST_INC := -Isrc/host -Isrc/common $(LANG)

.PHONY: all payloads host clean

all: $(OUT)/MultiOpen.exe $(OUT)/Inject32.exe

payloads: $(OUT)/payload64.dll $(OUT)/payload32.dll

host: $(OUT)/MultiOpen.exe

$(OUT):
	mkdir -p $(OUT)
	mkdir -p $(OBJ)

$(OUT)/payload64.dll: $(PAYLOAD_SRC) $(wildcard src/payload/*.h src/common/*.h) | $(OUT)
	$(X64_CC) $(PAYLOAD_FLAGS) -shared $(PAYLOAD_SRC) \
		-lntdll -lkernel32 -luser32 -Wl,--entry=mo_dll_entry -o $@

$(OUT)/payload32.dll: $(PAYLOAD_SRC) $(wildcard src/payload/*.h src/common/*.h) | $(OUT)
	$(X86_CC) $(PAYLOAD_FLAGS) -shared $(PAYLOAD_SRC) \
		-lntdll -lkernel32 -luser32 -Wl,--entry=_mo_dll_entry@12 -o $@

$(OUT)/Inject32.exe: src/inject32/main.c | $(OUT)
	$(X86_CC) -O2 -Wall -Wextra $(LANG) -mwindows -static -o $@ $< -lshell32 -luser32

$(OBJ)/host_res.o: src/host/host.rc src/host/host.manifest src/common/resource.h | $(OUT)
	$(X64_WINDRES) --codepage=65001 -Isrc/host -Isrc/common -i src/host/host.rc -o $@

$(OBJ)/embed.o: build/embed.rc $(OUT)/payload64.dll $(OUT)/payload32.dll $(OUT)/Inject32.exe | $(OUT)
	$(X64_WINDRES) --codepage=65001 -Isrc/common -i build/embed.rc -o $@

$(OUT)/MultiOpen.exe: $(HOST_SRC) $(OBJ)/host_res.o $(OBJ)/embed.o \
		$(wildcard src/host/*.h src/common/*.h) | $(OUT)
	$(X64_CC) -O2 -Wall -Wextra $(HOST_INC) -mwindows -municode -static \
		$(HOST_SRC) $(OBJ)/host_res.o $(OBJ)/embed.o \
		-lcomdlg32 -lshell32 -luser32 -ladvapi32 -lgdi32 -o $@

clean:
	rm -rf $(OUT) $(OBJ)
