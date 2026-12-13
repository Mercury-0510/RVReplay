#include "core_internal.h"
#include "csr.h"
#include "cpu_state.h"
#include "mmu.h"
#include "../utils/trace.h"

/* 判断异常/中断是否委托给 S 模式：M 模式自己处理，其余按 medeleg/mideleg 位判断。 */
static int trap_delegated(const RISCVSIMCPUState *cpu, uint64_t cause)
{
    if (cpu->priv == PRIV_M)
        return 0;
    int is_interrupt = (cause & RV_SIGN) != 0;
    uint64_t code = cause & ~RV_SIGN;
    if (code >= (RISCV_XLEN == 64 ? 64u : 32u))
        return 0;
    uint64_t mask = is_interrupt ? cpu->csr[CSR_MIDELEG] : cpu->csr[CSR_MEDELEG];
    return (int)((mask >> code) & 1u);
}

int in_core_enter_trap(INCore *core, uint64_t cause, uint64_t pc, uint64_t tval)
{
    RISCVSIMCPUState *cpu = core->simcpu;
    uint64_t status = cpu->csr[CSR_MSTATUS];
    int delegated = trap_delegated(cpu, cause);

    cpu->trap_cause = cause;
    cpu->trap_pc = pc;
    cpu->trap_value = tval;

    if (delegated)
    {
        /* 委托给 S 模式：保存到 sepc/scause/stval，SPIE<-SIE，SIE<-0，SPP<-当前模式。 */
        uint64_t next = status & ~(MSTATUS_SPIE | MSTATUS_SIE | MSTATUS_SPP);
        if (!cpu->csr[CSR_STVEC])
        {
            cpu->trapped = core->halted = 1;
            return 1;
        }
        if (status & MSTATUS_SIE)
            next |= MSTATUS_SPIE;
        if (cpu->priv == PRIV_S)
            next |= MSTATUS_SPP;
        cpu->csr[CSR_MSTATUS] = next;
        cpu->csr[CSR_SEPC] = pc & MEPC_MASK;
        cpu->csr[CSR_SCAUSE] = cause;
        cpu->csr[CSR_STVAL] = tval;
        cpu->priv = PRIV_S;
        core->fetch_pc = cpu->csr[CSR_STVEC] & ~MTVEC_MODE_MASK;
        if ((cause & RV_SIGN) && (cpu->csr[CSR_STVEC] & MTVEC_MODE_MASK) == 1)
            core->fetch_pc = rv_word(core->fetch_pc + 4 * (cause & ~RV_SIGN));
        core->fetch_done = 0;
        return 1;
    }

    if (!cpu->csr[CSR_MTVEC])
    {
        cpu->trapped = core->halted = 1;
        return 1;
    }

    cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MIE)) |
                            ((cpu->priv << MSTATUS_MPP_SHIFT) & MSTATUS_MPP) |
                            (status & MSTATUS_MIE ? MSTATUS_MPIE : 0);
    cpu->csr[CSR_MEPC] = pc & MEPC_MASK;
    cpu->csr[CSR_MCAUSE] = cause;
    cpu->csr[CSR_MTVAL] = tval;
    cpu->priv = PRIV_M;

    core->fetch_pc = cpu->csr[CSR_MTVEC] & ~MTVEC_MODE_MASK;
    if ((cause & RV_SIGN) && (cpu->csr[CSR_MTVEC] & MTVEC_MODE_MASK) == 1)
        core->fetch_pc = rv_word(core->fetch_pc + 4 * (cause & ~RV_SIGN));
    core->fetch_done = 0;
    return 1;
}

static int enter_trap(INCore *core, const InsnLatch *l)
{
    return in_core_enter_trap(core, (uint64_t)(l->exception - 1), l->pc, l->tval);
}

