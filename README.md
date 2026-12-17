# OpenPCI

OpenPCI is a macOS DriverKit extension (DEXT) that gives a user-space client
exclusive, checked access to a GPU in an external PCIe enclosure. It provides
the PCI transport: device ownership, configuration space, BARs, DMA,
interrupts and reset. It contains no GPU driver. Initializing and programming
the device is the job of the client application.

The repository holds the extension, the installer app that embeds it, the
public interface headers, the build tools and the driver policy tests.

## Supported devices

The extension matches by PCI class, not by vendor or device ID:

| Function | Role |
| --- | --- |
| Display controller (class `0x03`) | The device a client claims |
| HD Audio controller (class `0x0403`, function 1) | Companion of the display function, used only for a group release |
| PCI-to-PCI bridge (class `0x0604`) | Link speed and ASPM setup of a GPU's integrated switch |

Every function must be tunneled (Thunderbolt or USB4). Internal PCIe devices
are refused.

## Requirements

- A Mac with Apple silicon and macOS 26.2 or later.
- To build: full Xcode with the DriverKit SDK, Python 3, and at least 2 GiB of
  free space at the build root.
- To run the tests: CMake 3.24 or newer.

## Build

Compile without signing:

```sh
python3 tools/build_driver.py --unsigned-build --build-root build/driver \
  --receipt build/driver/preflight.json
```

This builds `OpenPCI.app` and its embedded `org.openpci.driver.dext`. An
unsigned product cannot be activated. The other modes are:

| Option | Result |
| --- | --- |
| `--preflight` | Reports the toolchain, signing identities and profiles. Builds nothing. |
| `--development-build` | Ad-hoc signed app and extension for a development Mac |
| `--signed-build` | Signed with `--team-id`, `--identity`, `--app-profile` and `--driver-profile` |
| `--driver-only` | Builds the extension without the installer app |
| `--experimental-render-notify32` | Adds an untested register write path for render clients. Off by default. |
| `--plan` | Prints the Xcode command and stops |

`--allow-any-userclient-variant` selects entitlements that let an application
without a `userclient-access` entitlement for `org.openpci.driver` open the
driver. `--trusted-client-team TEAMID` also admits clients signed for that
Apple team that hold the hypervisor entitlement. The build tools never install
or activate an extension and never change security settings.

## Install

Open `OpenPCI.app` from `/Applications` and choose **Install** or
**Uninstall**. The same requests are available on the command line:

```sh
/Applications/OpenPCI.app/Contents/MacOS/OpenPCI --activate-driver
/Applications/OpenPCI.app/Contents/MacOS/OpenPCI --deactivate-driver
```

Each command prints one JSON object per state change and exits with 0
(completed), 1 (failed), 4 (restart required) or 5 (no result in 90 seconds,
for example while waiting for approval). macOS decides whether the extension
may load and asks the user to approve it.

A production installation needs Apple's DriverKit entitlements, provisioning
profiles and a matching signing identity. macOS loads an ad-hoc signed build
only on a Mac set up for driver development, with System Integrity Protection
disabled.

## Client interface

A client uses IOKit: it matches the `VFIOUserPCIDriver` service, opens a user
client and calls numbered selectors. The public headers are:

| Header | Contents |
| --- | --- |
| [`extgpu_driver_abi.h`](include/extgpu/extgpu_driver_abi.h) | Selectors, capability bits, memory types, limits |
| [`private_mmio_window.h`](include/extgpu/private_mmio_window.h) | Shared request window for register access |
| [`private_mmio_ring.h`](include/extgpu/private_mmio_ring.h) | Shared ring for register writes |
| [`private_irq_mailbox.h`](include/extgpu/private_irq_mailbox.h) | Shared interrupt mailbox |
| [`render_client.h`](include/extgpu/render_client.h) | Optional render client connections |

A session normally goes through these steps:

1. `QUERY_PROTOCOL` checks the ABI version and returns the device generation
   and the capability bits. It comes before every other operation.
