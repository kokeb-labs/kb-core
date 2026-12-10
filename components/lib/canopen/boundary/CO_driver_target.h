/*
 * CANopenNode target definitions of kb::canopen (ADR-0038 points 2 and 3).
 *
 * Included by CANopenNode's CO_driver.h, from the stack's C sources and from the boundary's C++ files. It holds the
 * stack configuration (static allocation, the built object list), the driver types the stack calls through, and the
 * critical-section macros. The driver functions behind it are in co_driver_kb.cpp.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */

#ifndef KB_CANOPEN_CO_DRIVER_TARGET_H
#define KB_CANOPEN_CO_DRIVER_TARGET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Stack configuration (see third_party/canopennode/301/CO_config.h) ------------------------------------------ */

/* All CANopenNode objects are global statics of CANopen.c: no calloc, no heap (ADR-0038 point 2). */
#define CO_USE_GLOBALS

/* Every module reports its next wake-up time; the node's owner context sleeps until then. */
#define CO_CONFIG_GLOBAL_FLAG_TIMERNEXT CO_CONFIG_FLAG_TIMERNEXT

/* Built: NMT slave and heartbeat producer, heartbeat consumer (master liveness), SDO server, EMCY producer, SYNC
 * consumer, RPDO and TPDO. */
#define CO_CONFIG_NMT (CO_CONFIG_GLOBAL_FLAG_TIMERNEXT)
#define CO_CONFIG_HB_CONS (CO_CONFIG_HB_CONS_ENABLE | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)
#define CO_CONFIG_EM (CO_CONFIG_EM_PRODUCER | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT)
#define CO_CONFIG_SDO_SRV                                                                                              \
    (CO_CONFIG_SDO_SRV_SEGMENTED | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)
#define CO_CONFIG_SYNC (CO_CONFIG_SYNC_ENABLE | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)
#define CO_CONFIG_PDO                                                                                                  \
    (CO_CONFIG_RPDO_ENABLE | CO_CONFIG_TPDO_ENABLE | CO_CONFIG_RPDO_TIMERS_ENABLE | CO_CONFIG_TPDO_TIMERS_ENABLE       \
     | CO_CONFIG_PDO_SYNC_ENABLE | CO_CONFIG_PDO_OD_IO_ACCESS | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT                        \
     | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)

/* Not built: SDO client, NMT master (no CO_CONFIG_NMT_MASTER), gateway, TIME, LEDs (the HAL drives its own
 * indicator), LSS, node guarding, SRDO, GFC, trace. */
#define CO_CONFIG_SDO_CLI (0)
#define CO_CONFIG_TIME (0)
#define CO_CONFIG_LEDS (0)
#define CO_CONFIG_LSS (0)
#define CO_CONFIG_GTW (0)
#define CO_CONFIG_GFC (0)
#define CO_CONFIG_SRDO (0)
#define CO_CONFIG_TRACE (0)
#define CO_CONFIG_NODE_GUARDING (0)

/* ---- Basic definitions ------------------------------------------------------------------------------------------ */

/* Little-endian targets only (every kb port is); the CO_SWAP_xx macros would have to swap bytes otherwise. */
#define CO_LITTLE_ENDIAN
#define CO_SWAP_16(x) x
#define CO_SWAP_32(x) x
#define CO_SWAP_64(x) x
typedef uint_fast8_t bool_t;
typedef float float32_t;
typedef double float64_t;

/* ---- Driver types ----------------------------------------------------------------------------------------------- */

/* A received message as the receive callbacks see it; the identifier carries 0x800 for a remote frame. */
typedef struct {
    uint32_t ident;
    uint8_t DLC;
    uint8_t data[8];
} CO_CANrxMsg_t;

#define CO_CANrxMsg_readIdent(msg) ((uint16_t)(((const CO_CANrxMsg_t*)(msg))->ident & 0x7FFU))
#define CO_CANrxMsg_readDLC(msg)   (((const CO_CANrxMsg_t*)(msg))->DLC)
#define CO_CANrxMsg_readData(msg)  (((const CO_CANrxMsg_t*)(msg))->data)

