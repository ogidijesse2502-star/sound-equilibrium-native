CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -pthread -Iinclude -Isrc

HEADERS := include/se_audio_engine.h \
           src/se_triple_buffer.hpp \
           src/se_spsc_ring.hpp \
           src/se_fft.hpp \
           src/se_biquad_eq.hpp \
           src/se_dynamics.hpp \
           src/se_wav_recorder.hpp \
           src/se_stream_bridge.hpp

.PHONY: all test tsan asan clean

all: libse_audio_engine.so test_phases_1_to_4

libse_audio_engine.so: src/se_audio_engine.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -fPIC -shared -o $@ src/se_audio_engine.cpp

test_phases_1_to_4: tests/test_phases_1_to_4.cpp libse_audio_engine.so
	$(CXX) $(CXXFLAGS) -o $@ tests/test_phases_1_to_4.cpp -L. -Wl,-rpath,'$$ORIGIN' -lse_audio_engine

test: all
	./test_phases_1_to_4
	python3 tests/test_ffi_phases_1_to_4.py

tsan: src/se_audio_engine.cpp tests/test_phases_1_to_4.cpp $(HEADERS)
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread -Iinclude -Isrc \
		src/se_audio_engine.cpp tests/test_phases_1_to_4.cpp -o test_phases_tsan
	./test_phases_tsan

asan: src/se_audio_engine.cpp tests/test_phases_1_to_4.cpp $(HEADERS)
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -Iinclude -Isrc \
		src/se_audio_engine.cpp tests/test_phases_1_to_4.cpp -o test_phases_asan
	./test_phases_asan

clean:
	rm -f libse_audio_engine.so test_phases_1_to_4 test_phases_tsan test_phases_asan
