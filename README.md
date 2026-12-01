# INE5424: communication between autonomous systems

A C++ communication library for autonomous vehicles, and the test that exercises
it. Fifteen QEMU virtual machines stand for fifteen vehicles, four more for the
roadside units (RSUs) of the four quadrants of the map, and one for the central
RSU they take their time from. Inside each vehicle, five POSIX processes stand
for its components, and a sixth, the RCU, is the vehicle's gateway: the one
process holding the raw socket. Components talk through shared memory and have
no socket at all; the gateway carries frames between the shared memory and the
network. Vehicles exchange raw Ethernet frames, always to `ff:ff:ff:ff:ff:ff`,
over a private virtual network, with no IP configured in the guests.

Every agent, component, RCU or RSU, uses the same API and the same stack. A
message names where it goes, and the library decides the medium from that
address alone.

Every message carries, stamped by the library, the time it was sent and where
its machine was. The time comes from a simplified PTP that keeps each machine's
clock synchronised to its RSU, on a clock kept by a driver of ours,
`kernel/kernell_clock.c`. The position comes from a second driver,
`kernel/kernell_gps.c`, which drives the vehicle across a 1000 m grid and
returns its `(x, y)` in metres. A receiver works out the sender's quadrant from
that position and drops frames from other quadrants: that is the collision
domain.

Agents interact by Interest and Response. An agent that wants a datum sends an
Interest naming its TEDS type and a period; every agent that makes that type
answers with a Response on that period, on its own thread, until the interest
stops being repeated. The type is the port of the logical address, so only
those who want or make a type receive its frames. An Interest addressed to the
vehicle's own MAC, and the Responses to it, never leave the vehicle; the
battery voltage is asked for that way. A producer answers at the greatest
common divisor of its consumers' periods, and each consumer drops what comes
sooner than it asked for.

Each process calls `init()` once before talking. It brings the stack up in
order: the raw socket and the PTP on the machines that have them, then it waits
for the clock, then it reads the GPS, and only then returns.

## Running everything

```sh
make
```

That compiles the library and both drivers, runs the checks that need no
network, tests each driver inside one VM, boots the fleet and prints what it
measured: each vehicle's round trip to its RSU, from the captures the run
produced; the one-way latency of a Response between vehicles and inside one,
from the timestamps the library stamped; and the one-way delay each vehicle's
PTP measured while it calibrated. It stops at the first failure.

