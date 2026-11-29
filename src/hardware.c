/* SPDX-License-Identifier: MPL-2.0 */
#include "device.h"

#include <libraries/pcitags.h>
#include <libraries/pci_constants.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/pcie.h>

static uint32_t readRegister(void* context, unsigned bar, uint32_t offset)
{
    struct BcmUnit* unit = context;
    struct Library* PCIEBase = unit->base->pci_base;

    return pci_inl(unit->registers[bar / 2] + offset);
}

static void writeRegister(void* context, unsigned bar, uint32_t offset, uint32_t value)
{
    struct BcmUnit* unit = context;
    struct Library* PCIEBase = unit->base->pci_base;

    pci_outl(value, unit->registers[bar / 2] + offset);
}

static uint32_t readConfig(void* context, uint8_t offset)
{
    struct BcmUnit* unit = context;
    struct Library* PCIEBase = unit->base->pci_base;

    return pci_read_config_long(offset, unit->board);
}

static void writeConfig(void* context, uint8_t offset, uint32_t value)
{
    struct BcmUnit* unit = context;
    struct Library* PCIEBase = unit->base->pci_base;

    pci_write_config_long(offset, value, unit->board);
}

static void delayMicros(void* context, uint32_t micros)
{
    struct BcmUnit* unit = context;
    struct ExecBase* SysBase = unit->base->exec_base;

    unit->delay_timer->tr_node.io_Command = TR_ADDREQUEST;
    unit->delay_timer->tr_time.tv_secs = micros / 1000000;
    unit->delay_timer->tr_time.tv_micro = micros % 1000000;
    DoIO(&unit->delay_timer->tr_node);
}

static void syncMemory(void* context, uint32_t offset, uint32_t length, enum BcmSync phase)
{
    struct BcmUnit* unit = context;
    struct ExecBase* SysBase = unit->base->exec_base;
    ULONG size = length;
    ULONG flags = phase == BCM_PRE_WRITE || phase == BCM_POST_WRITE ? DMA_ReadFromRAM : 0;

    if (phase == BCM_PRE_READ || phase == BCM_PRE_WRITE) {
        CachePreDMA(unit->hardware.dma + offset, &size, flags);
    } else {
        CachePostDMA(unit->hardware.dma + offset, &size, flags);
    }
    __asm__ volatile("" ::: "memory");
}

static ULONG interruptServer(ULONG irq asm("d0"), struct BcmUnit* unit asm("a1"), struct ExecBase* SysBase asm("a6"))
{
    (void)irq;
    if (!bcmInterrupt(&unit->hardware)) {
        return 0;
    }
    Signal(&unit->task, 1UL << unit->irq_signal);
    return 1;
}

BOOL closeHardware(struct BcmUnit* unit)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct Library* PCIEBase = unit->base->pci_base;

    if (unit->hardware.engines && !bcmStop(&unit->hardware)) {
        return FALSE;
    }
    if (unit->server) {
        RemIntVectorServer(unit->board, 0, &unit->interrupt);
        unit->server = FALSE;
    }
    if (unit->vectors) {
        FreeIntVectors(unit->board);
        unit->vectors = FALSE;
    }
    if (unit->allocation) {
        ReleaseDMAMemoryForBoard(unit->board, unit->allocation, BCM_DMA_SIZE + 63);
        unit->allocation = NULL;
        unit->hardware.dma = NULL;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (unit->registers[i]) {
            ReleasePCIRegion(unit->board, unit->registers[i]);
            unit->registers[i] = NULL;
        }
    }
    if (unit->claimed) {
        pci_write_config_word(4, unit->saved_command, unit->board);
        struct TagItem tags[] = {{PRM_BoardOwner, 0}, {TAG_DONE, 0}};

        if (!SetBoardAttrsA(unit->board, tags)) {
            return FALSE;
        }
        unit->claimed = FALSE;
    }
    if (unit->irq_signal >= 0) {
        FreeSignal(unit->irq_signal);
        unit->irq_signal = -1;
    }
    return TRUE;
}

