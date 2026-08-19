CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -pthread -static -I.

BIN := bin/vehicle
SRCS := lib/source/engine.cpp app/vehicle.cpp
HEADERS := $(shell find lib/include -name '*.h')

.PHONY: all clean

all: $(BIN)

$(BIN): $(SRCS) $(HEADERS)
	mkdir -p bin
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(BIN)

clean:
	rm -rf bin
