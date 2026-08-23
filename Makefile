# CXX builds the application that runs inside the VMs; CXX_FOR_BUILD builds the
# tools that run on this machine. They are the same compiler unless the guest is
# being cross-compiled, as happens on an ARM development host.
CXX := g++
CXX_FOR_BUILD := $(CXX)
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pedantic -pthread -I.

BUILD := build
LOGS := logs

APP := $(BUILD)/vehicle
IMAGE := $(BUILD)/initramfs.cpio
UNIT_TESTS := $(BUILD)/unit-tests
ANALYZER := $(BUILD)/analyze-capture

SOURCES := app/vehicle.cpp app/component.cpp lib/source/engine.cpp lib/source/so2.cpp
HEADERS := $(shell find app lib/include -name '*.h')

# A rule that dies half way leaves a truncated target with a fresh timestamp,
# and the next make would take it for finished work.
.DELETE_ON_ERROR:

.PHONY: all test app image fleet latency clean

all: test

# The evaluation path, in order, stopping at the first failure: the checks that
# need no network, then five vehicles talking over the virtual one, then the
# latency derived from the captures that run produced.
test: $(UNIT_TESTS) $(IMAGE) $(ANALYZER)
	./$(UNIT_TESTS)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)
	./$(ANALYZER) $(LOGS)/vm*.pcap

app: $(APP)
image: $(IMAGE)

fleet: $(IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)

latency: $(ANALYZER)
	./$(ANALYZER) $(LOGS)/vm*.pcap

# The VMs have no dynamic loader, so the application must be linked statically.
$(APP): $(SOURCES) $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -static $(SOURCES) -o $@

$(IMAGE): $(APP) vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh
	./scripts/pack-vm-image.sh $(APP) $@

$(UNIT_TESTS): tests/unit-tests.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

$(ANALYZER): tests/analyze-capture.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

clean:
	rm -rf $(BUILD) $(LOGS)