/* Receive object: the identifier and mask the stack asked for, and the callback that takes the message. */
typedef struct {
    uint16_t ident;
    uint16_t mask;
    void* object;
    void (*CANrx_callback)(void* object, void* message);
} CO_CANrx_t;

/* Transmit object: the frame the stack fills, and whether it still waits for a free transmit slot. */
typedef struct {
    uint32_t ident;
    uint8_t DLC;
    uint8_t data[8];
    volatile bool_t bufferFull;
    volatile bool_t syncFlag;
} CO_CANtx_t;

/* CAN module object; CANptr is the node's boundary state (co_driver_kb.hpp). The tag lets co_driver_kb.hpp name it
 * without including a CANopenNode header. */
typedef struct CO_CANmodule {
    void* CANptr;
    CO_CANrx_t* rxArray;
    uint16_t rxSize;
    CO_CANtx_t* txArray;
    uint16_t txSize;
    uint16_t CANerrorStatus;
    volatile bool_t CANnormal;
    volatile bool_t useCANrxFilters;
    volatile bool_t bufferInhibitFlag;
    volatile bool_t firstCANtxMessage;
    volatile uint16_t CANtxCount;
    uint32_t errOld;
    uint32_t rxLostSeen;
} CO_CANmodule_t;

/* Storage entry of the stack's storage module (not built here; the store and restore objects are a later work
 * package). */
typedef struct {
    void* addr;
    size_t len;
    uint8_t subIndexOD;
    uint8_t attr;
    void* addrNV;
} CO_storage_entry_t;

/* ---- Critical sections and synchronisation ---------------------------------------------------------------------- */

/* One owner context runs every stack call (ADR-0038 point 4), so the locks are not locks: a debug build checks that
 * the call is inside the node's Start or Step (kb_co_owner_check counts a violation), a release build does nothing. */
void kb_co_owner_check(const CO_CANmodule_t* CANmodule);

#ifndef NDEBUG
#define CO_LOCK_CAN_SEND(CAN_MODULE)   kb_co_owner_check((CAN_MODULE))
#define CO_UNLOCK_CAN_SEND(CAN_MODULE) ((void)0)
#define CO_LOCK_EMCY(CAN_MODULE)       kb_co_owner_check((CAN_MODULE))
#define CO_UNLOCK_EMCY(CAN_MODULE)     ((void)0)
#define CO_LOCK_OD(CAN_MODULE)         kb_co_owner_check((CAN_MODULE))
#define CO_UNLOCK_OD(CAN_MODULE)       ((void)0)
#else
#define CO_LOCK_CAN_SEND(CAN_MODULE)   ((void)0)
#define CO_UNLOCK_CAN_SEND(CAN_MODULE) ((void)0)
#define CO_LOCK_EMCY(CAN_MODULE)       ((void)0)
#define CO_UNLOCK_EMCY(CAN_MODULE)     ((void)0)
#define CO_LOCK_OD(CAN_MODULE)         ((void)0)
#define CO_UNLOCK_OD(CAN_MODULE)       ((void)0)
#endif

/* The receive callbacks run in the owner context, not in the interrupt (the interrupt only fills the CanRxRing), so
 * the new-message flags need an ordering for the compiler only. */
#define CO_MemoryBarrier() __atomic_signal_fence(__ATOMIC_SEQ_CST)
#define CO_FLAG_READ(rxNew) ((rxNew) != NULL)
#define CO_FLAG_SET(rxNew)                                                                                             \
    {                                                                                                                  \
        CO_MemoryBarrier();                                                                                            \
        rxNew = (void*)1L;                                                                                             \
    }
#define CO_FLAG_CLEAR(rxNew)                                                                                           \
    {                                                                                                                  \
        CO_MemoryBarrier();                                                                                            \
        rxNew = NULL;                                                                                                  \
    }

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* KB_CANOPEN_CO_DRIVER_TARGET_H */
