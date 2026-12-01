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
        cpu->reservation_valid = 0;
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
    case 0x00: return old + operand;
    case 0x01: return operand;
    case 0x04: return old ^ operand;
    case 0x08: return old | operand;
    case 0x0c: return old & operand;
    case 0x10: return less ? old : operand;
    case 0x14: return less ? operand : old;
    case 0x18: return old < operand ? old : operand;
    case 0x1c: return old < operand ? operand : old;
    }
    return 0;
}

void in_core_atomic_memory(INCore *core)
{
    CPUStage out = core->memory;
    InsnLatch *l = &out.latch;
    unsigned op = l->insn >> 27;
    unsigned width = 1u << ((l->insn >> 12) & 7);
    RISCVSIMCPUState *cpu = core->simcpu;
    if (l->atomic_phase == ATOMIC_READ) {
        if (l->mem_addr & (width - 1))
            l->exception = op == 2 ? 5 : 7;
        else
        {
            int cause = mmu_translate(core, l->mem_addr, width,
                                       op == 2 ? MMU_LOAD : op == 3 ? MMU_STORE : MMU_AMO,
                                       op != 3, &l->mem_paddr);
            if (cause)
                l->exception = cause + 1;
            else if (core->bus.probe
                     ? core->bus.probe(core->bus.opaque, l->mem_paddr, width, 3)
                     : (!core->data || l->mem_paddr > core->data_size ||
                        width > core->data_size - l->mem_paddr))
                l->exception = op == 2 ? 6 : 8;
        }
        if (l->exception) goto fault;
        if (op == 3) {
            l->result = !(cpu->reservation_valid && cpu->reservation_addr == l->mem_paddr &&
                          cpu->reservation_width == width);
            if (!l->result)
            {
                int cause = mmu_translate(core, l->mem_addr, width, MMU_STORE, 1, &l->mem_paddr);
                if (cause)
                {
                    l->exception = cause + 1;
                    goto fault;
                }
            }
            cpu->reservation_valid = 0;
            l->mem_value = l->rs2_value;
            l->atomic_phase = ATOMIC_WRITE;
        } else {
            uint64_t value = 0;
            if (core->bus.read) {
                if (core->bus.read(core->bus.opaque, l->mem_paddr, width, &value)) {
                    l->exception = op == 2 ? 6 : 8;
                    goto fault;
                }
            } else {
                for (unsigned j = 0; j < width; j++)
                    value |= (uint64_t)core->data[l->mem_paddr + j] << (j * 8);
            }
            l->result = rv_word(width == 4 ? rv_sext(value, 32) : value);
            if (op == 2) {
                cpu->reservation_addr = l->mem_paddr;
                cpu->reservation_width = width;
                cpu->reservation_valid = 1;
                core->next_commit = out;
                return;
            }
            l->atomic_phase = ATOMIC_MODIFY;
        }
    } else if (l->atomic_phase == ATOMIC_MODIFY) {
        l->mem_value = atomic_result(op, l->result, l->rs2_value, width);
        l->atomic_phase = ATOMIC_WRITE;
    } else {
        /* Single-hart blocking MEM serializes AMOs and provides aq/rl ordering. */
        if (op != 3 || !l->result) {
            if (core->bus.write) {
                if (core->bus.write(core->bus.opaque, l->mem_paddr, width, l->mem_value)) {
                    l->exception = 8;
                    goto fault;
                }
            } else {
                for (unsigned j = 0; j < width; j++)
                    core->data[l->mem_paddr + j] = (uint8_t)(l->mem_value >> (j * 8));
            }
            in_core_invalidate_reservation(core, l->mem_paddr, width);
        }
        core->next_commit = out;
        return;
    }
    core->next_memory = out;
    core->memory_stalled = 1;
    core->stats.memory_stalls++;
    return;
fault:
    l->tval = l->mem_addr;
    core->next_commit = out;
}
