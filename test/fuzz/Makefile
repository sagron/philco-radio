# Fuzz the lib/core parsers (needs clang): make         runs 5 minutes
#                                          make run SECS=3600
CXX = clang++
CXXFLAGS = -std=c++17 -g -O1 -fno-omit-frame-pointer -fsanitize=fuzzer,address,undefined \
           -fno-sanitize-recover=undefined -I../../lib/core
SRC = fuzz_core.cpp $(wildcard ../../lib/core/*.cpp)
SECS ?= 300

run: build/fuzz_core
	mkdir -p build/corpus
	./build/fuzz_core -max_total_time=$(SECS) -max_len=4096 -timeout=5 -print_final_stats=1 build/corpus

build/fuzz_core: $(SRC) $(wildcard ../../lib/core/*.h)
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(SRC) -o $@

clean:
	rm -rf build

.PHONY: run clean
