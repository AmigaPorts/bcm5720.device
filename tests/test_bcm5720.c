/* SPDX-License-Identifier: MPL-2.0 */
#include "bcm5720.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Model {
    uint32_t registers[2][16384], config[64];
    uint64_t delay;
    unsigned writes, syncs;
    uint32_t fail_register;
    bool firmware_timeout, lock_timeout, corrupt_phy;
};

static uint32_t readRegister(void* context, unsigned bar, uint32_t offset)
{
    struct Model* model = context;

    assert(bar == 0 || bar == 2);
    assert(offset < 65536 && !(offset & 3));
    if (!bar && offset == model->fail_register) {
        return 2;
    }
    return model->registers[bar / 2][offset / 4];
}

static void writeRegister(void* context, unsigned bar, uint32_t offset, uint32_t value)
{
    struct Model* model = context;

    assert(bar == 0 || bar == 2);
    assert(offset < 65536 && !(offset & 3));
    ++model->writes;
    model->registers[bar / 2][offset / 4] = value;
    if (!bar && offset == 0x7020 && value == 2) {
        model->registers[0][offset / 4] = 0x200;
    }
    if (!bar && offset == 0x6804 && (value & 1) && !model->firmware_timeout) {
        model->registers[0][0x8b50 / 4] = 0xb49a89ab;
    }
    if (bar == 2 && offset >= 0x8400 && offset < 0x8420 && !model->lock_timeout) {
        model->registers[1][offset / 4 + 8] = value;
    }
    if (bar == 2 && offset >= 0x8420 && offset < 0x8440) {
        model->registers[1][offset / 4] = 0;
    }
    if (!bar && offset == 0x44c) {
        model->registers[0][offset / 4] =
            model->corrupt_phy ? 0x10000000 : ((value >> 16 & 31) == 0x19 ? 0x8707 : value & 0xffff);
    }
}

static uint32_t readConfig(void* context, uint8_t offset)
{
    return ((struct Model*)context)->config[offset / 4];
}

static void writeConfig(void* context, uint8_t offset, uint32_t value)
{
    ((struct Model*)context)->config[offset / 4] = value;
}

static void delay(void* context, uint32_t us)
{
    ((struct Model*)context)->delay += us;
}

static void syncMemory(void* context, uint32_t offset, uint32_t length, enum BcmSync reads)
{
    (void)reads;
    assert(offset <= BCM_DMA_SIZE && length <= BCM_DMA_SIZE - offset);
    ++((struct Model*)context)->syncs;
}

static void initialize(struct Bcm5720* nic, struct Model* model)
{
    memset(nic, 0, sizeof(*nic));
    memset(model, 0, sizeof(*model));
    nic->io = (struct BcmIo){model, readRegister, writeRegister, readConfig, writeConfig, delay, syncMemory};
    nic->dma = calloc(1, BCM_DMA_SIZE);
    assert(nic->dma);
    nic->bus_address = 0x12300000;
    model->config[1] = 6;
    model->registers[0][0x8c14 / 4] = 0x484b1098;
    model->registers[0][0x8c18 / 4] = 0x36a593b3;
}

