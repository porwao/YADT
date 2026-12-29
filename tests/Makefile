# Tests that run on a PC (Linux): make -C tests -j4
CXX      ?= g++
CXXFLAGS := -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined
LIBS     := -lz -lzstd -lpthread
PYTHON   ?= python3
WORK     ?= build
CORE     := $(patsubst ../source/core/%.cpp,build/%.o,$(wildcard ../source/core/*.cpp))
HEADERS  := $(wildcard ../source/core/*.hpp) ../source/usb/transport.h sample.hpp

all: core files build/serve pc progress yolo records browse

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
pc:
	$(PYTHON) pc_test.py
build/progress_test: build/progress_test.o build/progress.o
	$(CXX) $(CXXFLAGS) $^ -o $@
progress: build/progress_test
	./build/progress_test
build/yolo_test: build/yolo_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
yolo: build/yolo_test
	./build/yolo_test $(WORK)/yolo
	$(PYTHON) yolo_test.py
build/records_test: build/records_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
records: build/records_test
	./build/records_test
build/browse_test: build/browse_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
browse: build/browse_test
	./build/browse_test $(WORK)/browse

clean:
	rm -rf build
.PHONY: all core files pc progress yolo records browse clean
