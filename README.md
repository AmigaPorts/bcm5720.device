# bcm5720.device

SANA-II Ethernet driver for the Broadcom BCM5720 (`14e4:165f`) on AmigaOS 3.x. Each PCI
function supplies one unit with a 1500-byte MTU and 10/100/1000 copper auto-negotiation.
Requires `pcie.library` 2.0 or later.

Install `bcm5720.device` in `DEVS:Networks/`. To enable DHCP with Roadshow, copy the
supplied `Storage/NetInterfaces/BCM5720` to `DEVS:NetInterfaces/`. It selects unit 0.

## Building

Use an `m68k-amigaos` cross-toolchain with the AmigaOS SDK, `sfdc`, CMake, Git and `xxd`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PWD/install" \
    -DM68K_CPU=custom -DM68K_FPU=custom -DM68K_CRT=custom
cmake --build build --parallel
cmake --build build --target install
```

The build produces `build/bcm5720.device` and its ROM embedding header,
`build/bcm5720.device.h`.

## License

MPL-2.0 with BSD-4-Clause firmware-arbitration routines. This product includes software
developed by Bill Paul. [Sources and notices](SOURCES.md).
