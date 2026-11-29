/* SPDX-License-Identifier: MPL-2.0
 * BCM5720 transport, from Broadcom 571X-5720-PG102, chapters 4, 7, 11, 13, 14.
 * All host addresses are supplied by the public PCI allocator, not discovered
 * here. This file contains no Amiga or Emu68 implementation dependencies.
 */
#include "bcm5720.h"

enum {
    HOST_CONTROL = 0x68,
    DMA_CONTROL = 0x6c,
    PCI_STATE = 0x70,
    WINDOW = 0x7c,
    IRQ_MAILBOX = 0x204,
    RX_PRODUCER = 0x26c,
    RX_CONSUMER = 0x284,
    TX_PRODUCER = 0x304,
    MAC_MODE = 0x400,
    MAC_STATUS = 0x404,
    MAC_EVENT = 0x408,
    LED_CONTROL = 0x40c,
    MAC_HIGH = 0x410,
    MAC_LOW = 0x414,
    BACKOFF = 0x438,
    MTU = 0x43c,
    MII_COMMAND = 0x44c,
    MII_STATUS = 0x450,
    MII_MODE = 0x454,
    TX_MODE = 0x45c,
    TX_LENGTHS = 0x464,
    RX_MODE = 0x468,
    MULTICAST = 0x470,
    RX_RULES = 0x500,
    RX_LOW_FRAMES = 0x504,
    SEND_INIT = 0xc00,
    SEND_COMPLETE = 0x1000,
    SEND_SELECT = 0x1400,
    SEND_BD_INIT = 0x1800,
    SEND_BD_COMPLETE = 0x1c00,
    RX_LIST = 0x2000,
    RX_DATA_INIT = 0x2400,
    RX_RCB = 0x2450,
    RX_DATA_COMPLETE = 0x2800,
    RX_BD_INIT = 0x2c00,
    RX_BD_COMPLETE = 0x3000,
    COALESCE = 0x3c00,
    ARBITER = 0x4000,
    BUFFER_MODE = 0x4400,
    READ_DMA = 0x4800,
    WRITE_DMA = 0x4c00,
    QUEUE_RESET = 0x5c00,
    GENERAL_MODE = 0x6800,
    RESET = 0x6804,
    LOCAL_CONTROL = 0x6808,
    FASTBOOT = 0x6894,
    NVRAM_LOCK = 0x7020,
    SRAM = 0x8000
};

uint32_t bcmRead(struct Bcm5720* nic, uint32_t offset)
{
    return nic->io.read(nic->io.context, 0, offset);
}

void bcmWrite(struct Bcm5720* nic, uint32_t offset, uint32_t value)
{
    nic->io.write(nic->io.context, 0, offset, value);
}

bool bcmWait(struct Bcm5720* nic, uint32_t offset, uint32_t mask, uint32_t value, unsigned milliseconds)
{
    for (unsigned i = 0;; ++i) {
        if ((bcmRead(nic, offset) & mask) == value) {
            return true;
        }
        if (i == milliseconds) {
            return false;
        }
        nic->io.delay(nic->io.context, 1000);
    }
}

static void setBits(struct Bcm5720* nic, unsigned reg, uint32_t bits)
{
    bcmWrite(nic, reg, bcmRead(nic, reg) | bits);
}

static void clearBits(struct Bcm5720* nic, unsigned reg, uint32_t bits)
{
    bcmWrite(nic, reg, bcmRead(nic, reg) & ~bits);
}

