# CXX builds the application that runs inside the VMs, CXX_FOR_BUILD the tools
# that run on this machine. Same compiler, unless the guest is being
# cross-compiled from an ARM development host.
CXX := g++
CXX_FOR_BUILD := $(CXX)
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pedantic -pthread -I.

BUILD := build

# The clock driver is a module for the VMs' kernel, built against its source.
# The kernel's build takes the target toolchain's prefix, which is CXX's.
KDIR ?= $(CURDIR)/$(BUILD)/linux-6.15.5
KERNEL_CROSS := $(patsubst %g++,%,$(CXX))
LOGS := logs

APP := $(BUILD)/vehicle
MODULE_NAMES := kernell_clock kernell_gps
MODULES := $(patsubst %,$(BUILD)/kernel/%.ko,$(MODULE_NAMES))
CLOCK_MODULE := $(BUILD)/kernel/kernell_clock.ko
GPS_MODULE := $(BUILD)/kernel/kernell_gps.ko
IMAGE := $(BUILD)/initramfs.cpio
CLOCK_TEST := $(BUILD)/clock-test
CLOCK_IMAGE := $(BUILD)/clock.cpio
GPS_TEST := $(BUILD)/gps-test
GPS_IMAGE := $(BUILD)/gps.cpio
UNIT_TESTS := $(BUILD)/unit-tests
ANALYZER := $(BUILD)/analyze-capture

LIB := $(BUILD)/lib/libvehicle.a

LIB_SOURCES := $(wildcard lib/source/*.cpp)
LIB_OBJECTS := $(patsubst lib/source/%.cpp,$(BUILD)/lib/%.o,$(LIB_SOURCES))

LIB_HEADERS := $(shell find lib/include -name '*.h') $(wildcard kernel/*.h)

SOURCES := app/vehicle.cpp app/component.cpp
HEADERS := $(shell find app lib/include kernel -name '*.h')

# A rule that dies half way leaves a truncated target with a fresh timestamp,
# which the next make would mistake for finished work.
.DELETE_ON_ERROR:

.PHONY: all test app module image fleet latency clean

all: test

# The evaluation path in order, stopping at the first failure: the checks that
# need no network and no kernel source run first, then
# the clock driver inside one VM, then the GPS driver inside two, then five
# vehicles and the RSUs talking over
# the virtual network, then the numbers worked out from what that run left.
test: $(UNIT_TESTS) $(ANALYZER)
	./$(UNIT_TESTS)
	$(MAKE) $(CLOCK_IMAGE) $(GPS_IMAGE) $(IMAGE)
	./tests/run-clock.sh $(CLOCK_IMAGE)
	./tests/run-gps.sh $(GPS_IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/report.txt

app: $(APP)
module: $(MODULES)
image: $(IMAGE)

fleet: $(IMAGE)
	./tests/run-fleet.sh $(IMAGE) $(LOGS)

latency: $(ANALYZER)
	./$(ANALYZER) $(LOGS)/vm*.pcap < $(LOGS)/report.txt

# The kernel source, fetched and configured on first use. The script stops
# naming the packages it needs when the machine lacks one.
$(KDIR)/include/config/kernel.release:
	CROSS_COMPILE=$(KERNEL_CROSS) ./scripts/prepare-kernel.sh $(KDIR)

# Kbuild writes everything under MO, so kernel/ keeps only the sources.
# KBUILD_MODPOST_WARN: Module.symvers only exists once the whole kernel has been
# built, and modules_prepare does not build it. Without it modpost cannot see
# the kernel's exports and refuses every symbol the driver uses; with this it
# only warns, and the kernel resolves them when the driver is loaded, which the
# clock test does inside a VM.
# The kernel source is order-only: preparing it again must not rebuild a driver
# whose sources did not change.
$(BUILD)/kernel/%.ko: kernel/%.c kernel/%.h kernel/Makefile | $(KDIR)/include/config/kernel.release
	mkdir -p $(BUILD)/kernel
	$(MAKE) -C $(KDIR) M=$(CURDIR)/kernel MO=$(CURDIR)/$(BUILD)/kernel ARCH=x86_64 \
	    CROSS_COMPILE=$(KERNEL_CROSS) KBUILD_MODPOST_WARN=1 modules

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

$(IMAGE): $(APP) $(MODULES) vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh
	./scripts/pack-vm-image.sh $(APP) $@ $(MODULES)

$(CLOCK_TEST): tests/clock-test.cpp lib/include/clock.h kernel/kernell_clock.h
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -static $< -o $@

$(CLOCK_IMAGE): $(CLOCK_TEST) $(CLOCK_MODULE) vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh
	./scripts/pack-vm-image.sh $(CLOCK_TEST) $@ $(CLOCK_MODULE)

$(GPS_TEST): tests/gps-test.cpp lib/include/gps.h kernel/kernell_gps.h
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -static $< -o $@

$(GPS_IMAGE): $(GPS_TEST) $(GPS_MODULE) vm/x86_64-starter/initramfs.cpio scripts/pack-vm-image.sh
	./scripts/pack-vm-image.sh $(GPS_TEST) $@ $(GPS_MODULE)

$(UNIT_TESTS): tests/unit-tests.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

$(ANALYZER): tests/analyze-capture.cpp $(HEADERS)
	mkdir -p $(BUILD)
	$(CXX_FOR_BUILD) $(CXXFLAGS) $< -o $@

# The kernel source survives, since getting it again means another download.
clean:
	rm -rf $(filter-out $(KDIR),$(wildcard $(CURDIR)/$(BUILD)/*)) $(LOGS)
