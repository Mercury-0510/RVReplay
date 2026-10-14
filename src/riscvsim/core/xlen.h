#ifndef RISCVSIM_XLEN_H
#define RISCVSIM_XLEN_H
#include <stdint.h>

#ifndef RISCV_XLEN
#define RISCV_XLEN 64
#endif
#if RISCV_XLEN != 32 && RISCV_XLEN != 64
#error "RISCV_XLEN must be 32 or 64"
#endif

/* Fixed host storage keeps bus and trace interfaces identical in both builds. */
#define RV_MASK (UINT64_MAX >> (64 - RISCV_XLEN))
#define RV_SIGN (UINT64_C(1) << (RISCV_XLEN - 1))
static inline uint64_t rv_word(uint64_t value) { return value & RV_MASK; }
#endif
