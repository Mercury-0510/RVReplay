#include "core_internal.h"
#include "csr.h"
#include "cpu_state.h"
#include "mmu.h"
#include "../utils/trace.h"

static bool trap_delegated(const RISCVSIMCPUState *cpu, uint64_t cause)
{
    const uint64_t code = cause & ~RV_SIGN;
    if (cpu->priv == PRIV_M || code >= RISCV_XLEN)
        return false;
    const uint64_t mask = cpu->csr[cause & RV_SIGN ? CSR_MIDELEG : CSR_MEDELEG];
    return (mask >> code) & 1u;
}

int in_core_enter_trap(INCore *core, uint64_t cause, uint64_t pc, uint64_t tval)
{
    RISCVSIMCPUState *cpu = core->simcpu;
    const bool delegated = trap_delegated(cpu, cause);
    const uint64_t vector = cpu->csr[delegated ? CSR_STVEC : CSR_MTVEC];
    const uint64_t status = cpu->csr[CSR_MSTATUS];

    cpu->trap_cause = cause;
    cpu->trap_pc = pc;
    cpu->trap_value = tval;
    if (!vector)
    {
        cpu->trapped = core->halted = true;
        return 1;
    }

    if (delegated)
    {
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_SPIE | MSTATUS_SIE | MSTATUS_SPP)) |
                                (status & MSTATUS_SIE ? MSTATUS_SPIE : 0) |
                                (cpu->priv == PRIV_S ? MSTATUS_SPP : 0);
        cpu->csr[CSR_SEPC] = pc & MEPC_MASK;
        cpu->csr[CSR_SCAUSE] = cause;
        cpu->csr[CSR_STVAL] = tval;
        cpu->priv = PRIV_S;
    }
    else
    {
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MIE)) |
                                ((cpu->priv << MSTATUS_MPP_SHIFT) & MSTATUS_MPP) |
                                (status & MSTATUS_MIE ? MSTATUS_MPIE : 0);
        cpu->csr[CSR_MEPC] = pc & MEPC_MASK;
        cpu->csr[CSR_MCAUSE] = cause;
        cpu->csr[CSR_MTVAL] = tval;
        cpu->priv = PRIV_M;
    }
    core->fetch_pc = vector & ~MTVEC_MODE_MASK;
    if ((cause & RV_SIGN) && (vector & MTVEC_MODE_MASK) == 1)
        core->fetch_pc = rv_word(core->fetch_pc + 4 * (cause & ~RV_SIGN));
    core->fetch_done = false;
    return 1;
}

typedef enum SystemAction
{
    SYSTEM_CONTINUE,
    SYSTEM_REDIRECT,
    SYSTEM_ILLEGAL
} SystemAction;

static SystemAction commit_system(RISCVSIMCPUState *cpu, InsnLatch *l, uint64_t *target)
{
    const uint64_t status = cpu->csr[CSR_MSTATUS];
    if (l->insn == INSN_MRET)
    {
        if (cpu->priv != PRIV_M)
            return SYSTEM_ILLEGAL;
        cpu->priv = (status & MSTATUS_MPP) >> MSTATUS_MPP_SHIFT;
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MIE)) |
                                (status & MSTATUS_MPIE ? MSTATUS_MIE : 0) | MSTATUS_MPIE;
        if (cpu->priv != PRIV_M)
            cpu->csr[CSR_MSTATUS] &= ~MSTATUS_MPRV;
        *target = cpu->csr[CSR_MEPC] & MEPC_MASK;
        return SYSTEM_REDIRECT;
    }
    if (l->insn == INSN_SRET)
    {
        if (cpu->priv < PRIV_S)
            return SYSTEM_ILLEGAL;
        cpu->csr[CSR_MSTATUS] = (status & ~(MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP | MSTATUS_MPRV)) |
                                (status & MSTATUS_SPIE ? MSTATUS_SIE : 0) | MSTATUS_SPIE;
        cpu->priv = (status & MSTATUS_SPP) ? PRIV_S : PRIV_U;
        *target = cpu->csr[CSR_SEPC] & MEPC_MASK;
        return SYSTEM_REDIRECT;
    }

    /* Restart younger instructions if translations or access rights may have changed. */
    *target = rv_word(l->pc + 4);
    if ((l->insn & SFENCE_VMA_MASK) == INSN_SFENCE_VMA)
    {
        if (cpu->priv < PRIV_S || (cpu->priv == PRIV_S && (status & MSTATUS_TVM)))
            return SYSTEM_ILLEGAL;
        mmu_flush_tlb(cpu);
        return SYSTEM_REDIRECT;
    }
    const unsigned f3 = insn_funct3(l->insn);
    if (!f3)
        return SYSTEM_CONTINUE; /* WFI; other system encodings were checked by ID. */
    const uint64_t src = f3 > 3 ? l->rs1 : l->rs1_value;
    if (csr_access(cpu, l->csr_addr, f3, l->rs1, src, &l->result))
        return SYSTEM_ILLEGAL;
    if (csr_writes(f3, l->rs1) && (l->csr_addr == CSR_SATP || l->csr_addr == CSR_MSTATUS ||
                                   l->csr_addr == CSR_SSTATUS))
        return SYSTEM_REDIRECT;
    return SYSTEM_CONTINUE;
}

static void retire_branch(INCore *core, InsnLatch *l)
{
    const uint64_t actual_pc = rv_control_next_pc(l, l->branch_taken);
    core->stats.conditional_branches++;
    core->stats.branch_mispredictions += actual_pc != l->predicted_pc;
    const BranchPredictionMode mode = core->config.branch_prediction;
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

bool in_core_commit(INCore *core)
{
    if (!core->commit.has_data)
        return false;
    InsnLatch *l = &core->commit.latch;
    const unsigned op = l->insn & OPCODE_MASK;
    SystemAction action = SYSTEM_CONTINUE;
    uint64_t target = 0;
    if (!l->has_exception && (op == OPCODE_LOAD || op == OPCODE_STORE))
    {
        const int cause = in_core_commit_memory(core, l);
        if (cause)
        {
            latch_set_exception(l, (unsigned)cause);
            l->tval = l->mem_addr;
        }
    }
    else if (!l->has_exception && op == OPCODE_SYSTEM)
    {
        action = commit_system(core->simcpu, l, &target);
        if (action == SYSTEM_ILLEGAL)
        {
            latch_set_exception(l, EXC_ILLEGAL_INSN);
            l->tval = l->insn;
        }
    }
    if (l->has_exception)
        return in_core_enter_trap(core, l->exception_cause, l->pc, l->tval) != 0;

    l->result = rv_word(l->result);
    if (l->writes_rd && l->rd)
        core->simcpu->regs[l->rd] = l->result;
    core->simcpu->regs[0] = 0;
    core->stats.retired++;
    core->simcpu->instret++;
    if (op == OPCODE_BRANCH)
        retire_branch(core, l);
    if (core->config.stop_pc_valid && l->pc == core->config.stop_pc)
    {
        core->halted = true;
        return true;
    }
    if (action == SYSTEM_REDIRECT)
    {
        core->fetch_pc = target;
        core->fetch_done = false;
        return true;
    }
    return false;
}
