CXX      ?= g++
WIN_CXX  ?= x86_64-w64-mingw32-g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra

SRCS := src/hid_transport.cpp src/usbv3.cpp src/pvm_format.cpp src/pc6_protocol.cpp src/web_server.cpp src/main.cpp
CORE_SRCS := src/hid_transport.cpp src/usbv3.cpp src/pvm_format.cpp src/pc6_protocol.cpp

.PHONY: all linux win64 test clean

all: linux

src/ui_bundle.hpp: web/index.html
	python3 -c 'import pathlib; h=pathlib.Path("web/index.html").read_text(encoding="utf-8"); pathlib.Path("src/ui_bundle.hpp").write_text("#pragma once\nnamespace openpc6 {\ninline constexpr const char* kStudioIndexHtml = R\"OPENPC6_HTML(" + h + ")OPENPC6_HTML\";\n}\n", encoding="utf-8")'

linux: build/openpc6

build/openpc6: $(SRCS) src/ui_bundle.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -Isrc $(SRCS) -pthread -o build/openpc6
	@ls -lh build/openpc6

win64: build/openpc6.exe

build/openpc6.exe: $(SRCS) src/ui_bundle.hpp
	@mkdir -p build
	$(WIN_CXX) $(CXXFLAGS) -Isrc $(SRCS) -static -static-libgcc -static-libstdc++ -lws2_32 -lhid -lsetupapi -lshell32 -o build/openpc6.exe
	@ls -lh build/openpc6.exe

test: build/test_protocol
	./build/test_protocol

build/test_protocol: tests/test_protocol.cpp $(CORE_SRCS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -Isrc tests/test_protocol.cpp $(CORE_SRCS) -pthread -o build/test_protocol

clean:
	rm -rf build src/ui_bundle.hpp
