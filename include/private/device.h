/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/execbase.h>
#include <exec/devices.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <exec/interrupts.h>
#include <devices/sana2.h>
#include <devices/timer.h>
#include <utility/hooks.h>
#include <dos/dos.h>
#include <stddef.h>
#include <libraries/openpci.h>
#include "bcm5720.h"

struct BcmBase;
typedef BOOL (*BufferCopy)(APTR destination asm("a0"), APTR source asm("a1"), ULONG length asm("d0"));
struct BcmOpener {
    struct Node node;
    BufferCopy receive, transmit;
    struct Hook* filter;
    ULONG flags;
    struct List types, multicast;
};

struct BcmType {
    struct Node node;
    ULONG type;
    struct Sana2PacketTypeStats stats;
};

struct BcmMulticast {
    struct Node node;
    UBYTE first[6], last[6];
    ULONG references;
};

struct BcmUnit {
    struct Unit unit;
    struct Node node;
    struct BcmBase* base;
    struct pci_dev* board;
    struct Bcm5720 hardware;
    struct Node owner;
    struct Task task;
    UBYTE stack[16384];
    struct SignalSemaphore semaphore;
    struct Task* caller;
    ULONG ready_signal, number;
    struct MsgPort* queue;
    struct MsgPort* timer_port;
    struct timerequest* timer;
    struct timerequest* delay_timer;
    struct Interrupt interrupt;
    BYTE irq_signal;
    UWORD saved_command;
    UBYTE* registers[2];
    UBYTE* allocation;
    BOOL ready, running, claimed, vectors, server, configured, exclusive, quit, failed;
    UBYTE address[6];
    struct List openers, reads, writes, events, orphans;
    struct IOSana2Req* active;
    BOOL aborted;
    struct IOSana2Req* transmit[BCM_RING_COUNT];
    ULONG transmit_age;
    struct Sana2DeviceStats stats;
};

struct BcmBase {
    struct Device device;
    struct ExecBase* exec_base;
    struct Library* pci_base;
    struct Library* utility_base;
    BPTR seglist;
    struct SignalSemaphore semaphore;
    struct List units;
};

extern const char deviceName[];
void unitTask(void);
BOOL openHardware(struct BcmUnit* unit);
BOOL closeHardware(struct BcmUnit* unit);
BOOL performIO(struct BcmUnit* unit, struct IOSana2Req* request);
void receivePackets(struct BcmUnit* unit);
void transmitPackets(struct BcmUnit* unit);
void reportEvents(struct BcmUnit* unit, ULONG events);
void updateFilter(struct BcmUnit* unit);
void flushRequests(struct BcmUnit* unit, struct BcmOpener* opener, BYTE error);
void beginIO(struct IOSana2Req* request asm("a1"), struct BcmBase* base asm("a6"));
LONG abortIO(struct IOSana2Req* request asm("a1"), struct BcmBase* base asm("a6"));
void replyRequest(struct BcmUnit* unit, struct IOSana2Req* request, BYTE error, ULONG wire);
void collectStatistics(struct BcmUnit* unit);
static inline void initializeList(struct List* list)
{
    list->lh_Head = (void*)&list->lh_Tail;
    list->lh_Tail = NULL;
    list->lh_TailPred = (void*)&list->lh_Head;
}

static inline void copyBytes(void* destination, const void* source, unsigned length)
{
    UBYTE* out = destination;
    const UBYTE* in = source;

    while (length--) {
        *out++ = *in++;
    }
}
