/*
 * RISC-V AIA simulator socket, used by the APLIC and the IMSIC
 */

#ifndef HW_RISCV_AIA_SIM_H
#define HW_RISCV_AIA_SIM_H

#include "hw/core/irq.h"
#include "hw/intc/aia_msg.h"

void riscv_aia_sim_aplic_init(const char *path, uint32_t priv,
                              uint32_t num_sources, uint32_t hartid_base,
                              uint32_t num_harts, qemu_irq *lines,
                              bool msimode);
void riscv_aia_sim_imsic_init(const char *path, uint32_t hart, uint32_t priv,
                              uint32_t num_ids, qemu_irq *line);

uint64_t riscv_aia_sim_read(uint32_t kind, uint32_t hart, uint32_t priv,
                            uint64_t addr);
void riscv_aia_sim_write(uint32_t kind, uint32_t hart, uint32_t priv,
                         uint64_t addr, uint64_t data);
void riscv_aia_sim_wire(uint32_t source, bool level);
int riscv_aia_sim_csr(uint32_t hart, uint32_t priv, uint32_t select,
                      uint64_t *val, uint64_t new_val, uint64_t wr_mask);

#endif