bool bcmReset(struct Bcm5720* nic)
{
    nic->error = "firmware arbitration";
    if (!bcmFirmwareInit(nic)) {
        return false;
    }
    // MMIO is accessed through pci_inl/outl, so use little-endian host access
    // even though the client CPU is 68k. DMA control is separately configured.
    nic->io.configWrite(nic->io.context, HOST_CONTROL, 0x9a);
    nic->io.configWrite(nic->io.context, WINDOW, 0);
    uint32_t mac_mode = bcmRead(nic, MAC_MODE) & 0x1800000e;
    uint32_t bmc_mode = bcmRead(nic, GENERAL_MODE) & 0x480c0;
    uint32_t pci_state = nic->io.configRead(nic->io.context, PCI_STATE);
    uint32_t command = nic->io.configRead(nic->io.context, 4) & 0xffff;

    bcmWrite(nic, NVRAM_LOCK, 2);
    if (!bcmWait(nic, NVRAM_LOCK, 0x200, 0x200, 200)) {
        bcmWrite(nic, NVRAM_LOCK, 0x20);
        nic->error = "NVRAM arbitration timeout";
        return false;
    }
    if (!bcmFirmwareLock(nic, 1)) {
        bcmWrite(nic, NVRAM_LOCK, 0x20);
        return false;
    }
    bcmWrite(nic, FASTBOOT, 0);
    bcmWrite(nic, ARBITER, 2);
    bcmWrite(nic, SRAM + 0xb50, 0x4b657654);
    bcmWrite(nic, RESET, 0x20000000);
    bcmWrite(nic, RESET, 0x20000001 | (65 << 1));
    nic->io.delay(nic->io.context, 100000);
    nic->io.configWrite(nic->io.context, HOST_CONTROL, 0x9a);
    nic->io.configWrite(nic->io.context, PCI_STATE, pci_state | (nic->ape ? 0x70000 : 0));
    nic->io.configWrite(nic->io.context, 4, command);
    nic->io.configWrite(nic->io.context, WINDOW, 0);
    bcmWrite(nic, ARBITER, 2);
    bcmWrite(nic, GENERAL_MODE, bmc_mode | 0x34);
    bcmWrite(nic, MAC_MODE, (bcmRead(nic, MAC_MODE) & ~0x1800000eU) | mac_mode);
    nic->io.delay(nic->io.context, 40);
    bcmFirmwareUnlock(nic, 1);
    nic->error = "boot firmware timeout";
    bool boot_ready = bcmWait(nic, SRAM + 0xb50, UINT32_MAX, 0xb49a89ab, 10000);

    bcmWrite(nic, NVRAM_LOCK, 0x20);
    if (!boot_ready) {
        return false;
    }
    clearBits(nic, 0x3624, 0x80000000);
    bcmWrite(nic, NVRAM_LOCK, 0x20);
    uint32_t high = bcmRead(nic, SRAM + 0xc14), low = bcmRead(nic, SRAM + 0xc18);

    nic->error = "factory MAC mailbox";
    if ((high >> 16) != 0x484b) {
        return false;
    }
    nic->mac[0] = high >> 8;
    nic->mac[1] = high;
    for (unsigned i = 0; i < 4; ++i) {
        nic->mac[i + 2] = low >> (24 - 8 * i);
    }
    nic->phy = nic->function + 1;
    bcmWrite(nic, MII_MODE, 0xc0000); // Software MDIO, no competing autopoll.
    nic->io.delay(nic->io.context, 80);
    return bcmSetAddress(nic, nic->mac);
}

static bool phyAccess(struct Bcm5720* nic, unsigned reg, uint16_t* value, bool write)
{
    if (!bcmFirmwareLock(nic, nic->phy_lock)) {
        return false;
    }
    bcmWrite(nic, MII_COMMAND,
        0x20000000 | (write ? 0x04000000 : 0x08000000) | nic->phy << 21 | reg << 16 | (write ? *value : 0));
    bool done = bcmWait(nic, MII_COMMAND, 0x20000000, 0, 100);

    nic->io.delay(nic->io.context, 5);
    uint32_t result = bcmRead(nic, MII_COMMAND);

    bcmFirmwareUnlock(nic, nic->phy_lock);
    if (!done || (result & 0x10000000)) {
        nic->error = "PHY access";
        return false;
    }
    *value = result;
    return true;
}

