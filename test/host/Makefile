CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Werror -O1 -I../../lib/core
SRC = test_core.cpp $(wildcard ../../lib/core/*.cpp)

test: build/test_core
	./build/test_core

build/test_core: $(SRC) $(wildcard ../../lib/core/*.h)
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(SRC) -o $@

clean:
	rm -rf build

.PHONY: test clean
