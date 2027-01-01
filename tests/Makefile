# Tests that run on a PC (Linux): make -C tests -j4
CXX      ?= g++
# The console's letters have no sign either.
CXXFLAGS := -std=c++17 -funsigned-char -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined
LIBS     := -lz -lcrypto -lmbedtls -lmbedx509 -lmbedcrypto -lpthread
NSD      := ../lib/nsd
PYTHON   ?= python3
WORK     ?= build
CORE     := $(patsubst ../source/core/%.cpp,build/%.o,$(wildcard ../source/core/*.cpp))
HEADERS  := $(wildcard ../source/core/*.hpp) ../source/usb/transport.h sample.hpp packing.hpp
CXXFLAGS += -I$(NSD)/third_party/zstd
# NSD's library, with the Zstandard that comes with it: every writer has to use the same version.
CORE     += $(patsubst $(NSD)/lib/%.c,build/nsd/%.o,$(wildcard $(NSD)/lib/*.c)) \
            $(patsubst $(NSD)/third_party/zstd/%.c,build/nsd/zstd/%.o,$(wildcard $(NSD)/third_party/zstd/*/*.c))

all: core files build/serve pc progress yolo records browse nsd added sounds pictures download

build/nsd/zstd/%.o: $(NSD)/third_party/zstd/%.c
	@mkdir -p $(@D)
	$(CC) -O2 -DZSTD_DISABLE_ASM -c $< -o $@
build/nsd/%.o: $(NSD)/lib/%.c $(NSD)/lib/nsd.h $(NSD)/lib/internal.h
	@mkdir -p $(@D)
	$(CC) -std=gnu11 -O2 -g -D_FILE_OFFSET_BITS=64 -I$(NSD)/third_party/zstd -c $< -o $@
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
build/nsd_test: build/nsd_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
nsd: build/nsd_test
	./build/nsd_test $(WORK)/nsd_out
build/added_test: build/added_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
added: build/added_test
	./build/added_test $(WORK)/added
build/sounds_test: build/sounds_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
sounds: build/sounds_test
	./build/sounds_test $(WORK)/sounds
build/pictures_test: build/pictures_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
pictures: build/pictures_test
	rm -rf $(WORK)/pictures
	./build/pictures_test $(WORK)/pictures
build/download_test: build/download_test.o build/host_transport.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
download: build/download_test
	./build/download_test $(WORK)/download

clean:
	rm -rf build
.PHONY: all core files pc progress yolo records browse nsd added sounds pictures download clean