bool bcmUpdateLink(struct Bcm5720* nic)
{
    uint16_t status = 0;

    if (!phyAccess(nic, 0x19, &status, false)) {
        return false;
    }
    unsigned mode = (status >> 8) & 7;

    nic->link = (status & 4) && mode && mode != 4;
    nic->speed = !nic->link ? 0 : mode >= 6 ? 1000000000 : mode >= 3 ? 100000000 : 10000000;
    nic->full_duplex = mode == 2 || mode == 5 || mode == 7;
    if (nic->link) {
        uint32_t mac = bcmRead(nic, MAC_MODE) & ~0xeU;
        mac |= mode >= 6 ? 8 : 4;
        if (!nic->full_duplex) {
            mac |= 2;
        }
        bcmWrite(nic, MAC_MODE, mac);
        nic->io.delay(nic->io.context, 40);
        uint32_t tx = bcmRead(nic, TX_MODE) & ~0x10U;
        uint32_t rx = bcmRead(nic, RX_MODE) & ~4U;

        if (nic->full_duplex) {
            if (status & 1) {
                tx |= 0x10;
            }
            if (status & 2) {
                rx |= 4;
            }
        }
        bcmWrite(nic, TX_MODE, tx);
        bcmWrite(nic, RX_MODE, rx);
    }
    bcmWrite(nic, MAC_STATUS, 0x401018);
    return true;
}

bool bcmSetAddress(struct Bcm5720* nic, const uint8_t address[6])
{
    unsigned sum = 0;

    for (unsigned i = 0; i < 6; ++i) {
        sum += address[i];
    }
    if (!sum || (address[0] & 1)) {
        nic->error = "invalid station address";
        return false;
    }
    bcmWrite(nic, MAC_HIGH, (uint32_t)address[0] << 8 | address[1]);
    bcmWrite(
        nic, MAC_LOW, (uint32_t)address[2] << 24 | (uint32_t)address[3] << 16 | (uint32_t)address[4] << 8 | address[5]);
    bcmWrite(nic, BACKOFF, sum & 0x3ff);
    return true;
}

void bcmFilter(struct Bcm5720* nic, bool promiscuous, const uint32_t hash[4])
{
    for (unsigned i = 0; i < 4; ++i) {
        bcmWrite(nic, MULTICAST + i * 4, hash[i]);
    }
    uint32_t mode = bcmRead(nic, RX_MODE) & ~0x100U;

    bcmWrite(nic, RX_MODE, mode | (promiscuous ? 0x100 : 0));
}

static void ringAddress(struct Bcm5720* nic, unsigned rcb, unsigned offset, uint32_t flags, uint32_t sram)
{
    bcmWrite(nic, rcb, 0);
    bcmWrite(nic, rcb + 4, nic->bus_address + offset);
    bcmWrite(nic, rcb + 8, flags);
    bcmWrite(nic, rcb + 12, sram);
}

