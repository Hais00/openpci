# OpenPCI

OpenPCI is the macOS DriverKit extension for supported external PCIe devices.
It manages exclusive device ownership, PCI configuration, BAR access, DMA and
interrupts. ReadyVMM communicates with the extension through IOKit using the
wire definitions in `include/extgpu/extgpu_driver_abi.h`. The client is built
inside [Ready](https://github.com/Hais00/ready).

## Build

Use full Xcode with the DriverKit SDK and Python 3.

```sh
python3 tools/build_driver.py --unsigned-build --build-root build/driver \
  --receipt build/driver/preflight.json
```

This compiles the installer app and its embedded extension. Activation requires
an appropriately signed app and extension, Apple entitlements, provisioning
profiles and user approval. The driver validates the matching Ready signing
identity for signed direct BAR operations.

## Development releases used by Ready

Ready checks this repository’s Releases page for a published
`OpenPCI-vMAJOR.MINOR.BUILD.zip` asset. Build the asset from a clean checkout of
the corresponding tag with `tools/build_release.py`. The tag sets and verifies
the same marketing version and build number in the installer and the DEXT.

```sh
python3 tools/build_release.py v1.30.92 --build-root /path/to/new/directory \
  --trusted-client-team TEAMID
```

Release builds use the third-party entitlement variant, so a client without a
`userclient-access` entitlement can open the driver. `--trusted-client-team`
admits clients signed with that Apple team's development profile and the
hypervisor entitlement, such as Ready's in-process engine (a Windows-layout
process whose profile grants cross-architecture support and so cannot carry
`userclient-access`). Every such client still has to answer the direct-BAR
challenge with Ready's signing key.

The ZIP contains the development-signed `OpenPCI.app`. Ready verifies the
GitHub asset digest and requests activation only after the user accepts.
Opening `OpenPCI.app` normally shows an English control panel with
**Install** and **Uninstall**. Ready invokes the command-line activation
entry point, so the control panel stays closed.
Ready’s development installer is gated on SIP being disabled. macOS still
controls whether the activation completes or requires approval.

## When the owner goes away

A client that ends while it still holds a function (its process died, or it
closed the connection without a release) no longer leaves that function
quarantined until the enclosure is power-cycled. While the PCI provider is
alive, the driver ends the ownership itself, in the order every warm release
uses: bus mastering off, interrupt sources drained, a function reset where the
device advertises one, the function proven quiet, every DMA region retired,
the claim closed. The generation changes and the next client can claim the
function at once (capability bit 46, `EXTGPU_CAP_OWNER_LOSS_RELEASE`).

The function is still quarantined when one of those steps cannot be proven,
during a cold or surprise removal session, and when an explicit release was
already under way. A device without a function reset is released quiet but not
reset: its internal state is left to the next owner's driver.

## Driver contract tests

Use CMake 3.24 or newer.

```sh
cmake -S . -B build/tests
cmake --build build/tests
ctest --test-dir build/tests --output-on-failure
```

## License

The extension and installer are available under the
[PolyForm Noncommercial License 1.0.0](LICENSE).
See [NOTICE](NOTICE) and [historical grants](LICENSES/History.md).
