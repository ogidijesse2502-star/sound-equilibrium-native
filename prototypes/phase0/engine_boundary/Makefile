CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -pthread -Iinclude

.PHONY: all test clean

all: libse_engine.so test_engine_boundary

libse_engine.so: src/se_engine.cpp include/se_engine.h
	$(CXX) $(CXXFLAGS) -fPIC -shared -o $@ src/se_engine.cpp

test_engine_boundary: tests/test_engine_boundary.cpp libse_engine.so
	$(CXX) $(CXXFLAGS) -o $@ tests/test_engine_boundary.cpp -L. -Wl,-rpath,'$$ORIGIN' -lse_engine

test: all
	./test_engine_boundary
	python3 tests/test_ffi_ctypes.py

clean:
	rm -f libse_engine.so test_engine_boundary
