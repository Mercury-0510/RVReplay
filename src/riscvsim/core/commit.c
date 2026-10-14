#include "core_internal.h"
#include "csr.h"
#include "cpu_state.h"
#include "../utils/trace.h"

int in_core_enter_trap(INCore *core, uint64_t cause, uint64_t pc, uint64_t tval)
{
    RISCVSIMCPUState *cpu = core->simcpu;
    uint64_t status = cpu->csr[CSR_MSTATUS];

    cpu->trap_cause = cause;
    cpu->trap_pc = pc;
    cpu->trap_value = tval;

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
    core->fetch_done = 0;
    return 1;
}

static int enter_trap(INCore *core, InsnLatch *l)
{
    core->simcpu->trap_cause = (uint64_t)(l->exception - 1);
    core->simcpu->trap_pc = l->pc;
    core->simcpu->trap_value = l->tval;
    trace_commit(core, 1);
    return in_core_enter_trap(core, (uint64_t)(l->exception - 1), l->pc, l->tval);
}

int in_core_commit(INCore *core)
{
    if (!core->commit.has_data)
        return 0;
    trace_stage(core, "WB", core->commit);
    InsnLatch *l = &core->commit.latch;
    if (l->exception)
        return enter_trap(core, l);
    unsigned op = l->insn & OPCODE_MASK;
    uint64_t target = 0;
    int redirect = 0;

    /* MMIO side effects occur only when the instruction retires. */
    if (op == OPCODE_LOAD && core->bus.read) {
        unsigned f3 = (l->insn >> 12) & 7, width = 1u << (f3 & 3);
        uint64_t value;
        if (core->bus.read(core->bus.opaque, l->mem_addr, width, &value)) {
            l->exception = 6; l->tval = l->mem_addr;
            return enter_trap(core, l);
        }
        if (f3 < 3) value = rv_sext(value, width * 8);
        l->result = value;
    }

    if (op == OPCODE_STORE)
    {
        unsigned width = 1u << ((l->insn >> 12) & 3);
        uint64_t address = rv_word(l->result);
        if (core->bus.write) {
            if (core->bus.write(core->bus.opaque, address, width, l->rs2_value)) {
                l->exception = 8; l->tval = address;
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
        target = cpu->csr[CSR_MEPC] & MEPC_MASK;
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
        }
    }
    l->result = rv_word(l->result);
    if (l->writes_rd && l->rd)
        core->simcpu->regs[l->rd] = rv_word(l->result);
    core->simcpu->regs[0] = 0;
    core->stats.retired++;
    core->simcpu->instret++;
    trace_commit(core, 0);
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
