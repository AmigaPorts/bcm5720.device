/*-
 * SPDX-License-Identifier: BSD-4-Clause
 *
 * Copyright (c) 2001 Wind River Systems
 * Copyright (c) 1997, 1998, 1999, 2001
 *	Bill Paul <wpaul@windriver.com>.  All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. All advertising materials mentioning features or use of this software
 *    must display the following acknowledgement:
 *	This product includes software developed by Bill Paul.
 * 4. Neither the name of the author nor the names of any co-contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY Bill Paul AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL Bill Paul OR THE VOICES IN HIS HEAD
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

// APE protocol adapted from FreeBSD; exact revision in SOURCES.md.
#include "bcm5720.h"

static uint32_t readApe(struct Bcm5720* nic, unsigned offset)
{
    return nic->io.read(nic->io.context, 2, offset);
}

static void writeApe(struct Bcm5720* nic, unsigned offset, uint32_t value)
{
    nic->io.write(nic->io.context, 2, offset, value);
}

static uint32_t lockBit(struct Bcm5720* nic, unsigned lock)
{
    return (lock == 0 || lock == 2 || lock == 3 || lock == 5 || !nic->function) ? 0x1000 : 1U << nic->function;
}

bool bcmFirmwareLock(struct Bcm5720* nic, unsigned lock)
{
    if (!nic->ape) {
        return true;
    }
    uint32_t bit = lockBit(nic, lock);

    writeApe(nic, 0x8400 + lock * 4, bit);
    for (unsigned i = 0; i < 1000; ++i) {
        if (readApe(nic, 0x8420 + lock * 4) == bit) {
            return true;
        }
        nic->io.delay(nic->io.context, 1000);
    }
    writeApe(nic, 0x8420 + lock * 4, bit);
    nic->error = "management firmware lock timeout";
    return false;
}

void bcmFirmwareUnlock(struct Bcm5720* nic, unsigned lock)
{
    if (nic->ape) {
        writeApe(nic, 0x8420 + lock * 4, lockBit(nic, lock));
    }
}

bool bcmFirmwareInit(struct Bcm5720* nic)
{
    static const unsigned phy_locks[] = {0, 2, 3, 5};

    if (nic->function >= 4) {
        return false;
    }
    nic->phy_lock = phy_locks[nic->function];
    nic->ape = readApe(nic, 0x4000) == 0x41504521;
    if (nic->ape && !(readApe(nic, 0x400c) & 0x100)) {
        nic->error = "management firmware not ready";
        return false;
    }
    // Release only this PCI function's stale requests, never another host's lock.
    if (nic->ape) {
        const unsigned locks[] = {nic->phy_lock, 1, 4, 7};

        for (unsigned i = 0; i < sizeof(locks) / sizeof(*locks); ++i) {
            writeApe(nic, 0x8420 + locks[i] * 4, lockBit(nic, locks[i]));
        }
    }
    return true;
}

bool bcmFirmwareState(struct Bcm5720* nic, bool start)
{
    if (!nic->ape) {
        return true;
    }
    if (start) {
        uint32_t count = readApe(nic, 0x4200) == 0x484f5354 ? readApe(nic, 0x4208) + 1 : 0;

        writeApe(nic, 0x4200, 0x484f5354);
        writeApe(nic, 0x4204, 0x20);
        writeApe(nic, 0x4208, count);
        // No assigned Amiga OS identifier. Do not claim to be FreeBSD/Linux.
        writeApe(nic, 0x420c, 0x00010000);
        writeApe(nic, 0x4210, 0); // This driver uses the PHY arbitration locks.
        writeApe(nic, 0x4214, 0); // No heartbeat protocol advertised.
    }
    writeApe(nic, 0x421c, start ? 1 : 2);
    for (unsigned i = 0; i < 100; ++i) {
        if (!bcmFirmwareLock(nic, 4)) {
            return false;
        }
        if (!(readApe(nic, 0x4300) & 0x80000000U)) {
            writeApe(nic, 0x4300, 0x80000510U | (start ? 0x10000 : 0x20000));
            bcmFirmwareUnlock(nic, 4);
            writeApe(nic, 0xc, 1);
            return true;
        }
        bcmFirmwareUnlock(nic, 4);
        nic->io.delay(nic->io.context, 1000);
    }
    nic->error = "management firmware event timeout";
    return false;
}