int main(void)
{
    struct Bcm5720 nic;
    struct Model model;

    initialize(&nic, &model);
    model.registers[0][0x6800 / 4] = 0x480c0;
    model.registers[0][0x400 / 4] = 0x18000008;
    assert(bcmReset(&nic));
    assert(!memcmp(nic.mac, "\x10\x98\x36\xa5\x93\xb3", 6));
    assert((model.registers[0][0x6800 / 4] & 0x480c0) == 0x480c0);
    assert((model.registers[0][0x400 / 4] & 0x18000008) == 0x18000008);
    assert(bcmStart(&nic));
    assert(nic.link && nic.speed == 1000000000 && nic.full_duplex);
    assert(bcmLoad32(nic.dma + 4) == nic.bus_address + BCM_RX_BUFFERS);
    assert(bcmLoad32(nic.dma + 511 * 32 + 8) == (511 << 16 | BCM_BUFFER_SIZE));
    assert(model.registers[0][0x8114 / 4] == 0); // Unused transmit RCB is disabled, not initialized.
    assert(model.registers[0][0x8118 / 4] == 2);

    // A link transition asserts both link and error/attention in the status
    // block. It is not a DMA error. Real DMA/flow attentions must still fail.
    bcmStore32(nic.dma + BCM_STATUS, 7);
    model.registers[0][0x404 / 4] = 0x401000;
    model.registers[0][0x6810 / 4] = 0x03020000;
    assert(bcmReadStatus(&nic));
    model.registers[0][0x4c04 / 4] = 8;
    assert(!bcmReadStatus(&nic));
    model.registers[0][0x4c04 / 4] = 0;
    model.registers[0][0x3c48 / 4] = 0x20000;
    assert(!bcmReadStatus(&nic));
    model.registers[0][0x3c48 / 4] = 0;
    bcmStore32(nic.dma + BCM_STATUS, 0);
    nic.errors = 0;

    // A runt TX is padded with zeros, not stale bytes from a prior DMA.
    memset(nic.dma + BCM_TX_BUFFERS, 0xa5, BCM_BUFFER_SIZE);
    assert(bcmTransmit(&nic, 42));
    static const uint8_t length_flags[] = {4, 0, 60, 0};

    assert(!memcmp(nic.dma + BCM_TX_RING + 8, length_flags, 4));
    for (unsigned i = 42; i < 60; ++i) {
        assert(nic.dma[BCM_TX_BUFFERS + i] == 0);
    }
    bcmStore32(nic.dma + BCM_STATUS + 16, 1U << 16);
    assert(bcmReadStatus(&nic));
    assert(bcmTxCompleted(&nic) == 1);
    nic.tx_consumer = 1;
    assert(!bcmTransmit(&nic, 1519));
    assert(!bcmTransmit(&nic, 13));
    for (unsigned i = 0; i < 511; ++i) {
        assert(bcmTransmit(&nic, 1500));
    }
    assert(!bcmTransmit(&nic, 1500));
    bcmStore32(nic.dma + BCM_STATUS + 16, 0);
    assert(bcmReadStatus(&nic));
    assert(bcmTxCompleted(&nic) == 511);
    nic.tx_consumer = 0;
    bcmStore32(nic.dma + BCM_STATUS + 16, 513U << 16);
    assert(!bcmReadStatus(&nic));
    assert(nic.errors == 1);

    // A returned buffer can differ from the next producer slot. Its opaque
    // identity must survive recycling and wraparound without double ownership.
    uint8_t* bd = nic.dma + BCM_RETURN_RING;

    bcmStore32(bd + 8, 64);
    bcmStore32(bd + 28, 317);
    bcmStore32(nic.dma + BCM_STATUS + 16, 1);
    uint8_t* packet = NULL;

    assert(bcmReadStatus(&nic));
    assert(bcmReceive(&nic, &packet) == 60);
    assert(packet == nic.dma + BCM_RX_BUFFERS + 317 * BCM_BUFFER_SIZE);
    assert(bcmReleaseReceive(&nic));
    assert(bcmLoad32(nic.dma + 28) == 317);
    assert(bcmLoad32(nic.dma + 4) == nic.bus_address + BCM_RX_BUFFERS + 317 * BCM_BUFFER_SIZE);
    assert(bcmReceive(&nic, &packet) == -1);
    bd += 32;
    bcmStore32(bd + 8, 1523);
    bcmStore32(bd + 28, 1);
    bcmStore32(nic.dma + BCM_STATUS + 16, 2);
    assert(bcmReadStatus(&nic));
    assert(bcmReceive(&nic, &packet) == 0);
    assert(bcmReleaseReceive(&nic));
    bd += 32;
    bcmStore32(bd + 8, 64);
    bcmStore32(bd + 28, 512);
    bcmStore32(nic.dma + BCM_STATUS + 16, 3);
    assert(bcmReadStatus(&nic));
    assert(bcmReceive(&nic, &packet) == -2);
    assert(!bcmReleaseReceive(&nic));

    bcmStore32(nic.dma + BCM_STATUS, 1);
    bcmStore32(nic.dma + BCM_STATUS + 4, 0x57);
    bcmStore32(nic.dma + BCM_STATUS + 16, 0);
    assert(bcmInterrupt(&nic));
    assert(model.registers[0][0x204 / 4] == 1);
    assert(bcmReadStatus(&nic));
    bcmTxCompleted(&nic);
    bcmStore32(nic.dma + BCM_STATUS + 4, 0x58); // Later DMA update must not be acknowledged.
    bcmAcknowledge(&nic);
    assert(model.registers[0][0x204 / 4] == 0x57000000);
    model.fail_register = 0x4c00;
    assert(!bcmStop(&nic));
    assert(nic.engines && !nic.online);
    model.fail_register = 0;
    assert(bcmStop(&nic));
    assert(!nic.engines);
    free(nic.dma);

    initialize(&nic, &model);
    model.firmware_timeout = true;
    assert(!bcmReset(&nic));
    assert(model.delay >= 10000000 && model.delay < 12000000);
    free(nic.dma);
    initialize(&nic, &model);
    model.registers[1][0x4000 / 4] = 0x41504521;
    assert(!bcmReset(&nic)); // A present but unready management engine is not ignored.
    model.registers[1][0x400c / 4] = 0x100;
    nic.function = 1;
    assert(bcmFirmwareInit(&nic));
    model.lock_timeout = true;
    assert(!bcmFirmwareLock(&nic, 1));
    assert(model.registers[1][0x8404 / 4] == 2);
    assert(model.registers[1][0x8424 / 4] == 0);
    free(nic.dma);
    puts("PASS: BCM5720 reset/arbitration failures, DMA byte order, ring bounds/wrap, packet padding, receive "
         "recycling, interrupt tags, stop failures");
    return 0;
}
