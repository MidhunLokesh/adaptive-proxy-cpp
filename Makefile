# Makefile - Adaptive multi-threaded proxy server (C++17)
# Author: Midhun Lokesh

CXX      = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -pthread
SRCS     = $(wildcard src/*.cpp)
OBJS     = $(SRCS:src/%.cpp=build/%.o)
TARGET   = proxy_server

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^

build/%.o: src/%.cpp src/*.h | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir -p build

# Build with ThreadSanitizer to check for data races
tsan: clean
	$(MAKE) CXXFLAGS="-std=c++17 -O1 -g -Wall -Wextra -pthread -fsanitize=thread"

# Build with AddressSanitizer to check for memory errors
asan: clean
	$(MAKE) CXXFLAGS="-std=c++17 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined"

clean:
	rm -rf build $(TARGET)

.PHONY: all clean tsan asan