2. `CLAIM` takes exclusive ownership of the function.
3. The client maps BARs, registers DMA memory and sets up interrupts.
4. A release selector ends the ownership. The generation changes and the
   client must query again.

Capability bits state which operations a build implements. They do not state
that an operation was tested on a given GPU. A client should check the bit of
every optional operation it uses.

Group release, BAR restore, dynamic DMA and the shared register and interrupt
pages require the `com.apple.security.hypervisor` entitlement. A client that
maps BARs and later releases the function explicitly must also answer a
one-time challenge, signed with the Ed25519 key whose public half is compiled
into the driver.

### Render client connections

Protocol 1.31 adds optional connections for processes that work under the
owner, described in [`render_client.h`](include/extgpu/render_client.h)
(selectors 54 to 60, capability bit 47). The owner enables them and authorizes
each one. Such a connection has no claim on the device, no BAR mapping and no
DMA budget. It reports progress to the owner through a sequence number and can
map a read-only status page. The driver revokes all of them before the owner
releases, resets or reconfigures the device, and when the owner goes away.

The build option `--experimental-render-notify32` also lets an authorized
connection trigger one register write chosen by the owner (capability bit 48).
It is off by default and not part of the published releases.

These connections compile and pass the policy tests. They have not been tested
on hardware. A client that does not enable them sees no change in behavior.

## Safety model

- **One owner.** One connection at a time can claim a function. Every request
  is checked against the owner and the current generation.
- **Registers.** Register access through a selector is checked against the BAR
  type, size and alignment. Configuration writes are limited to the Memory
  Space and Bus Master command bits. The one exception is the mailbox
  transaction that reads an NVIDIA GPU's identifier, for an authenticated owner.
- **DMA.** Only memory that the owner registered or allocated is mapped for the
  device, in up to 4096 regions and within a byte budget (512 MiB by default,
  adjustable before the first DMA request).
- **Release.** After the device was used, ownership ends only once bus
  mastering is off, the interrupt sources are drained and every DMA region is
  retired. The release methods cover a function reset, a group reset of the
  display and audio functions, and a group release without a bus reset for GPUs
  whose link does not survive one.
- **Owner loss.** When the owner's process dies or closes its connection
  without a release, the driver performs that sequence itself, and the next
  client can claim the function.
- **Quarantine.** If a step of the release cannot be proven, the function is
  quarantined: it stays unavailable instead of being handed to another client
  while it may still reach host memory. Power-cycle the enclosure to recover.

## Limits

- A BAR mapped into a client is accessed directly. The driver cannot check or
  revoke individual accesses through that mapping.
- The driver cannot detect a BAR resize or power transition made by the host
  outside its own interface.
- A GPU that does not advertise a function reset is released quiet but not
  reset. Its internal state is left to the next client.
- macOS keeps the old driver process after an upgrade until that process ends.
  Ending it can drop a GPU off the bus until its enclosure is power-cycled.

## Tests

The tests exercise the driver's ownership, DMA, interrupt, recovery, render
client and shared memory policies on the CPU. They need no GPU and do not load the extension.

```sh
cmake -S . -B build/tests
cmake --build build/tests
ctest --test-dir build/tests --output-on-failure
python3 tests/driver_build_workflow.py
python3 tools/generate_driver_configuration.py --check
```

## Releases

Development builds are published as pre-releases on the
[Releases page](https://github.com/Hais00/openpci/releases). Each has one
asset named `OpenPCI-vMAJOR.MINOR.BUILD.zip` containing `OpenPCI.app`, with the
same version in the app and the extension. The asset is ad-hoc signed and built
with `--allow-any-userclient-variant`.

To build one, check out its tag without local changes and run:

```sh
python3 tools/build_release.py vMAJOR.MINOR.BUILD --build-root /path/to/new/directory \
  --trusted-client-team TEAMID
```

## License

The extension and installer are available under the
[PolyForm Noncommercial License 1.0.0](LICENSE).
See [NOTICE](NOTICE) and [historical grants](LICENSES/History.md).
