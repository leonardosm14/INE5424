# CXX builds the application that runs inside the VMs, CXX_FOR_BUILD the tools
# that run on this machine. Same compiler, unless the guest is being
# cross-compiled from an ARM development host.
CXX := g++
CXX_FOR_BUILD := $(CXX)
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pedantic -pthread -I.

BUILD := build
LOGS := logs
HANDOVER_LOGS := logs-handover

APP := $(BUILD)/vehicle
IMAGE := $(BUILD)/initramfs.cpio
UNIT_TESTS := $(BUILD)/unit-tests
ANALYZER := $(BUILD)/analyze-capture

LIB := $(BUILD)/lib/libvehicle.a

LIB_SOURCES := $(wildcard lib/source/*.cpp)
LIB_OBJECTS := $(patsubst lib/source/%.cpp,$(BUILD)/lib/%.o,$(LIB_SOURCES))

LIB_HEADERS := $(shell find lib/include -name '*.h')

SOURCES := app/vehicle.cpp app/component.cpp
HEADERS := $(shell find app lib/include -name '*.h')

# A rule that dies half way leaves a truncated target with a fresh timestamp,
# which the next make would mistake for finished work.
.DELETE_ON_ERROR:

.PHONY: all test app image fleet handover latency clean

all: test

# The evaluation path in order, stopping at the first failure: the checks that
# need no network, then five vehicles talking over the virtual one, then the
# latency worked out from the captures that run produced. The master's departure
# comes last, since it kills one of the vehicles on purpose.
test: $(UNIT_TESTS) $(IMAGE) $(ANALYZER)
	./$(UNIT_TESTS)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/local.txt
	./tests/run-handover.sh $(IMAGE) $(HANDOVER_LOGS)

app: $(APP)
image: $(IMAGE)

handover: $(IMAGE)
	./tests/run-handover.sh $(IMAGE) $(HANDOVER_LOGS)

fleet: $(IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)

latency: $(ANALYZER)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/local.txt

# Lib
$(BUILD)/lib/%.o: lib/source/%.cpp $(LIB_HEADERS)
	mkdir -p $(BUILD)/lib
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJECTS)
	mkdir -p $(BUILD)/lib
	ar rcs $@ $^

# The VMs have no dynamic loader, so the application has to be linked statically.
#
# -u pthread_join is what makes that work before glibc 2.34, where libpthread is
# still a separate archive. A static link only pulls in objects it sees a
# reference to; the rest of the thread support stays behind as weak symbols
# resolving to zero, and the program dies jumping to address zero the first time
# it uses one. Naming a symbol from the archive drags the implementation in. From
# 2.34 on libpthread lives inside libc and the flag has nothing left to pull, so
# keeping it costs nothing.
$(APP): $(SOURCES) $(HEADERS) $(LIB)
	mkdir -p $(BUILD)
	@echo 'int main(){}' | $(CXX) -static -x c++ - -o /dev/null 2>/dev/null || { \
	    echo "This application is linked statically, and this compiler cannot:"; \
	    echo "the static libc and libstdc++ are packaged apart from g++ on some"; \
	    echo "distributions."; \
	    echo "  Debian/Ubuntu: apt-get install libstdc++-*-dev, which normally comes with g++"; \
	    echo "  Fedora/RHEL:   dnf install glibc-static libstdc++-static"; \
	    exit 1; }
	$(CXX) $(CXXFLAGS) -static $(SOURCES) -L$(BUILD)/lib -lvehicle -Wl,-u,pthread_join -o $@

$(IMAGE): $(APP) vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh
	./scripts/pack-vm-image.sh $(APP) $@

$(UNIT_TESTS): tests/unit-tests.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

$(ANALYZER): tests/analyze-capture.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

clean:
	rm -rf $(BUILD) $(LOGS) $(HANDOVER_LOGS)
