CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -pthread -static -I.

BIN := bin/vehicle
SRCS := lib/source/engine.cpp app/vehicle.cpp
HEADERS := $(shell find lib/include -name '*.h')

VM_DIR := vm
VM_ROOTFS := $(VM_DIR)/rootfs
VM_INITRAMFS := $(VM_DIR)/initramfs.cpio
VM_LOG_DIR := logs
VM_COUNT := 5
VM_TEST_SECONDS := 30

.PHONY: all clean vm-image vm-run vm-stop vm-clean vm-clean-all vm-test
# Pattern targets (vm-run-%, vm-stop-%, vm-clean-%) can't be listed in
# .PHONY; this stops make from treating them as intermediate files to
# auto-delete after vm-clean-% runs.
.SECONDARY:

all: $(BIN) vm-test

$(BIN): $(SRCS) $(HEADERS)
	mkdir -p bin
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(BIN)

clean:
	rm -rf bin

$(VM_DIR)/busybox/.built:
	./scripts/build-busybox.sh

$(VM_INITRAMFS): $(VM_DIR)/busybox/.built $(BIN)
	./scripts/pack-vm-image.sh $(BIN)

vm-image: $(VM_INITRAMFS)

# Boots VM_COUNT vehicles in the background on the shared multicast segment,
# each with its own MAC and serial log under logs/.
vm-run: $(VM_INITRAMFS)
	./tests/run-fleet.sh $(VM_COUNT)

vm-stop:
	./tests/stop-fleet.sh

# Boots the fleet, lets it exchange ping/pong for VM_TEST_SECONDS, stops it,
# then prints the average round-trip latency across all observed pairs.
vm-test: $(VM_INITRAMFS)
	./tests/measure-latency.sh $(VM_COUNT) $(VM_TEST_SECONDS)

vm-clean: vm-stop
	rm -rf $(VM_ROOTFS) $(VM_INITRAMFS) $(VM_LOG_DIR)

# Also wipes the cloned/built busybox source, unlike vm-clean.
vm-clean-all: vm-clean
	rm -rf $(VM_DIR)/busybox

# Per-VM control, e.g. `make vm-run-3`, `make vm-stop-3`, `make vm-clean-3`.
vm-run-%: $(VM_INITRAMFS)
	./tests/run-one-vm.sh $*

vm-stop-%:
	./tests/stop-one-vm.sh $*

vm-clean-%: vm-stop-%
	rm -f $(VM_LOG_DIR)/vm$*.log $(VM_LOG_DIR)/vm$*.pcap