bool bcmStart(struct Bcm5720* nic)
{
    if (nic->engines || !nic->dma || (nic->bus_address & 63) || nic->bus_address > UINT32_MAX - BCM_DMA_SIZE) {
        nic->error = "DMA ring allocation";
        return false;
    }
    // Stopping engines leaves their internal descriptor indices intact.
    // Reset before reusing zero-based rings on a later S2_ONLINE.
    if (nic->reset_required) {
        uint32_t dma_control = nic->io.configRead(nic->io.context, DMA_CONTROL);

        if (!bcmReset(nic)) {
            return false;
        }
        nic->io.configWrite(nic->io.context, DMA_CONTROL, dma_control);
        nic->reset_required = false;
    }
    for (unsigned i = 0; i < BCM_DMA_SIZE; ++i) {
        nic->dma[i] = 0;
    }
    for (unsigned i = 0; i < BCM_RING_COUNT; ++i) {
        uint8_t* bd = nic->dma + BCM_RX_RING + i * 32;

        bcmStore32(bd + 4, nic->bus_address + BCM_RX_BUFFERS + i * BCM_BUFFER_SIZE);
        bcmStore32(bd + 8, i << 16 | BCM_BUFFER_SIZE);
        bcmStore32(bd + 12, 4); // One buffer contains an entire Ethernet frame.
        bcmStore32(bd + 28, i);
    }
    nic->rx_consumer = nic->tx_consumer = nic->tx_producer = 0;
    nic->status_rx_producer = nic->status_tx_consumer = 0;
    nic->rx_producer = BCM_RING_COUNT - 1;
    nic->status_tag = 0;
    nic->io.sync(nic->io.context, 0, BCM_DMA_SIZE, BCM_PRE_WRITE);
    nic->io.sync(nic->io.context, BCM_RETURN_RING, BCM_RING_COUNT * 32, BCM_PRE_READ);
    nic->io.sync(nic->io.context, BCM_STATUS, 64, BCM_PRE_READ);
    nic->io.sync(nic->io.context, BCM_RX_BUFFERS, BCM_RING_COUNT * BCM_BUFFER_SIZE, BCM_PRE_READ);
    nic->io.configWrite(nic->io.context, HOST_CONTROL, 0x29b);
    // PCIe payload size was negotiated by firmware. The adapter supplies the
    // matching watermark through DMA_CONTROL before this routine.
    setBits(nic, GENERAL_MODE, 0x04030034);
    bcmWrite(nic, RESET, 65 << 1);
    bcmWrite(nic, 0x4410, 0);
    bcmWrite(nic, 0x4414, 0x2a);
    bcmWrite(nic, 0x4418, 0xa0);
    bcmWrite(nic, 0x442c, 5);
    bcmWrite(nic, 0x4430, 10);
    nic->engines = true; // Cleanup must quiesce hardware after any later failure.
    bcmWrite(nic, BUFFER_MODE, 0x12);
    nic->error = "buffer manager start";
    if (!bcmWait(nic, BUFFER_MODE, 2, 2, 100)) {
        return false;
    }
    bcmWrite(nic, QUEUE_RESET, UINT32_MAX);
    bcmWrite(nic, QUEUE_RESET, 0);
    nic->error = "queue reset";
    if (!bcmWait(nic, QUEUE_RESET, UINT32_MAX, 0, 100)) {
        return false;
    }
    bcmWrite(nic, 0x2c18, 0x19);
    bcmWrite(nic, 0x2d00, 32);
    ringAddress(nic, RX_RCB, BCM_RX_RING, BCM_RING_COUNT << 16 | BCM_BUFFER_SIZE << 2, 0x40000);
    bcmWrite(nic, 0x2448, 2); // Jumbo producer disabled.
    for (unsigned i = 0; i < 4; ++i) {
        bcmWrite(nic, SRAM + 0x108 + i * 16, 2);
        bcmWrite(nic, TX_PRODUCER + i * 8, 0);
    }
    for (unsigned i = 0; i < 16; ++i) {
        bcmWrite(nic, SRAM + 0x208 + i * 16, 2);
        bcmWrite(nic, RX_CONSUMER + i * 8, 0);
    }
    ringAddress(nic, SRAM + 0x100, BCM_TX_RING, BCM_RING_COUNT << 16, 0x4000);
    ringAddress(nic, SRAM + 0x200, BCM_RETURN_RING, BCM_RING_COUNT << 16, 0);
    bcmWrite(nic, MTU, 1522); // Includes Ethernet header, optional VLAN and FCS.
    bcmWrite(nic, TX_LENGTHS, (bcmRead(nic, TX_LENGTHS) & 0xffff0000U) | 0x2620);
    bcmWrite(nic, RX_RULES, 8);
    bcmWrite(nic, 0x2010, 0x181);
    bcmWrite(nic, 0x2018, 0x7bffff);
    bcmWrite(nic, 0x2014, 1);
    bcmWrite(nic, 0xc0c, 0xffffff);
    bcmWrite(nic, 0xc08, 3);
    bcmWrite(nic, COALESCE, 0);
    nic->error = "coalescing engine stop";
    if (!bcmWait(nic, COALESCE, 2, 0, 20)) {
        return false;
    }
    bcmWrite(nic, 0x3c08, 0x48);
    bcmWrite(nic, 0x3c0c, 0x14);
    bcmWrite(nic, 0x3c10, 5);
    bcmWrite(nic, 0x3c14, 0x35);
    bcmWrite(nic, 0x3c20, 5);
    bcmWrite(nic, 0x3c24, 5);
    bcmWrite(nic, 0x3c38, 0);
    bcmWrite(nic, 0x3c3c, nic->bus_address + BCM_STATUS);
    bcmWrite(nic, COALESCE, 0x102);
    bcmWrite(nic, RX_BD_COMPLETE, 6);
    bcmWrite(nic, RX_LIST, 2);
    setBits(nic, MAC_MODE, 0xe0d800);
    nic->io.delay(nic->io.context, 40);
    setBits(nic, LOCAL_CONTROL, 8);
    nic->io.delay(nic->io.context, 100);
    bcmWrite(nic, WRITE_DMA, 0x200003fe);
    nic->io.delay(nic->io.context, 40);
    setBits(nic, 0x4900, 4);
    setBits(nic, 0x4910, 0xc0000);
    bcmWrite(nic, READ_DMA, (bcmRead(nic, READ_DMA) & 0x20000000U) | 0x303fe);
    nic->io.delay(nic->io.context, 40);
    static const unsigned blocks[] = {RX_DATA_COMPLETE, SEND_COMPLETE, SEND_BD_COMPLETE, RX_DATA_INIT, RX_BD_INIT,
        SEND_INIT, SEND_BD_INIT, SEND_SELECT};
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(*blocks); ++i) {
        bcmWrite(nic, blocks[i], 2);
    }
    bcmWrite(nic, RX_PRODUCER, nic->rx_producer);
    bcmWrite(nic, LED_CONTROL, 0x800);
    bcmWrite(nic, RX_LOW_FRAMES, 1);
    uint16_t advertise = 0x5e1, gigabit = 0x300, control = 0x1200;

    nic->error = "PHY auto-negotiation";
    if (!phyAccess(nic, 4, &advertise, true) || !phyAccess(nic, 9, &gigabit, true) ||
        !phyAccess(nic, 0, &control, true)) {
        return false;
    }
    if (!bcmFirmwareState(nic, true)) {
        return false;
    }
    bcmWrite(nic, TX_MODE, 0x102);
    nic->io.delay(nic->io.context, 100);
    // Keep VLAN bytes in the frame. SANA-II raw readers must see wire headers.
    bcmWrite(nic, RX_MODE, 0x400 | 2);
    nic->io.delay(nic->io.context, 10);
    bcmWrite(nic, MAC_STATUS, 0x401018);
    bcmWrite(nic, MAC_EVENT, 0x1000);
    bcmWrite(nic, MII_STATUS, 1);
    nic->online = true;
    return bcmUpdateLink(nic);
}

