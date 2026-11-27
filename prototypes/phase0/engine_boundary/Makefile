CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -pthread -Iinclude

.PHONY: all test tsan asan bench clean

all: libse_engine.so test_engine_boundary

libse_engine.so: src/se_engine.cpp include/se_engine.h
	$(CXX) $(CXXFLAGS) -fPIC -shared -o $@ src/se_engine.cpp

test_engine_boundary: tests/test_engine_boundary.cpp libse_engine.so
	$(CXX) $(CXXFLAGS) -o $@ tests/test_engine_boundary.cpp -L. -Wl,-rpath,'$$ORIGIN' -lse_engine

test: all
	./test_engine_boundary
	python3 tests/test_ffi_ctypes.py

bench: all
	./test_engine_boundary --bench

tsan: src/se_engine.cpp tests/test_engine_boundary.cpp include/se_engine.h
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread -Iinclude \
		src/se_engine.cpp tests/test_engine_boundary.cpp -o test_engine_tsan
	./test_engine_tsan

asan: src/se_engine.cpp tests/test_engine_boundary.cpp include/se_engine.h
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -Iinclude \
		src/se_engine.cpp tests/test_engine_boundary.cpp -o test_engine_asan
	./test_engine_asan

clean:
	rm -f libse_engine.so test_engine_boundary test_engine_tsan test_engine_asan
