# Sources and licensing

The SANA-II device and BCM5720 ring/PHY implementation are MPL-2.0.
Hardware definitions and initialization follow Broadcom's
[BCM571X/BCM5720 Programmer's Guide](https://docs.broadcom.com/doc/571X-5720-PG1XX),
document 571X-5720-PG102, principally chapters 4, 7, 11, 13 and 14.
No Broadcom/Linux GPL driver implementation is included.

`src/firmware.c` adapts the APE management-firmware arbitration and event
protocol from FreeBSD `sys/dev/bge/if_bge.c`, revision
`39a25aa8a736a827f7a99e682fdb1579af4e8df5`, under its original BSD-4-Clause
license. See `COPYING.BSD` and the retained notice in that source file.
This product includes software developed by Bill Paul.

The Amiga public SANA-II and PCI headers come from the
installed SDK and the existing independent `pcie.library` SDK respectively.
No Emu68 implementation headers or private hardware services are used.
