/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#define BCM_RING_COUNT 512
#define BCM_BUFFER_SIZE 1536
#define BCM_RX_RING 0
#define BCM_RETURN_RING (BCM_RX_RING + BCM_RING_COUNT * 32)
#define BCM_TX_RING (BCM_RETURN_RING + BCM_RING_COUNT * 32)
#define BCM_STATUS (BCM_TX_RING + BCM_RING_COUNT * 16)
#define BCM_RX_BUFFERS (BCM_STATUS + 64)
#define BCM_TX_BUFFERS (BCM_RX_BUFFERS + BCM_RING_COUNT * BCM_BUFFER_SIZE)
#define BCM_DMA_SIZE (BCM_TX_BUFFERS + BCM_RING_COUNT * BCM_BUFFER_SIZE)
enum BcmSync { BCM_PRE_READ, BCM_PRE_WRITE, BCM_POST_READ, BCM_POST_WRITE };

// Register accessors return logical PCI little-endian values. Descriptor and
// status memory is explicitly little-endian; packet bytes are never swapped.
struct BcmIo {
    void* context;
    uint32_t (*read)(void*, unsigned bar, uint32_t offset);
    void (*write)(void*, unsigned bar, uint32_t offset, uint32_t value);
    uint32_t (*configRead)(void*, uint8_t offset);
    void (*configWrite)(void*, uint8_t offset, uint32_t value);
    void (*delay)(void*, uint32_t microseconds);
    void (*sync)(void*, uint32_t offset, uint32_t length, enum BcmSync phase);
};

struct Bcm5720 {
    struct BcmIo io;
    uint8_t* dma;
    uint32_t bus_address;
    unsigned function, phy, phy_lock;
    uint8_t mac[6];
    bool ape, engines, online, link, full_duplex, reset_required;
    uint32_t speed, interrupts, errors;
    uint16_t rx_producer, rx_consumer, tx_producer, tx_consumer;
    uint16_t status_rx_producer, status_tx_consumer;
    uint8_t status_tag;
    const char* error;
};

uint32_t bcmRead(struct Bcm5720* nic, uint32_t offset);
void bcmWrite(struct Bcm5720* nic, uint32_t offset, uint32_t value);
bool bcmWait(struct Bcm5720* nic, uint32_t offset, uint32_t mask, uint32_t value, unsigned milliseconds);
bool bcmFirmwareInit(struct Bcm5720* nic);
bool bcmFirmwareLock(struct Bcm5720* nic, unsigned lock);
void bcmFirmwareUnlock(struct Bcm5720* nic, unsigned lock);
bool bcmFirmwareState(struct Bcm5720* nic, bool start);
bool bcmReset(struct Bcm5720* nic);
bool bcmStart(struct Bcm5720* nic);
bool bcmStop(struct Bcm5720* nic);
bool bcmSetAddress(struct Bcm5720* nic, const uint8_t address[6]);
void bcmFilter(struct Bcm5720* nic, bool promiscuous, const uint32_t hash[4]);
bool bcmUpdateLink(struct Bcm5720* nic);
bool bcmInterrupt(struct Bcm5720* nic);
bool bcmReadStatus(struct Bcm5720* nic);
void bcmAcknowledge(struct Bcm5720* nic);
bool bcmTransmit(struct Bcm5720* nic, unsigned length);
unsigned bcmTxCompleted(struct Bcm5720* nic);
// A return descriptor remains owned by the caller until bcmReleaseReceive.
// Zero length means a discarded hardware-error frame. -1 means no completion;
// -2 means an invalid descriptor requiring the interface to be stopped.
int bcmReceive(struct Bcm5720* nic, uint8_t** packet);
bool bcmReleaseReceive(struct Bcm5720* nic);
uint32_t bcmMulticastHash(const uint8_t address[6]);

static inline uint32_t bcmLoad32(const volatile uint8_t* p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void bcmStore32(uint8_t* p, uint32_t value)
{
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
}
