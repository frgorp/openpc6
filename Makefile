CXX      ?= g++
WIN_CXX  ?= x86_64-w64-mingw32-g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -ffunction-sections -fdata-sections
LDFLAGS  ?= -Wl,--gc-sections

CORE_SRCS := src/hid_transport.cpp src/usbv3.cpp src/pvm_format.cpp src/pc6_protocol.cpp
GUI_SRCS  := src/map_widgets.cpp src/telemetry_widgets.cpp src/firmware_inspector.cpp src/gui_app.cpp src/main.cpp
SRCS      := $(CORE_SRCS) $(GUI_SRCS)

FLTK_SRC       ?= .deps/fltk-1.4.5
FLTK_LINUX_DIR ?= build/fltk-linux
FLTK_WIN64_DIR ?= build/fltk-win64

FLTK_COMMON_FLAGS := -DCMAKE_BUILD_TYPE=Release \
	-DFLTK_BUILD_TEST=OFF -DFLTK_BUILD_EXAMPLES=OFF -DFLTK_BUILD_FLUID=OFF \
	-DFLTK_BUILD_FLTK_OPTIONS=OFF -DFLTK_BUILD_GL=OFF -DFLTK_BUILD_FORMS=OFF \
	-DFLTK_OPTION_PRINT_SUPPORT=OFF -DFLTK_OPTION_SVG=OFF \
	-DFLTK_USE_SYSTEM_LIBPNG=OFF -DFLTK_USE_SYSTEM_LIBJPEG=OFF -DFLTK_USE_SYSTEM_ZLIB=OFF

.PHONY: all linux win64 test clean local-base-map

all: linux

local-base-map:
	@python3 -c 'import pathlib; cands=[pathlib.Path(p) for p in ("default.p6m","default.djm","M410-001.djm","../M410-001.djm")]; src=next((p for p in cands if p.is_file()), None); dst=pathlib.Path("src/local_base_map.hpp"); data=src.read_bytes() if src else None; hdr=("// Auto-generated local base map (gitignored)\n#pragma once\n#include <cstddef>\n#include <cstdint>\n#define OPENPC6_HAS_LOCAL_BASE_MAP 1\ninline constexpr const char* kLocalBaseMapName = \"" + src.name + "\";\ninline constexpr uint8_t kLocalBaseMapBytes[] = {" + ",".join(str(b) for b in data) + "};\ninline constexpr size_t kLocalBaseMapSize = sizeof(kLocalBaseMapBytes);\n") if data else None; (dst.write_text(hdr) if hdr and (not dst.exists() or dst.read_text()!=hdr) else None)'

$(FLTK_LINUX_DIR)/lib/libfltk.a:
	@if [ ! -d "$(FLTK_SRC)" ]; then \
		echo "Fetching FLTK 1.4.5 into $(FLTK_SRC)..."; \
		git clone --depth 1 --branch release-1.4.5 https://github.com/fltk/fltk.git "$(FLTK_SRC)"; \
	fi
	cmake -S "$(FLTK_SRC)" -B "$(FLTK_LINUX_DIR)" $(FLTK_COMMON_FLAGS) \
		-DFLTK_BACKEND_WAYLAND=OFF -DFLTK_USE_XFT=OFF -DFLTK_USE_PANGO=OFF \
		-DFLTK_USE_XCURSOR=OFF -DFLTK_USE_XFIXES=OFF -DFLTK_USE_XINERAMA=OFF -DFLTK_USE_XRENDER=OFF
	cmake --build "$(FLTK_LINUX_DIR)" --target fltk -j$$(nproc)

$(FLTK_WIN64_DIR)/lib/libfltk.a:
	@if [ ! -d "$(FLTK_SRC)" ]; then \
		echo "Fetching FLTK 1.4.5 into $(FLTK_SRC)..."; \
		git clone --depth 1 --branch release-1.4.5 https://github.com/fltk/fltk.git "$(FLTK_SRC)"; \
	fi
	cmake -S "$(FLTK_SRC)" -B "$(FLTK_WIN64_DIR)" -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake $(FLTK_COMMON_FLAGS)
	cmake --build "$(FLTK_WIN64_DIR)" --target fltk -j$$(nproc)

linux: build/openpc6

build/openpc6: local-base-map $(SRCS) $(FLTK_LINUX_DIR)/lib/libfltk.a
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -Isrc -I$(FLTK_SRC) -I$(FLTK_LINUX_DIR) $(SRCS) \
		$(FLTK_LINUX_DIR)/lib/libfltk.a -lX11 -lm -ldl -pthread $(LDFLAGS) -s -o build/openpc6
	@ls -lh build/openpc6

win64: build/openpc6.exe

build/openpc6.exe: local-base-map $(SRCS) $(FLTK_WIN64_DIR)/lib/libfltk.a
	@mkdir -p build
	$(WIN_CXX) $(CXXFLAGS) -DNOMINMAX -Isrc -I$(FLTK_SRC) -I$(FLTK_WIN64_DIR) $(SRCS) \
		$(FLTK_WIN64_DIR)/lib/libfltk.a \
		-static -static-libgcc -static-libstdc++ -mwindows \
		-lhid -lsetupapi -lcomctl32 -lole32 -luuid -lgdi32 -lgdiplus -lcomdlg32 -lwinspool -lshell32 -lws2_32 \
		$(LDFLAGS) -s -o build/openpc6.exe
	@ls -lh build/openpc6.exe

test: build/test_protocol
	./build/test_protocol

build/test_protocol: tests/test_protocol.cpp $(CORE_SRCS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -Isrc tests/test_protocol.cpp $(CORE_SRCS) -pthread -o build/test_protocol

clean:
	rm -rf build/openpc6 build/openpc6.exe build/test_protocol
