# INE5424: communication between autonomous systems

A C++ communication library for autonomous vehicles, and the test that exercises
it. Five QEMU virtual machines stand for five vehicles, and a sixth for a
roadside unit, the RSU. Inside each vehicle, five POSIX processes stand for its
components, and the vehicle itself is a sixth process that talks on the same
API. Vehicles exchange raw Ethernet frames over a private virtual network, with
no IP configured in the guests. Inside a vehicle the components talk through
shared memory and have no socket at all: the vehicle process is the gateway, its
RCU, the one holding the raw socket, and carries frames between the shared
memory and the network. The application sees one API for both, and decides
nothing about the medium: a message names where it goes, and the library
decides from that address.

Every message is stamped with the time it was sent, by the library and never
by the application, on a clock every machine keeps synchronised to the RSU with
a simplified PTP. The clock lives in the guest's kernel, in a driver of ours,
`kernel/kernell_clock.c`: the kernel's own time plus an offset the PTP adjusts.

## Running everything

```sh
make
```

That compiles the library and the clock driver, runs the checks that need no
network, tests the driver inside one VM, boots the fleet and prints what the
clocks measured: each vehicle's round trip to the RSU, from the captures the
run produced; the one-way latency of a message between vehicles and inside one,
from the timestamps the library stamped; and the one-way delay each vehicle's
PTP measured against the RSU while it calibrated. It stops at the first failure.

The fleet test checks the run against the serial logs before it lets the build
pass: that the five machines booted the supplied real-time kernel, that all
twenty-five components came up and reported, that each of them heard every other
component, its siblings through shared memory and the remote ones through the
gateways of both vehicles, with no gap in the sequence it heard from any of them, and that each
vehicle reached the other four through its own end-point. The capture analysis
then checks that no frame addressed to its own vehicle ever went out on the
wire, that no agent stamped two frames with the same time, that no vehicle
sent anything before its clock was synchronised, that each vehicle's clock
typically agrees with the RSU's within the time a message takes to cross, and
that no more than one in twenty readings between vehicles arrives before the
time it was stamped with.

Other targets: `make app`, `make module`, `make image`, `make fleet`,
`make latency`, `make clean`.

### Requirements

`g++`, `make`, `qemu-system-x86`, `cpio`, `file`, and the **static** libc and
libstdc++. The guest has no dynamic loader, so the application is linked with
`-static`. Debian and Ubuntu ship the static libraries inside `libstdc++-*-dev`,
which comes with `g++`. Fedora and RHEL package them apart, as `glibc-static`
and `libstdc++-static`. Each build step checks what it needs and names the
missing package.

The clock driver is a kernel module for the VMs' kernel, so it is built against
that kernel's source, Linux 6.15.5 configured with the starter's
`kernel.config`. The first `make` fetches it into `build/linux-6.15.5` (a 140 MB
download from kernel.org, checked against its published SHA-256) and runs
`modules_prepare`, which builds the headers and tools a module needs and not the
kernel. That takes a few minutes, once: `make clean` keeps it. A tree prepared
elsewhere is used with `make KDIR=<dir>`.

Preparing it needs `curl`, `flex`, `bison`, `bc` and the libelf headers, and
`make` stops naming what is missing. Building the driver then prints eight
`WARNING: modpost: ... undefined!` lines, and that is expected: the kernel's
list of exported symbols, `Module.symvers`, only exists once the whole kernel is
built, so modpost cannot see them. The starter's kernel has module versioning
and signing off, so the kernel resolves those symbols when the driver loads, and
the clock test loads it inside a VM. Apart from that one download: no network
access, no root, no capture permissions.

## Layout

```
app/     the vehicle application: Vehicle, Component and its five roles, and the RSU
lib/     the communication library, built into build/lib/libvehicle.a; an
         application includes only lib/include/stack.h and links with -lvehicle
kernel/  the clock driver, a module the library loads into the guest's kernel
tests/   the fleet test, the unit tests, the clock driver's test and the capture analysis
scripts/ builds the initramfs the VMs boot and prepares the kernel source the driver
         needs; plot-rtt.py draws the report's RTT figure from the captures and is
         not part of make
doc/     one directory per delivery, each with its report, slides and diagrams
vm/      the starter archive supplied by the course, unmodified
```

## Tests

There are two kinds, and they have different rights over the library.

`tests/run-fleet.sh` is the acceptance test. It runs the application, and the
application only ever names its end-point. That includes the vehicle and the
RSU, which are agents like any other.

`tests/run-clock.sh` boots one VM whose program is `tests/clock-test.cpp`, since
the clock driver only exists inside a guest's kernel.

`tests/unit-tests.cpp` and `tests/analyze-capture.cpp` test the library itself,
so they do name the layers below. The unit tests build the real stack and
replace only the transport, so the code under test is the code the fleet runs.
The shared-memory bus is tested on its own, between real processes, since it
needs no network interface.
The analyser reads the wire format from the same declarations that write it, so
there is no second copy of the layout to drift.

## The supplied virtual machine

`vm/x86_64-starter/` is the course archive
`INE5424-x86_64-starter-6.15.5.tar.gz`, SHA-256
`624b80de99f57361cd3ce97e3c769ffaab41938ec6987923584bdd17f8f0d831`, published on
Moodle with Practical Class 1, unpacked and committed unchanged. Nothing in the
build produces it, so committing it is what lets a clone boot with no fetch step.
To check nothing was touched:

```sh
cd vm/x86_64-starter && sha256sum -c SHA256SUMS      # 13 files, all OK
```

The build never repacks that image. It writes a second cpio archive holding only
`/student/app` and the drivers, `/student/kernell_clock.ko` and `/student/kernell_gps.ko`, and concatenates the two, which is how the kernel expects an
initramfs to be extended: later entries replace earlier ones.

## Knobs

| Variable | Default | What it changes |
|---|---|---|
| `SO2_MCAST` | `239.5.4.24:15424` | the multicast group that stands in for the cable |
| `SO2_VM_COUNT` | `5` | vehicles in the fleet, from 2 to 16 |
| `SO2_TIMEOUT` | `180` | seconds a vehicle may take before the test fails |
| `KDIR` | `build/linux-6.15.5` | the kernel source the clock driver is built against |
| `SO2_ACCEL` | `kvm` when the machine has it, else `tcg` | QEMU accelerator |
| `SO2_CPU` | `host` under `kvm`, else `qemu64` | CPU model shown to the guest |
| `CXX` | `g++` | compiler for the guest application |
| `CXX_FOR_BUILD` | `$(CXX)` | compiler for the host-side tools |

`SO2_VM_COUNT` stops at those bounds because below two there is nobody to hear,
and the application records what it heard in a table sized for 16 vehicles.

Emulation is QEMU's own default, so without `SO2_ACCEL` the fleet would run
interpreted even on a host that can virtualise, and the latency measured would
be the emulator's. The fleet prints which accelerator it used.

Two groups on the same machine should pick different `SO2_MCAST` values, or
their buses merge.

Cross-compiling the guest from an ARM host:

```sh
make CXX=x86_64-linux-gnu-g++ CXX_FOR_BUILD=g++
```
