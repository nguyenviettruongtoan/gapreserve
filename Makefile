CXX ?= g++
CXXFLAGS ?= -O3 -Wall -Wextra -Wpedantic
CORE := src/planner.cpp src/stream.cpp src/sidecar.cpp
HEADERS := src/planner.hpp src/stream.hpp
.PHONY: all check sanitize clean

all: build/gr

build/gr: $(CORE) src/main.cpp $(HEADERS)
	mkdir -p build
	$(CXX) -std=c++20 $(CXXFLAGS) $(CORE) src/main.cpp -lz -o $@

build/test: $(CORE) tests/test.cpp $(HEADERS)
	mkdir -p build
	$(CXX) -std=c++20 $(CXXFLAGS) -Isrc $(CORE) tests/test.cpp -lz -o $@

check: build/gr build/test
	build/test
	python3 -m unittest discover -s tests -v

sanitize:
	$(MAKE) clean
	$(MAKE) CXXFLAGS="-g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie" check

clean:
	rm -rf build