bool bcmStop(struct Bcm5720* nic)
{
    nic->io.configWrite(nic->io.context, HOST_CONTROL, 0x29b);
    bcmWrite(nic, IRQ_MAILBOX, 1);
    nic->online = false;
    if (!nic->engines) {
        return true;
    }
    static const unsigned blocks[] = {RX_MODE, RX_BD_INIT, RX_LIST, RX_DATA_INIT, RX_DATA_COMPLETE, RX_BD_COMPLETE,
        TX_MODE, SEND_SELECT, SEND_BD_INIT, SEND_INIT, READ_DMA, SEND_COMPLETE, SEND_BD_COMPLETE, COALESCE, WRITE_DMA};
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(*blocks); ++i) {
        clearBits(nic, blocks[i], 2);
        if (!bcmWait(nic, blocks[i], 2, 0, 100)) {
            nic->error = "DMA engine stop timeout";
            return false; // Caller must retain mapped DMA and ownership.
        }
    }
    bcmWrite(nic, QUEUE_RESET, UINT32_MAX);
    bcmWrite(nic, QUEUE_RESET, 0);
    nic->engines = false;
    nic->reset_required = true;
    clearBits(nic, GENERAL_MODE, 0x10000);
    return bcmFirmwareState(nic, false);
}

bool bcmInterrupt(struct Bcm5720* nic)
{
    if (!nic->online) {
        return false;
    }
    nic->io.sync(nic->io.context, BCM_STATUS, 32, BCM_POST_READ);
    if (!(bcmLoad32(nic->dma + BCM_STATUS) & 1)) {
        return false;
    }
    bcmWrite(nic, IRQ_MAILBOX, 1);
    (void)bcmRead(nic, IRQ_MAILBOX); // Flush before the interrupt controller EOI.
    ++nic->interrupts;
    return true;
}

