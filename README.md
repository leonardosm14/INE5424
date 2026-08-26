# INE5424 — P1: communication between autonomous systems

A C++ communication library for autonomous vehicles and the test that exercises
it: five QEMU virtual machines, each modelling a vehicle, each running five
POSIX processes that model its components, exchanging raw Ethernet frames over a
private virtual network with no IP inside the guests.

## Running everything

```sh
make
```

That compiles the library, runs the checks that need no network, boots the fleet,
asserts that every component heard every remote component with no gap in the
sequence it heard from each of them and that every vehicle reached the other
four through its own end-point, and prints the latency measured from the
captures the run produced. It fails if anything fails.

Requirements on the evaluating machine: `g++`, `make`, `qemu-system-x86`, `cpio`,
`file`, and the **static** libc and libstdc++ — the guest has no dynamic loader,
so the application is linked with `-static`. Debian and Ubuntu ship those inside
`libstdc++-*-dev`, which comes with `g++`; Fedora and RHEL package them apart, as
`glibc-static` and `libstdc++-static`. The build checks for them before compiling
and says so. Nothing else — no network access, no root, no capture permissions.

Other targets: `make app`, `make image`, `make fleet`, `make latency`, `make clean`.

## Layout

```
app/     the vehicle application: Vehicle, Component and its five roles
lib/     the communication library; an application includes only lib/include/stack.h
tests/   the fleet test, the unit tests and the capture analysis
scripts/ builds the initramfs the VMs boot
doc/     the report, the diagrams it carries, and the slides
vm/      the starter archive supplied by the course, unmodified
```

There are two kinds of test, and they have different rights over the library.
`tests/run-fleet.sh` is the acceptance test: it runs the application, and the
application - the vehicle included, since it is an agent of its own - only ever
names its end-point. `tests/unit-tests.cpp` and `tests/analyze-capture.cpp` are
tests of the library itself, so they do name the layers below. The unit tests
build the real stack and replace only the wire, so no layer of the library has a
stand-in; the analyser reads the wire format from the same declarations that
write it, instead of a second copy of it.

## The supplied virtual machine

`vm/x86_64-starter/` is the course archive `INE5424-x86_64-starter-6.15.5.tar.gz`,
SHA-256 `624b80de99f57361cd3ce97e3c769ffaab41938ec6987923584bdd17f8f0d831`,
published on Moodle with Practical Class 1, unpacked and committed unchanged. The
build has no rule that produces it, so committing it is what lets a clone boot
with no fetch step and no network. It answers for itself:

```sh
cd vm/x86_64-starter && sha256sum -c SHA256SUMS      # 13 files, all OK
```

The build never repacks that image. It writes a second cpio archive holding only
`/student/app` and concatenates the two, which is how the kernel expects an
initramfs to be extended: later entries replace earlier ones.

## Knobs

| Variable | Default | What it changes |
|---|---|---|
| `SO2_MCAST` | `239.5.4.24:15424` | the multicast group that emulates the cable |
| `SO2_VM_COUNT` | `5` | vehicles in the fleet, from 2 to 16: the assertions are about vehicles hearing each other, and the application records up to 16 |
| `SO2_TIMEOUT` | `180` | seconds a vehicle may take before the test fails |
| `SO2_ACCEL` | `kvm` when the machine has it, else `tcg` | QEMU accelerator. Emulation is QEMU's own default, so without this the fleet would be interpreted even on a host that can virtualise |
| `SO2_CPU` | `host` under `kvm`, else `qemu64` | CPU model shown to the guest. QEMU's default advertises nested virtualisation, which no guest here uses and no host has to spare |
| `CXX` | `g++` | compiler for the guest application |
| `CXX_FOR_BUILD` | `$(CXX)` | compiler for the host-side tools |

Two groups running on the same machine should use different `SO2_MCAST` values,
or their buses merge.

Cross-compiling the guest from an ARM host:

```sh
make CXX=x86_64-linux-gnu-g++ CXX_FOR_BUILD=g++
```
