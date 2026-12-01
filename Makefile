# CXX builds what runs in the VMs, CXX_FOR_BUILD what runs on this machine.
CXX := g++
CXX_FOR_BUILD := $(CXX)
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pedantic -pthread -I.

BUILD := build
LOGS := logs
KDIR ?= $(CURDIR)/$(BUILD)/linux-6.15.5
KERNEL_CROSS := $(patsubst %g++,%,$(CXX))

APP := $(BUILD)/vehicle
LIB := $(BUILD)/lib/libvehicle.a
CLOCK_MODULE := $(BUILD)/kernel/kernell_clock.ko
GPS_MODULE := $(BUILD)/kernel/kernell_gps.ko
MODULES := $(CLOCK_MODULE) $(GPS_MODULE)
TRACES := $(wildcard app/dataset/vehicle_*.csv)
IMAGE := $(BUILD)/initramfs.cpio
CLOCK_TEST := $(BUILD)/clock-test
CLOCK_IMAGE := $(BUILD)/clock.cpio
GPS_TEST := $(BUILD)/gps-test
GPS_IMAGE := $(BUILD)/gps.cpio
UNIT_TESTS := $(BUILD)/unit-tests
ANALYZER := $(BUILD)/analyze-capture
COMPARER := $(BUILD)/compare-traces

LIB_SOURCES := $(wildcard lib/source/*.cpp)
LIB_OBJECTS := $(patsubst lib/source/%.cpp,$(BUILD)/lib/%.o,$(LIB_SOURCES))
SOURCES := app/vehicle.cpp app/component.cpp
HEADERS := $(shell find app lib/include kernel -name '*.h')
STARTER := vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh

.DELETE_ON_ERROR:
.PHONY: all test app module image fleet simulation latency clean

all: test

# Host checks, the drivers inside VMs, the fleet, then the numbers.
test: $(UNIT_TESTS) $(ANALYZER) $(COMPARER)
	./$(UNIT_TESTS)
	$(MAKE) $(CLOCK_IMAGE) $(GPS_IMAGE) $(IMAGE)
	./tests/run-clock.sh $(CLOCK_IMAGE)
	./tests/run-gps.sh $(GPS_IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/report.txt
	./tests/run-simulation.sh $(IMAGE) $(LOGS)
	./$(COMPARER) app/dataset $(LOGS)/simulation

# The fleet driving the Artery traces: every vehicle changes quadrant.
simulation: $(IMAGE) $(COMPARER)
	./tests/run-simulation.sh $(IMAGE) $(LOGS)
	./$(COMPARER) app/dataset $(LOGS)/simulation

app: $(APP)
module: $(MODULES)
image: $(IMAGE)

fleet: $(IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)

latency: $(ANALYZER)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/report.txt

$(KDIR)/include/config/kernel.release:
	CROSS_COMPILE=$(KERNEL_CROSS) ./scripts/prepare-kernel.sh $(KDIR)

# Module.symvers needs a fully built kernel, so modpost only warns about the
# kernel's symbols; the kernel resolves them when the module loads.
$(BUILD)/kernel/%.ko: kernel/%.c kernel/%.h kernel/Makefile | $(KDIR)/include/config/kernel.release
	mkdir -p $(BUILD)/kernel
	@echo "Expected below: modpost calls the kernel's symbols undefined (no Module.symvers); the kernel resolves them when the VM loads the module."
	$(MAKE) -C $(KDIR) M=$(CURDIR)/kernel MO=$(CURDIR)/$(BUILD)/kernel ARCH=x86_64 \
	    CROSS_COMPILE=$(KERNEL_CROSS) KBUILD_MODPOST_WARN=1 modules

$(BUILD)/lib/%.o: lib/source/%.cpp $(HEADERS)
	mkdir -p $(BUILD)/lib
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJECTS)
	ar rcs $@ $^

# The VMs have no dynamic loader. -u pthread_join pulls libpthread in on
# glibc older than 2.34.
$(APP): $(SOURCES) $(HEADERS) $(LIB)
	@echo 'int main(){}' | $(CXX) -static -x c++ - -o /dev/null 2>/dev/null || { \
	    echo "static libc/libstdc++ missing (Fedora: glibc-static libstdc++-static)"; exit 1; }
	$(CXX) $(CXXFLAGS) -static $(SOURCES) -L$(BUILD)/lib -lvehicle -Wl,-u,pthread_join -o $@

$(IMAGE): $(APP) $(MODULES) $(TRACES) $(STARTER)
	./scripts/pack-vm-image.sh $(APP) $@ $(MODULES) $(TRACES)

$(CLOCK_TEST): tests/clock-test.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -static $< -o $@

$(CLOCK_IMAGE): $(CLOCK_TEST) $(CLOCK_MODULE) $(STARTER)
	./scripts/pack-vm-image.sh $(CLOCK_TEST) $@ $(CLOCK_MODULE)

$(GPS_TEST): tests/gps-test.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -static $< -o $@

$(GPS_IMAGE): $(GPS_TEST) $(GPS_MODULE) $(STARTER)
	./scripts/pack-vm-image.sh $(GPS_TEST) $@ $(GPS_MODULE)

$(UNIT_TESTS): tests/unit-tests.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

$(COMPARER): tests/compare-traces.cpp app/trace.h $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

$(ANALYZER): tests/analyze-capture.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

# Keeps the downloaded kernel source.
clean:
	rm -rf $(filter-out $(KDIR),$(wildcard $(CURDIR)/$(BUILD)/*)) $(LOGS)