void bcmAcknowledge(struct Bcm5720* nic)
{
    // Acknowledge the tag we consumed, not a newer DMA update. Hardware will
    // reassert if another update arrived while the worker processed packets.
    bcmStore32(nic->dma + BCM_STATUS, 0);
    nic->io.sync(nic->io.context, BCM_STATUS, 4, BCM_PRE_WRITE);
    nic->io.sync(nic->io.context, BCM_STATUS, 32, BCM_PRE_READ);
    nic->io.configWrite(nic->io.context, HOST_CONTROL, 0x299);
    bcmWrite(nic, IRQ_MAILBOX, (uint32_t)nic->status_tag << 24);
    (void)bcmRead(nic, IRQ_MAILBOX);
}

bool bcmReadStatus(struct Bcm5720* nic)
{
    nic->io.sync(nic->io.context, BCM_STATUS, 32, BCM_POST_READ);
    // Read the tag before indices, so an overlapping newer DMA can at worst
    // cause another interrupt, never acknowledge work we have not consumed.
    nic->status_tag = bcmLoad32(nic->dma + BCM_STATUS + 4);
    uint32_t indices = bcmLoad32(nic->dma + BCM_STATUS + 16);

    nic->status_rx_producer = indices;
    nic->status_tx_consumer = indices >> 16;
    uint32_t status = bcmLoad32(nic->dma + BCM_STATUS);
    // The status error bit also reports ordinary MAC link attentions (PG102,
    // Table 19). Decode its sources before deciding that DMA has failed.
    if (status & 4) {
        uint32_t mac_events = bcmRead(nic, MAC_STATUS) & bcmRead(nic, MAC_EVENT);

        if (bcmRead(nic, 0x3c48) || (bcmRead(nic, 0x6810) & 0x04100000) || (bcmRead(nic, 0x6004) & 0x1c) ||
            (bcmRead(nic, READ_DMA + 4) & 0x3fc) || (bcmRead(nic, WRITE_DMA + 4) & 0x3fc) || (mac_events & ~0x1000U)) {
            nic->error = "controller attention";
            ++nic->errors;
            return false;
        }
    }
    if ((status & 6) && !bcmUpdateLink(nic)) {
        return false;
    }
    if (nic->status_rx_producer >= BCM_RING_COUNT || nic->status_tx_consumer >= BCM_RING_COUNT ||
        ((nic->status_tx_consumer - nic->tx_consumer) & (BCM_RING_COUNT - 1)) >
            ((nic->tx_producer - nic->tx_consumer) & (BCM_RING_COUNT - 1))) {
        nic->error = "DMA status error";
        ++nic->errors;
        return false;
    }
    return true;
}

unsigned bcmTxCompleted(struct Bcm5720* nic)
{
    unsigned consumer = nic->status_tx_consumer;
    unsigned used = (nic->tx_producer - nic->tx_consumer) & (BCM_RING_COUNT - 1);
    unsigned completed = (consumer - nic->tx_consumer) & (BCM_RING_COUNT - 1);

    if (consumer >= BCM_RING_COUNT || completed > used) {
        nic->error = "invalid transmit completion";
        ++nic->errors;
        return 0;
    }
    for (unsigned i = 0; i < completed; ++i) {
        unsigned index = (nic->tx_consumer + i) & (BCM_RING_COUNT - 1);

        nic->io.sync(nic->io.context, BCM_TX_RING + index * 16, 16, BCM_POST_WRITE);
        nic->io.sync(nic->io.context, BCM_TX_BUFFERS + index * BCM_BUFFER_SIZE,
            bcmLoad32(nic->dma + BCM_TX_RING + index * 16 + 8) >> 16, BCM_POST_WRITE);
    }
    return completed;
}

bool bcmTransmit(struct Bcm5720* nic, unsigned length)
{
    unsigned next = (nic->tx_producer + 1) & (BCM_RING_COUNT - 1);

    if (!nic->online || !nic->link || next == nic->tx_consumer || length < 14 || length > 1518) {
        return false;
    }
    unsigned buffer = BCM_TX_BUFFERS + nic->tx_producer * BCM_BUFFER_SIZE;

    for (unsigned i = length; i < 60; ++i) {
        nic->dma[buffer + i] = 0;
    }
    if (length < 60) {
        length = 60;
    }
    unsigned descriptor = BCM_TX_RING + nic->tx_producer * 16;

    bcmStore32(nic->dma + descriptor, 0);
    bcmStore32(nic->dma + descriptor + 4, nic->bus_address + buffer);
    bcmStore32(nic->dma + descriptor + 8, length << 16 | 4);
    bcmStore32(nic->dma + descriptor + 12, 0);
    nic->io.sync(nic->io.context, buffer, length, BCM_PRE_WRITE);
    nic->io.sync(nic->io.context, descriptor, 16, BCM_PRE_WRITE);
    nic->tx_producer = next;
    bcmWrite(nic, TX_PRODUCER, next);
    return true;
}

