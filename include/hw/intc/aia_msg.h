/*
 * RISC-V AIA messages between QEMU and an external simulator
 *
 * Both sides include this file, so they always agree on the format.
 */

#ifndef AIA_MSG_H
#define AIA_MSG_H

#include <stdint.h>

#define AIA_MSG_VERSION  1

enum aia_msg_kind {
    MSG_HELLO       = 1,
    MSG_APLIC_READ  = 2,
    MSG_APLIC_WRITE = 3,
    MSG_WIRE        = 4,
    MSG_IMSIC_READ  = 5,
    MSG_IMSIC_WRITE = 6,
    MSG_CSR         = 7,
    MSG_ANSWER      = 16,
    MSG_IRQ         = 17
};

enum aia_status {
    AIA_OK        = 0,
    AIA_REFUSED   = 1,
    AIA_NOT_THERE = 2
};

#define AIA_PRIV_M     3
#define AIA_PRIV_S     1
#define AIA_SEL_TOPEI  0x200

struct aia_msg {
    uint32_t kind;
    uint32_t hart;
    uint32_t priv;
    uint32_t status;
    uint64_t addr;
    uint64_t data;
    uint64_t mask;
};

#endif