BOOL openHardware(struct BcmUnit* unit)
{
    struct ExecBase* SysBase = unit->base->exec_base;
    struct Library* PCIEBase = unit->base->pci_base;
    struct Bcm5720* nic = &unit->hardware;

    nic->io = (struct BcmIo){unit, readRegister, writeRegister, readConfig, writeConfig, delayMicros, syncMemory};
    unit->irq_signal = -1;
    nic->function = unit->board->devfn & 7;
    nic->error = "PCI ownership";
    unit->saved_command = pci_read_config_word(4, unit->board);
    unit->owner.ln_Name = (char*)deviceName;
    struct TagItem owner[] = {{PRM_BoardOwner, (ULONG)&unit->owner}, {TAG_DONE, 0}};

    if (!SetBoardAttrsA(unit->board, owner)) {
        return FALSE;
    }
    unit->claimed = TRUE;
    for (unsigned i = 0; i < 2; ++i) {
        ULONG address = 0, size = 0, flags = 0;
        struct TagItem tags[] = {{i ? PRM_MemoryAddr2 : PRM_MemoryAddr0, (ULONG)&address},
            {i ? PRM_MemorySize2 : PRM_MemorySize0, (ULONG)&size},
            {i ? PRM_MemoryFlags2 : PRM_MemoryFlags0, (ULONG)&flags}, {TAG_DONE, 0}};
        nic->error = "PCI BAR mapping";
        if (GetBoardAttrsA(unit->board, tags) != 3 || !address || size < 65536 || (flags & 1)) {
            goto fail;
        }
        APTR bus = pci_logic_to_physic_addr((APTR)address, unit->board);

        if (!bus) {
            goto fail;
        }
        unit->registers[i] = ObtainPCIRegion(unit->board, (ULONG)bus, size);
        if (!unit->registers[i]) {
            goto fail;
        }
    }
    pci_write_config_word(4, (unit->saved_command | 2) & ~0x10, unit->board);
    nic->error = "PCI DMA setup";
    if (!pci_set_master(unit->board)) {
        goto fail;
    }
    if (!bcmReset(nic)) {
        goto fail;
    }
    ULONG capability = FindCapability(unit->board, 0x10);

    nic->error = "PCIe capability";
    if (!capability || capability > 0xe8) {
        goto fail;
    }
    UWORD control = pci_read_config_word(capability + 8, unit->board);
    // Ordered coherent DMA is required; do not leave firmware's relaxed/no-snoop bits set.
    pci_write_config_word(capability + 8, control & ~0x810, unit->board);
    pci_write_config_long(0x6c, 0x76000080UL | ((control & 0xe0) ? 7UL : 3UL) << 19, unit->board);
    nic->error = "DMA allocation";
    unit->allocation = AllocateDMAMemoryForBoard(unit->board, BCM_DMA_SIZE + 63, MEM_NONCACHEABLE);
    if (!unit->allocation) {
        goto fail;
    }
    ULONG bus = (ULONG)pci_logic_to_physic_addr(unit->allocation, unit->board);
    ULONG adjustment = (0UL - bus) & 63;

    if (!bus || bus > ~0UL - (BCM_DMA_SIZE + 62) ||
        (ULONG)pci_logic_to_physic_addr(unit->allocation + BCM_DMA_SIZE + 62, unit->board) != bus + BCM_DMA_SIZE + 62) {
        goto fail;
    }
    nic->dma = unit->allocation + adjustment;
    nic->bus_address = bus + adjustment;
    ULONG bytes = BCM_DMA_SIZE;

    CachePreDMA(nic->dma, &bytes, 0);
    CachePostDMA(nic->dma, &bytes, 0);
    if (bytes != BCM_DMA_SIZE) {
        goto fail;
    }
    nic->error = "interrupt allocation";
    unit->irq_signal = AllocSignal(-1);
    if (unit->irq_signal < 0 || AllocIntVectors(unit->board, 1, 1, PCI_IRQ_MSI | PCI_IRQ_INTX) != 1) {
        goto fail;
    }
    unit->vectors = TRUE;
    unit->interrupt.is_Node.ln_Type = NT_INTERRUPT;
    unit->interrupt.is_Node.ln_Name = (char*)deviceName;
    unit->interrupt.is_Data = unit;
    unit->interrupt.is_Code = (void*)interruptServer;
    if (AddIntVectorServer(unit->board, 0, &unit->interrupt) != PCIE_OK) {
        goto fail;
    }
    unit->server = TRUE;
    copyBytes(unit->address, nic->mac, 6);
    nic->error = NULL;
    return TRUE;
fail:
    closeHardware(unit);
    return FALSE;
}
