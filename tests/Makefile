# Tests that run on a PC (Linux): make -C tests -j4
CXX      ?= g++
CXXFLAGS := -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined
LIBS     := -lz -lzstd -lpthread
PYTHON   ?= python3
WORK     ?= build
CORE     := $(patsubst ../source/core/%.cpp,build/%.o,$(wildcard ../source/core/*.cpp))
HEADERS  := $(wildcard ../source/core/*.hpp) ../source/usb/transport.h sample.hpp

all: core files net usb pc

build/%.o: ../source/core/%.cpp $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.o: %.cpp $(HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/host_transport.o: host_transport.c ../source/usb/transport.h
	@mkdir -p build
	$(CC) -O1 -g -Wall -c $< -o $@
build/core_test: build/core_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
build/serve: build/serve.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)

core: build/core_test
	rm -rf $(WORK)/out
	./build/core_test $(WORK)/out
files: core
	$(PYTHON) files_test.py $(WORK)/out/files
net: build/serve
	$(PYTHON) net_test.py build/serve
usb: build/serve
	$(PYTHON) usb_test.py build/serve 512
	$(PYTHON) usb_test.py build/serve 1024

pc:
	$(PYTHON) pc_test.py

clean:
	rm -rf build
.PHONY: all core files net usb pc clean