int bcmReceive(struct Bcm5720* nic, uint8_t** packet)
{
    unsigned producer = nic->status_rx_producer;

    if (producer == nic->rx_consumer) {
        return -1;
    }
    if (producer >= BCM_RING_COUNT) {
        nic->error = "invalid receive completion";
        return -2;
    }
    unsigned descriptor = BCM_RETURN_RING + nic->rx_consumer * 32;

    nic->io.sync(nic->io.context, descriptor, 32, BCM_POST_READ);
    const uint8_t* bd = nic->dma + descriptor;
    unsigned index = bcmLoad32(bd + 28), length = bcmLoad32(bd + 8) & 0xffff;

    if (index >= BCM_RING_COUNT) {
        nic->error = "invalid receive buffer";
        return -2;
    }
    unsigned offset = BCM_RX_BUFFERS + index * BCM_BUFFER_SIZE;

    nic->io.sync(nic->io.context, offset, BCM_BUFFER_SIZE, BCM_POST_READ);
    *packet = nic->dma + offset;
    if ((bcmLoad32(bd + 12) & 0x400) || length < 18 || length > 1522) {
        ++nic->errors;
        return 0;
    }
    return length - 4; // SANA-II does not include the Ethernet FCS.
}

bool bcmReleaseReceive(struct Bcm5720* nic)
{
    unsigned descriptor = BCM_RETURN_RING + nic->rx_consumer * 32;
    unsigned index = bcmLoad32(nic->dma + descriptor + 28);

    if (index >= BCM_RING_COUNT) {
        return false;
    }
    nic->rx_producer = (nic->rx_producer + 1) & (BCM_RING_COUNT - 1);
    nic->io.sync(nic->io.context, BCM_RX_RING + nic->rx_producer * 32, 32, BCM_POST_WRITE);
    uint8_t* bd = nic->dma + BCM_RX_RING + nic->rx_producer * 32;

    bcmStore32(bd, 0);
    bcmStore32(bd + 4, nic->bus_address + BCM_RX_BUFFERS + index * BCM_BUFFER_SIZE);
    bcmStore32(bd + 8, nic->rx_producer << 16 | BCM_BUFFER_SIZE);
    bcmStore32(bd + 12, 4);
    bcmStore32(bd + 16, 0);
    bcmStore32(bd + 20, 0);
    bcmStore32(bd + 24, 0);
    bcmStore32(bd + 28, index);
    nic->io.sync(nic->io.context, BCM_RX_BUFFERS + index * BCM_BUFFER_SIZE, BCM_BUFFER_SIZE, BCM_PRE_READ);
    nic->io.sync(nic->io.context, BCM_RX_RING + nic->rx_producer * 32, 32, BCM_PRE_WRITE);
    nic->io.sync(nic->io.context, descriptor, 32, BCM_PRE_READ);
    nic->rx_consumer = (nic->rx_consumer + 1) & (BCM_RING_COUNT - 1);
    bcmWrite(nic, RX_CONSUMER, nic->rx_consumer);
    bcmWrite(nic, RX_PRODUCER, nic->rx_producer);
    return true;
}

uint32_t bcmMulticastHash(const uint8_t address[6])
{
    uint32_t crc = UINT32_MAX;

    for (unsigned byte = 0; byte < 6; ++byte) {
        unsigned value = address[byte];

        for (unsigned bit = 0; bit < 8; ++bit, value >>= 1) {
            uint32_t carry = (crc ^ value) & 1;
            crc >>= 1;
            if (carry) {
                crc ^= 0xedb88320;
            }
        }
    }
    return crc & 127;
}
