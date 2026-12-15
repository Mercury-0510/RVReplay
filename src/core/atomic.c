#include "core_internal.h"
#include "cpu_state.h"
#include "csr.h"
#include "mmu.h"

void in_core_invalidate_reservation(INCore *core, uint64_t address, unsigned width)
{
    RISCVSIMCPUState *cpu = core->simcpu;
    if (cpu->reservation_valid &&
        (address >= cpu->reservation_addr
         ? address - cpu->reservation_addr < cpu->reservation_width
         : cpu->reservation_addr - address < width))
        cpu->reservation_valid = false;
}

static uint64_t atomic_result(unsigned op, uint64_t old, uint64_t operand, unsigned width)
{
    if (width == 4) {
        old = (uint32_t)old;
        operand = (uint32_t)operand;
    }
    uint64_t sign = UINT64_C(1) << (width * 8 - 1);
    int less = (old ^ sign) < (operand ^ sign);
    switch (op) {
    case AMO_OP_ADD: return old + operand;
    case AMO_OP_SWAP: return operand;
    case AMO_OP_XOR: return old ^ operand;
    case AMO_OP_OR: return old | operand;
    case AMO_OP_AND: return old & operand;
    case AMO_OP_MIN: return less ? old : operand;
    case AMO_OP_MAX: return less ? operand : old;
    case AMO_OP_MINU: return old < operand ? old : operand;
    case AMO_OP_MAXU: return old < operand ? operand : old;
    }
    return 0;
}

void in_core_atomic_memory(INCore *core)
{
    InsnLatch *l = &core->memory.latch;
    const unsigned op = insn_amo_op(l->insn);
    const unsigned width = rv_insn_width(l->insn);
    const bool is_lr = op == AMO_OP_LR;
    const bool is_sc = op == AMO_OP_SC;
    RISCVSIMCPUState *cpu = core->simcpu;

    if (l->atomic_phase == ATOMIC_READ) {
        if (l->mem_addr & (width - 1))
            latch_set_exception(l, is_lr ? EXC_LOAD_MISALIGNED : EXC_STORE_MISALIGNED);
        else
        {
            const MmuAccess access = is_lr ? MMU_LOAD : is_sc ? MMU_STORE : MMU_AMO;
            int cause = mmu_translate(core, l->mem_addr, width, access, !is_sc, &l->mem_paddr);
            if (cause)
                latch_set_exception(l, (unsigned)cause);
            else if (core->bus.probe
                     ? core->bus.probe(core->bus.opaque, l->mem_paddr, width, 3)
                     : !in_core_data_contains(core, l->mem_paddr, width))
                latch_set_exception(l, is_lr ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS);
        }
        if (l->has_exception) goto fault;
        if (is_sc) {
            l->result = !(cpu->reservation_valid && cpu->reservation_addr == l->mem_paddr &&
                          cpu->reservation_width == width);
            if (!l->result)
            {
                int cause = mmu_translate(core, l->mem_addr, width, MMU_STORE, 1, &l->mem_paddr);
                if (cause)
                {
                    latch_set_exception(l, (unsigned)cause);
                    goto fault;
                }
            }
            cpu->reservation_valid = false;
            l->mem_value = l->rs2_value;
            l->atomic_phase = ATOMIC_WRITE;
        } else {
            uint64_t value = 0;
            if (in_core_read_data(core, l->mem_paddr, width, &value))
            {
                latch_set_exception(l, is_lr ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS);
                goto fault;
            }
            l->result = rv_word(width == 4 ? rv_sext(value, 32) : value);
            if (is_lr) {
                cpu->reservation_addr = l->mem_paddr;
                cpu->reservation_width = width;
                cpu->reservation_valid = true;
                return;
            }
            l->atomic_phase = ATOMIC_MODIFY;
        }
    } else if (l->atomic_phase == ATOMIC_MODIFY) {
        l->mem_value = atomic_result(op, l->result, l->rs2_value, width);
        l->atomic_phase = ATOMIC_WRITE;
    } else {
        /* Single-hart blocking MEM serializes AMOs and provides aq/rl ordering. */
        if ((!is_sc || !l->result) &&
            in_core_write_data(core, l->mem_paddr, width, l->mem_value))
        {
            latch_set_exception(l, EXC_STORE_ACCESS);
            goto fault;
        }
        return;
    }
    core->memory_stalled = true;
    core->stats.memory_stalls++;
    return;
fault:
    l->tval = l->mem_addr;
}
