MW ?= $(CURDIR)/.toolchain/llvm-mingw-20261202-msvcrt-ubuntu-22.04-x86_64
CXX := $(MW)/bin/x86_64-w64-mingw32-clang++
WINDRES := $(MW)/bin/x86_64-w64-mingw32-windres
OBJDUMP := $(MW)/bin/llvm-objdump

CFLAGS := -O2 -g0 -static -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -Wall -Wextra -Wno-unused-parameter -Wno-missing-exception-spec -Wno-delete-non-abstract-non-virtual-dtor -Wno-braced-scalar-init
CORE := src/common.cpp src/history.cpp src/png.cpp src/tempfiles.cpp src/config.cpp src/capture.cpp src/dragdata.cpp src/persist.cpp
GUILIBS := -lole32 -loleaut32 -luuid -lwindowscodecs -lshlwapi -lshell32 -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -lwtsapi32 -lrpcrt4
CONLIBS := -lole32 -loleaut32 -luuid -lwindowscodecs -lshlwapi -lshell32 -lgdi32 -luser32 -lrpcrt4

OUT := out
HEADERS := $(wildcard src/*.h)
all: $(OUT)/ClipDock.exe $(OUT)/TestRig.exe $(OUT)/DropSink.exe $(OUT)/ClipUtil.exe

$(OUT):
	mkdir -p $(OUT)

$(OUT)/app.res.o: app.rc app.manifest assets/app.ico assets/app_paused.ico src/resource.h | $(OUT)
	$(WINDRES) -I. -Isrc -D_WIN32_WINNT=0x0601 --codepage=65001 app.rc -O coff -o $@

$(OUT)/ClipDock.exe: src/main.cpp $(CORE) $(OUT)/app.res.o $(HEADERS) | $(OUT)
	$(CXX) $(CFLAGS) -mwindows -municode $(filter-out $(HEADERS),$^) -o $@ $(GUILIBS)

$(OUT)/TestRig.exe: test/testrig.cpp $(CORE) $(HEADERS) | $(OUT)
	$(CXX) $(CFLAGS) -mconsole $(filter-out $(HEADERS),$^) -o $@ $(CONLIBS)

$(OUT)/DropSink.exe: test/dropsink.cpp src/common.cpp src/png.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CFLAGS) -mwindows -municode $(filter-out $(HEADERS),$^) -o $@ $(CONLIBS)

$(OUT)/ClipUtil.exe: test/cliputil.cpp src/common.cpp src/png.cpp src/capture.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CFLAGS) -mconsole $(filter-out $(HEADERS),$^) -o $@ $(CONLIBS)

imports: all
	$(OBJDUMP) -p $(OUT)/ClipDock.exe | grep 'DLL Name' | sort -u

clean:
	rm -rf $(OUT)
.PHONY: all clean imports
