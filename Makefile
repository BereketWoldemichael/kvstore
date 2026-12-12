CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pthread
SRC = src/store.cpp src/protocol.cpp src/server.cpp

all: kvstore kvbench kvtest

kvstore: $(SRC) src/main.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) $(SRC) src/main.cpp -o $@

kvbench: bench/bench.cpp
	$(CXX) $(CXXFLAGS) bench/bench.cpp -o $@

kvtest: $(SRC) tests/test_main.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) $(SRC) tests/test_main.cpp -o $@

test: kvtest
	./kvtest

# ThreadSanitizer build: catches data races the tests might not show
tsan: $(SRC) tests/test_main.cpp
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -pthread $(SRC) tests/test_main.cpp -o kvtest_tsan && ./kvtest_tsan

clean:
	rm -f kvstore kvbench kvtest kvtest_tsan *.wal

.PHONY: all test tsan clean
