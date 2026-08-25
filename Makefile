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

SOURCES := app/vehicle.cpp app/component.cpp lib/source/engine.cpp lib/source/stack.cpp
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
#
# -u pthread_join is what makes that work before glibc 2.34, where libpthread is
# still an archive of its own: a static link only pulls in the objects it can see
# a reference to, the rest of the thread support stays behind as weak symbols
# that resolve to zero, and the program dies jumping to address zero the moment
# it uses one. Naming a symbol from that archive drags the implementation in.
# From 2.34 on libpthread is merged into libc and the flag costs nothing -
# measured here, with and without it the binary is byte for byte the same.
$(APP): $(SOURCES) $(HEADERS)
	mkdir -p $(BUILD)
	@echo 'int main(){}' | $(CXX) -static -x c++ - -o /dev/null 2>/dev/null || { \
	    echo "This application is linked statically, and this compiler cannot:"; \
	    echo "the static libc and libstdc++ are packaged apart from g++ on some"; \
	    echo "distributions."; \
	    echo "  Debian/Ubuntu: apt-get install libstdc++-*-dev, which normally comes with g++"; \
	    echo "  Fedora/RHEL:   dnf install glibc-static libstdc++-static"; \
	    exit 1; }
	$(CXX) $(CXXFLAGS) -static $(SOURCES) -Wl,-u,pthread_join -o $@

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
