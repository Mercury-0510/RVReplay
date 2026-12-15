#include "core_internal.h"
#include "mmu.h"

/* Both ordinary and atomic instructions use the same physical data backend.
 * A test core can supply a flat byte array instead of a system bus. */
int in_core_read_data(const INCore *core, uint64_t pa, unsigned width, uint64_t *value)
{
    if (core->bus.read)
        return core->bus.read(core->bus.opaque, pa, width, value);
    if (!in_core_data_contains(core, pa, width))
        return -1;
    *value = 0;
    for (unsigned i = 0; i < width; ++i)
        *value |= (uint64_t)core->data[pa + i] << (i * 8);
    return 0;
}

int in_core_write_data(INCore *core, uint64_t pa, unsigned width, uint64_t value)
{
    if (core->bus.write)
    {
        if (core->bus.write(core->bus.opaque, pa, width, value))
            return -1;
    }
    else
    {
        if (!in_core_data_contains(core, pa, width))
            return -1;
        for (unsigned i = 0; i < width; ++i)
            core->data[pa + i] = (uint8_t)(value >> (i * 8));
    }
    in_core_invalidate_reservation(core, pa, width);
    return 0;
}

static int translate_data(INCore *core, InsnLatch *l, unsigned width, bool load, bool update_ad)
{
    return mmu_translate(core, l->mem_addr, width, load ? MMU_LOAD : MMU_STORE,
                         update_ad, &l->mem_paddr);
}

void in_core_memory(INCore *core)
{
    InsnLatch *l = &core->memory.latch;
    if (!core->memory.has_data || l->has_exception)
        return;
    const unsigned op = l->insn & OPCODE_MASK;
    if (op == OPCODE_AMO)
    {
        in_core_atomic_memory(core);
        return;
    }
    if (op != OPCODE_LOAD && op != OPCODE_STORE)
        return;

    /* MEM checks alignment and permissions without touching MMIO or setting D. */
    const unsigned width = rv_insn_width(l->insn);
    const bool load = op == OPCODE_LOAD;
    l->mem_addr = l->result;
    int cause = 0;
    if (l->mem_addr & (width - 1))
        cause = load ? EXC_LOAD_MISALIGNED : EXC_STORE_MISALIGNED;
    else
    {
        cause = translate_data(core, l, width, load, false);
        if (!cause && !core->bus.probe && !in_core_data_contains(core, l->mem_paddr, width))
            cause = load ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS;
    }
    if (cause)
    {
        latch_set_exception(l, (unsigned)cause);
        l->tval = l->mem_addr;
    }
}

/* WB revalidates against committed page tables and completes each access once.
 * Return an architectural fault code, or zero on success. */
int in_core_commit_memory(INCore *core, InsnLatch *l)
{
    const unsigned f3 = insn_funct3(l->insn);
    const unsigned width = rv_mem_width(f3);
    const bool load = (l->insn & OPCODE_MASK) == OPCODE_LOAD;
    const int cause = translate_data(core, l, width, load, true);
    if (cause)
        return cause;
    if (!load)
        return in_core_write_data(core, l->mem_paddr, width, l->rs2_value) ? EXC_STORE_ACCESS : 0;

    uint64_t value = 0;
    if (in_core_read_data(core, l->mem_paddr, width, &value))
        return EXC_LOAD_ACCESS;
    /* funct3 0/1/2 are signed loads; 3 and 6 are 64/32-bit unsigned loads. */
    l->result = f3 <= 2 ? rv_sext(value, width * 8) : value;
    return 0;
}