The fleet test checks the serial logs before it lets the build pass: that every
component came up and heard exactly the components it shared a quadrant with
(the battery voltage only from its own vehicle's ECU),
with the right origin, nothing from another quadrant, and never faster than the
period it asked for; that each RCU and RSU heard only its quadrant; that the
vehicle that drives from one quadrant into another was heard in both; and that
every vehicle took its time from the RSU of its quadrant, and every RSU from the
central one. The capture analysis then checks that every frame went to
broadcast, that every Interest and Response went to its type's port, that no
frame for its own vehicle left it, that no agent stamped two frames with the
same time, that no vehicle sent anything before its clock was synchronised, and
that each vehicle's clock typically agrees with its RSU's within the time a
message takes to cross.

Other targets: `make app`, `make module`, `make image`, `make fleet`,
`make simulation`, `make latency`, `make clean`.

## Mobility and realistic simulation

The fleet above stands still, or drives one fixed route. With `so2.trace=1` on
the kernel command line every vehicle instead follows the path the Artery V2X
simulation recorded for it ([AutoX, LISHA](https://lisha.ufsc.br/AutoX+-+Artery+V2X+Simulations):
15 vehicles, 10 Hz, one hour, SUMO mobility under OMNeT++/Artery). Vehicle N of
the fleet is the dataset's vehicle N-1.

```sh
make simulation     # boots the fleet on the traces and checks the hand-overs
```

- **Data.** `app/dataset/vehicle_0.csv` to `_14.csv` are 30 s of the dataset, rows
  untouched (`timestamp,id,lat,lon,alt,x,y,z,speed,heading,yawrate,acceleration`),
  packed into the image under `/student`. `scripts/extract-trace.sh` cuts another
  stretch from the full download (`DatasetReader.tar.xz`, linked from the page above).
  The default stretch is one where 14 of the 15 vehicles cross a quadrant boundary.
- **Space.** The recorded map is about 380 m wide and the grid is 1000 m, so
  `Trace::OFFSET` (`app/trace.h`) moves the map's middle onto the grid's. The four
  quadrants then cut the city in four, and the traffic crosses between them.
- **Replay.** The gateway reads the trace and, every 100 ms, puts the VM there with
  `GPS::place()`, a new call of the GPS driver (`KERNELL_GPS_SET`). Every process of
  the vehicle reads the same position, as before.
- **Leaving a group, joining another.** Nothing special is asked of the application.
  The PTP of a vehicle whose GPS quadrant is not the one it holds a key for sends
  JOIN, and the new quadrant's RSU answers with its key under the fleet's secret;
  the vehicle can authenticate there from then on.
- **Interests follow the key.** The agents of the new quadrant never heard the
  vehicle's interests, and the next scheduled renewal could be a second away. A
  `Smart_Data` watches the quadrant's key (shared by the vehicle's processes through
  the local bus) and, when it changes, repeats all its interests at once, within
  `KEY_POLL_MS` (50 ms).
- **CSVs to compare.** `make simulation` also runs `tests/compare-traces.cpp`, which
  writes, per vehicle, in `logs/simulation/`: `output-vehicle_N.csv` (row, time and
  the position the GPS answered, next to the dataset's row) and `heard-vehicle_N.csv`
  (each message the vehicle received: the time and place the sender's library
  stamped on it, next to where the dataset has the sender then). It fails if a
  GPS reading differs from the dataset or a message carries a position the sender's
  trace was not at (within one 100 ms row). Both times it compares are the sender's,
  so it shows that every message leaves stamped with where its sender really was and
  arrives with that header intact; it does not measure delivery delay nor count lost
  messages. The delay between vehicles is the one-way latency the fleet reports, on the
  synchronised clocks.
- **Check.** `tests/run-simulation.sh` compares the quadrants each vehicle drove
  through with what its CSV says, requires the key of every quadrant entered, and
  requires its components to have heard vehicles that were in that quadrant, which
  only happens if the interests got there.

To compare a run with the simulator, the per-vehicle logs carry
`TRACE vm=N t_ms=... quad A -> B` at each crossing.

### Requirements

`g++`, `make`, `qemu-system-x86`, `cpio`, `file`, and the **static** libc and
libstdc++. The guest has no dynamic loader, so the application is linked with
`-static`. Debian and Ubuntu ship the static libraries inside `libstdc++-*-dev`,
which comes with `g++`. Fedora and RHEL package them apart, as `glibc-static`
and `libstdc++-static`. Each build step checks what it needs and names the
missing package.

The drivers are kernel modules for the VMs' kernel, so they are built against
that kernel's source, Linux 6.15.5 configured with the starter's
`kernel.config`. The first `make` fetches it into `build/linux-6.15.5` (a 140 MB
download from kernel.org, checked against its published SHA-256) and runs
`modules_prepare`, which builds the headers and tools a module needs and not the
kernel. That takes a few minutes, once: `make clean` keeps it. A tree prepared
elsewhere is used with `make KDIR=<dir>`.

Preparing it needs `curl`, `flex`, `bison`, `bc` and the libelf headers, and
`make` stops naming what is missing. Building the drivers then prints
`WARNING: modpost: ... undefined!` lines, and that is expected: the kernel's
list of exported symbols, `Module.symvers`, only exists once the whole kernel is
built, so modpost cannot see them. The starter's kernel has module versioning
and signing off, so the kernel resolves those symbols when a driver loads, and
the driver tests load them inside a VM. Apart from that one download: no network
access, no root, no capture permissions.

## Layout

```
app/     the application: the vehicle with its five components and its RCU, the
         RSUs and the central RSU
lib/     the communication library, built into build/lib/libvehicle.a; an
         application includes only lib/include/stack.h and links with -lvehicle
kernel/  the clock and GPS drivers, modules the library loads into the guest's kernel
tests/   the fleet test, the unit tests, the drivers' tests and the capture analysis
scripts/ builds the initramfs the VMs boot and prepares the kernel source the drivers need
doc/     one directory per delivery
vm/      the starter archive supplied by the course, unmodified
```

## Tests

There are two kinds, and they have different rights over the library.

`tests/run-fleet.sh` is the acceptance test. It runs the application, which
uses only what `stack.h` gives it: `init()`, `protocol()` and `local()`, its
Agents, `Message`, and the TEDS types. The RCU and the RSUs are agents like any
other.

`tests/run-clock.sh` and `tests/run-gps.sh` boot one VM each, whose program is
`tests/clock-test.cpp` or `tests/gps-test.cpp`, since the drivers only exist
inside a guest's kernel.

`tests/unit-tests.cpp` and `tests/analyze-capture.cpp` test the library itself,
so they do name the layers below. The unit tests build the real stack and
replace only the transport, and the VM's clock and GPS with the host's, so the
code under test is the code the fleet runs. The shared-memory bus is tested
between real processes. The analyser reads the wire format from the same
declarations that write it, so there is no second copy of the layout to drift.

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
`/student/app` and the drivers, `/student/kernell_clock.ko` and
`/student/kernell_gps.ko`, and concatenates the two, which is how the kernel
expects an initramfs to be extended: later entries replace earlier ones.

## Knobs

| Variable | Default | What it changes |
|---|---|---|
| `SO2_MCAST` | `239.5.4.24:15424` | the multicast group that stands in for the cable |
| `SO2_VM_COUNT` | `15` | vehicles in the fleet, from 2 to 15 |
| `SO2_QUADRANTS` | `1 1 2 3 3 4 1 2 3 4 1 2 3 4 1 2` | the quadrant each vehicle stays in |
| `SO2_ROUTE` | `15:250,250,750,250,3000` | the vehicle that drives, `vehicle:x0,y0,x1,y1,accel` in metres and mm/s²; empty for none |
| `SO2_TIMEOUT` | `180` | seconds a vehicle may take before the test fails |
| `KDIR` | `build/linux-6.15.5` | the kernel source the drivers are built against |
| `SO2_ACCEL` | `kvm` when the machine has it, else `tcg` | QEMU accelerator |
| `SO2_CPU` | `host` under `kvm`, else `qemu64` | CPU model shown to the guest |
| `CXX` | `g++` | compiler for the guest application |
| `CXX_FOR_BUILD` | `$(CXX)` | compiler for the host-side tools |

With fewer vehicles, `SO2_ROUTE` has to name one of them, as in
`SO2_VM_COUNT=8 SO2_ROUTE=8:250,250,750,250,3000 make`.

Emulation is QEMU's own default, so without `SO2_ACCEL` the fleet would run
interpreted even on a host that can virtualise, and the latency measured would
be the emulator's. The fleet prints which accelerator it used.

Two groups on the same machine should pick different `SO2_MCAST` values, or
their buses merge.

Cross-compiling the guest from an ARM host:

```sh
make CXX=x86_64-linux-gnu-g++ CXX_FOR_BUILD=g++
```
