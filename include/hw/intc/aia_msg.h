/*************************************************************************
   > File Name:   aia_msg.h
   > Description: The messages between QEMU and the simulator. Both sides
                  include this one file, so they always agree.
   > Author:      Muhammad Qasim <muhammad.qasim@10xengineers.ai>
   ---------------------------------------------------------------------
   Copyright   (c)2026 10xEngineers
   ---------------------------------------------------------------------
************************************************************************/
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

#endif
