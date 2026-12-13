#ifndef RISCVSIM_CSR_H
#define RISCVSIM_CSR_H

#include <stdint.h>
#include "cpu_state.h"

#define PRIV_U 0u
#define PRIV_S 1u
#define PRIV_M 3u

#define CSR_SSTATUS    0x100u
#define CSR_SIE        0x104u
#define CSR_STVEC      0x105u
#define CSR_SCOUNTEREN 0x106u
#define CSR_SSCRATCH   0x140u
#define CSR_SEPC       0x141u
#define CSR_SCAUSE     0x142u
#define CSR_STVAL      0x143u
#define CSR_SIP        0x144u
#define CSR_SATP       0x180u
#define CSR_MSTATUS    0x300u
#define CSR_MISA       0x301u
#define CSR_MEDELEG    0x302u
#define CSR_MIDELEG    0x303u
#define CSR_MIE        0x304u
#define CSR_MTVEC      0x305u
#define CSR_MCOUNTEREN 0x306u
#define CSR_MSCRATCH   0x340u
#define CSR_MEPC       0x341u
#define CSR_MCAUSE     0x342u
#define CSR_MTVAL      0x343u
#define CSR_MIP        0x344u
#define CSR_MVENDORID  0xf11u
#define CSR_MARCHID    0xf12u
#define CSR_MIMPID     0xf13u
#define CSR_MHARTID    0xf14u
#define CSR_PMPCFG0    0x3a0u
#define CSR_PMPCFG1    0x3a1u
#define CSR_PMPCFG2    0x3a2u
#define CSR_PMPCFG3    0x3a3u
#define CSR_PMPADDR0   0x3b0u
#define CSR_PMPADDR15  0x3bfu
#define CSR_CYCLE      0xc00u
#define CSR_TIME       0xc01u
#define CSR_INSTRET    0xc02u
#define CSR_CYCLEH     0xc80u
#define CSR_TIMEH      0xc81u
#define CSR_INSTRETH   0xc82u

#define COUNTER_CYCLE   1u
#define COUNTER_TIME    2u
#define COUNTER_INSTRET 4u

/* sstatus 读写 mstatus 中对应的 S 模式字段。 */
#define MSTATUS_SIE (UINT64_C(1) << 1)
#define MSTATUS_SPIE (UINT64_C(1) << 5)
#define MSTATUS_SPP (UINT64_C(1) << 8)
#define MSTATUS_MIE (UINT64_C(1) << 3)
#define MSTATUS_MPIE (UINT64_C(1) << 7)
#define MSTATUS_MPP_SHIFT 11u
#define MSTATUS_MPP (UINT64_C(3) << MSTATUS_MPP_SHIFT)
#define MSTATUS_MPRV (UINT64_C(1) << 17)
#define MSTATUS_SUM (UINT64_C(1) << 18)
#define MSTATUS_MXR (UINT64_C(1) << 19)
#define MSTATUS_TVM (UINT64_C(1) << 20)
#if RISCV_XLEN == 64
#define MSTATUS_VM_MASK (MSTATUS_SUM | MSTATUS_MXR)
#else
#define MSTATUS_VM_MASK UINT64_C(0) /* RV32 has no page-based translation in this model. */
#endif
#define MSTATUS_MASK (MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP | MSTATUS_MIE | MSTATUS_MPIE | \
                      MSTATUS_MPP | MSTATUS_MPRV | MSTATUS_TVM | MSTATUS_VM_MASK)
#define SSTATUS_MASK (MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP | MSTATUS_VM_MASK)

#define MIP_SSIP (UINT64_C(1) << 1)
#define MIP_STIP (UINT64_C(1) << 5)
#define MIP_MTIP (UINT64_C(1) << 7)
#define MIP_SEIP (UINT64_C(1) << 9)
#define MIP_MEIP (UINT64_C(1) << 11)
/* 可委托给 S 模式的软件/定时/外部中断位。 */
#define S_INTERRUPT_BITS (MIP_SSIP | MIP_STIP | MIP_SEIP)
#define M_INTERRUPT_BITS (MIP_MTIP | MIP_MEIP)
#define INTERRUPT_BITS (M_INTERRUPT_BITS | S_INTERRUPT_BITS)

#define MTVEC_MODE_MASK UINT64_C(3)

#define MEPC_MASK (RV_MASK & ~UINT64_C(3))
#define PMPADDR_MASK (RV_MASK >> 2)

/* PMP 配置字节：权限位与地址匹配模式。 */
#define PMP_R (1u << 0)
#define PMP_W (1u << 1)
#define PMP_X (1u << 2)
#define PMP_A_SHIFT 3u
#define PMP_A_MASK (3u << PMP_A_SHIFT)
#define PMP_A_TOR (1u << PMP_A_SHIFT)
#define PMP_A_NA4 (2u << PMP_A_SHIFT)
#define PMP_A_NAPOT (3u << PMP_A_SHIFT)

enum
{
    PMP_ACCESS_FETCH = PMP_X,
    PMP_ACCESS_LOAD = PMP_R,
    PMP_ACCESS_STORE = PMP_W,
    PMP_ACCESS_AMO = PMP_R | PMP_W
};

#define CSR_F3_RW  1u
#define CSR_F3_RS  2u
#define CSR_F3_RC  3u
#define CSR_F3_RWI 5u
#define CSR_F3_RSI 6u
#define CSR_F3_RCI 7u

#define MISA_VALUE (((uint64_t)(RISCV_XLEN == 64 ? 2 : 1) << (RISCV_XLEN - 2)) | (UINT64_C(1) << 0) | \
                    (UINT64_C(1) << 8) | (UINT64_C(1) << 12))

int csr_permitted(uint32_t addr, uint32_t priv, int write);

int csr_read(const struct RISCVSIMCPUState *cpu, uint32_t addr, uint64_t *value);
uint64_t csr_interrupt_pending(const struct RISCVSIMCPUState *cpu);
/* Returns architectural interrupt code, or -1 if masked/not pending. */
int csr_next_interrupt(const struct RISCVSIMCPUState *cpu);

void csr_store(struct RISCVSIMCPUState *cpu, uint32_t addr, uint64_t value);

int csr_access(struct RISCVSIMCPUState *cpu, uint32_t addr, unsigned funct3,
               unsigned rs1_field, uint64_t src, uint64_t *old);

/* PMP 检查：need 为 PMP_R / PMP_W / PMP_X 的组合。M 模式不受 PMP 限制。
 * 返回 1 表示允许，0 表示拒绝（S/U 模式无匹配项或权限不足）。 */
int csr_pmp_ok(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
               unsigned need);
int csr_pmp_ok_for_priv(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
                        unsigned need, unsigned priv);

#endif