int in_core_commit(INCore *core)
{
    if (!core->commit.has_data)
        return 0;
    InsnLatch *l = &core->commit.latch;
    if (l->exception)
        return enter_trap(core, l);
    unsigned op = l->insn & OPCODE_MASK;
    uint64_t target = 0;
    int redirect = 0;

    /* Revalidate using committed page-table/CSR state. No speculative data D-bit writes. */
    if (op == OPCODE_LOAD || op == OPCODE_STORE)
    {
        unsigned width = 1u << ((l->insn >> 12) & 3);
        int cause = mmu_translate(core, l->mem_addr, width,
                                   op == OPCODE_LOAD ? MMU_LOAD : MMU_STORE, 1, &l->mem_paddr);
        if (cause)
        {
            l->exception = cause + 1;
            l->tval = l->mem_addr;
            return enter_trap(core, l);
        }
    }
    /* MMIO side effects occur only when the instruction retires. */
    if (op == OPCODE_LOAD) {
        unsigned f3 = (l->insn >> 12) & 7, width = 1u << (f3 & 3);
        uint64_t value = 0;
        if (core->bus.read && core->bus.read(core->bus.opaque, l->mem_paddr, width, &value)) {
            l->exception = 6; l->tval = l->mem_addr;
            return enter_trap(core, l);
        }
        if (!core->bus.read)
            for (unsigned j = 0; j < width; ++j)
                value |= (uint64_t)core->data[l->mem_paddr + j] << (j * 8);
        if (f3 < 3) value = rv_sext(value, width * 8);
        l->result = value;
    }

    if (op == OPCODE_STORE)
    {
        unsigned width = 1u << ((l->insn >> 12) & 3);
        uint64_t address = l->mem_paddr;
        if (core->bus.write) {
            if (core->bus.write(core->bus.opaque, address, width, l->rs2_value)) {
                l->exception = 8; l->tval = l->mem_addr;
                return enter_trap(core, l);
            }
        } else {
            for (unsigned j = 0; j < width; ++j)
                core->data[address + j] = (uint8_t)(l->rs2_value >> (j * 8));
        }
        in_core_invalidate_reservation(core, address, width);
    }
    if (l->insn == INSN_MRET)
    {
        RISCVSIMCPUState *cpu = core->simcpu;
        if (cpu->priv != PRIV_M)
        {
            l->exception = 3;
            l->tval = l->insn;
            return enter_trap(core, l);
        }
        uint64_t status = cpu->csr[CSR_MSTATUS];
        cpu->priv = (status & MSTATUS_MPP) >> MSTATUS_MPP_SHIFT;
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MIE)) |
                                (status & MSTATUS_MPIE ? MSTATUS_MIE : 0) |
                                MSTATUS_MPIE;
        if (cpu->priv != PRIV_M)
            cpu->csr[CSR_MSTATUS] &= ~MSTATUS_MPRV;
        target = cpu->csr[CSR_MEPC] & MEPC_MASK;
        redirect = 1;
    }
    if (l->insn == INSN_SRET)
    {
        RISCVSIMCPUState *cpu = core->simcpu;
        if (cpu->priv < PRIV_S)
        {
            l->exception = 3;
            l->tval = l->insn;
            return enter_trap(core, l);
        }
        /* S 模式陷阱返回：SIE<-SPIE，SPIE<-1，SPP<-0，模式由 SPP 决定。 */
        uint64_t status = cpu->csr[CSR_MSTATUS];
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP | MSTATUS_MPRV)) |
                                (status & MSTATUS_SPIE ? MSTATUS_SIE : 0) |
                                MSTATUS_SPIE;
        cpu->priv = (status & MSTATUS_SPP) ? PRIV_S : PRIV_U;
        target = cpu->csr[CSR_SEPC] & MEPC_MASK;
        redirect = 1;
    }

    if ((l->insn & SFENCE_VMA_MASK) == INSN_SFENCE_VMA)
    {
        RISCVSIMCPUState *cpu = core->simcpu;
        if (cpu->priv < PRIV_S || (cpu->priv == PRIV_S && (cpu->csr[CSR_MSTATUS] & MSTATUS_TVM)))
        {
            l->exception = 3;
            l->tval = l->insn;
            return enter_trap(core, l);
        }
        mmu_flush_tlb(cpu);
        target = rv_word(l->pc + 4);
        redirect = 1;
    }

    if (op == OPCODE_SYSTEM)
    {
        unsigned f3 = (l->insn >> 12) & 7;
        if (f3 != 0)
        {
            uint64_t src = f3 > 3 ? l->rs1 : l->rs1_value;
            uint64_t old_value = 0;
            if (csr_access(core->simcpu, l->csr_addr, f3, l->rs1, src, &old_value))
            {
                l->exception = 3;
                l->tval = l->insn;
                return enter_trap(core, l);
            }
            l->result = old_value;
            int write = f3 == CSR_F3_RW || f3 == CSR_F3_RWI || l->rs1 != 0;
            if (write && (l->csr_addr == CSR_SATP || l->csr_addr == CSR_MSTATUS ||
                          l->csr_addr == CSR_SSTATUS))
            {
                target = rv_word(l->pc + 4);
                redirect = 1;
            }
        }
    }
    l->result = rv_word(l->result);
    if (l->writes_rd && l->rd)
        core->simcpu->regs[l->rd] = rv_word(l->result);
    core->simcpu->regs[0] = 0;
    core->stats.retired++;
    core->simcpu->instret++;
    if (op == OPCODE_BRANCH)
    {
        uint64_t actual_pc = rv_control_next_pc(l, l->branch_taken);
        core->stats.conditional_branches++;
        core->stats.branch_mispredictions += actual_pc != l->predicted_pc;
        BranchPredictionMode mode = core->config.branch_prediction;
#if ENABLE_TRACE
        const bool capture = core->trace && branch_predict_uses_history(mode);
        if (capture)
            l->counter_before = branch_predict_counter(&core->predictor, l->pc);
#endif
        branch_predict_update(&core->predictor, mode, l->pc, l->branch_taken);
#if ENABLE_TRACE
        if (capture)
            l->counter_after = branch_predict_counter(&core->predictor, l->pc);
#endif
    }
    if (core->config.stop_pc_valid && l->pc == core->config.stop_pc) {
        core->halted = 1;
        return 1;
    }
    if (redirect) {
        core->fetch_pc = target;
        core->fetch_done = 0;
        return 1;
    }
    return 0;
}
