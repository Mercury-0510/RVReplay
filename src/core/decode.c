#include "core_internal.h"
#include "cpu_state.h"
#include "csr.h"

typedef enum OperandSource
{
    OPERAND_REGISTER,
    OPERAND_FORWARDED,
    OPERAND_WB,
    OPERAND_WAIT
} OperandSource;

static int pending(const CPUStage *stage, unsigned reg)
{
    return reg && stage->has_data && stage->latch.writes_rd && stage->latch.rd == reg;
}

static int result_in_wb(unsigned op)
{
    /* The SYSTEM instructions that write rd are CSR accesses. */
    return op == OPCODE_LOAD || op == OPCODE_SYSTEM;
}

static OperandSource read_operand(const INCore *core, unsigned reg, int used, uint64_t *value)
{
    /* A younger producer shadows any older write to the same register. */
    if (used && pending(&core->execute, reg))
    {
        unsigned op = core->execute.latch.insn & OPCODE_MASK;
        if (result_in_wb(op) || op == OPCODE_AMO)
            return OPERAND_WAIT;
        *value = core->next_memory.latch.result;
        return OPERAND_FORWARDED;
    }
    if (used && pending(&core->memory, reg))
    {
        /* WB runs before the next EX cycle and may trap before the consumer executes. */
        if (result_in_wb(core->memory.latch.insn & OPCODE_MASK))
            return OPERAND_WB;
        *value = core->next_commit.latch.result;
        return OPERAND_FORWARDED;
    }
    *value = reg ? rv_word(core->simcpu->regs[reg]) : 0;
    return OPERAND_REGISTER;
}

void in_core_decode(INCore *core)
{
    if (!core->decode.has_data)
        return;
    CPUStage out = core->decode;
    InsnLatch *l = &out.latch;
    uint32_t i = l->insn;

    unsigned op = i & OPCODE_MASK, f3 = (i >> 12) & 7, f7 = i >> 25;
    int use1 = 0, use2 = 0, legal = 1;
    l->rd = (i >> 7) & 31;
    l->rs1 = (i >> 15) & 31;
    l->rs2 = (i >> 20) & 31;
    if (l->exception)
    {
        core->next_execute = out;
        return;
    }
    switch (op)
    {
    case OPCODE_LUI:
    case OPCODE_AUIPC:
        l->writes_rd = 1;
        l->imm = rv_sext(i & 0xfffff000u, 32);
        break;
    case OPCODE_JAL:
        l->writes_rd = 1;
        l->imm = rv_jal_offset(i);
        break;
    case OPCODE_JALR:
        use1 = l->writes_rd = 1;
        l->imm = rv_sext(i >> 20, 12);
        legal = f3 == 0;
        break;
    case OPCODE_BRANCH:
        use1 = use2 = 1;
        l->imm = rv_branch_offset(i);
        legal = rv_valid_branch_funct3(f3);
        break;
    case OPCODE_LOAD:
        use1 = l->writes_rd = 1;
        l->imm = rv_sext(i >> 20, 12);
        legal = f3 <= 2 || f3 == 4 || f3 == 5 || (RISCV_XLEN == 64 && (f3 == 3 || f3 == 6));
        break;
    case OPCODE_STORE:
        use1 = use2 = 1;

        l->imm = rv_sext(((i >> 25) << 5) | ((i >> 7) & 31), 12);
        legal = f3 <= (RISCV_XLEN == 64 ? 3u : 2u);
        break;
    case OPCODE_OP_IMM:
        use1 = l->writes_rd = 1;
        l->imm = rv_sext(i >> 20, 12);

        if (f3 == 1)
            legal = RISCV_XLEN == 64 ? (f7 >> 1) == 0 : f7 == 0;
        if (f3 == 5)
            legal = RISCV_XLEN == 64 ? (f7 >> 1) == 0 || (f7 >> 1) == 0x10 : f7 == 0 || f7 == 0x20;
        break;
    case OPCODE_OP:
        use1 = use2 = l->writes_rd = 1;

        legal = f7 == 0 || f7 == 1 || (f7 == 0x20 && (f3 == 0 || f3 == 5));
        break;
    case OPCODE_OP_IMM_32:
        use1 = l->writes_rd = 1;
        l->imm = rv_sext(i >> 20, 12);
        legal = RISCV_XLEN == 64 && (f3 == 0 || (f3 == 1 && f7 == 0) ||
                (f3 == 5 && (f7 == 0 || f7 == 0x20)));
        break;
    case OPCODE_OP_32:
        use1 = use2 = l->writes_rd = 1;
        legal = RISCV_XLEN == 64 && ((f7 == 0 && (f3 == 0 || f3 == 1 || f3 == 5)) ||
                (f7 == 0x20 && (f3 == 0 || f3 == 5)) ||
                (f7 == 1 && (f3 == 0 || f3 >= 4)));
        break;
    case OPCODE_AMO:
        use1 = use2 = l->writes_rd = 1;

        switch (i >> 27)
        {
        case 0x02:
            use2 = 0;
            legal = (f3 == 2 || (RISCV_XLEN == 64 && f3 == 3)) && l->rs2 == 0;
            break;
        case 0x03:
        case 0x00:
        case 0x01:
        case 0x04:
        case 0x08:
        case 0x0c:
        case 0x10:
        case 0x14:
        case 0x18:
        case 0x1c:
            legal = f3 == 2 || (RISCV_XLEN == 64 && f3 == 3);
            break;
        default:
            legal = 0;
        }
        break;
    case OPCODE_MISC_MEM:
        legal = f3 == 0;
        break;
    case OPCODE_SYSTEM:
        if (f3 == 0)
        {
            if (i == INSN_ECALL)
            {
                /* ECALL 的陷阱原因码取决于发起时的特权级：U=8、S=9、M=11。
                 * 级间锁存器里的异常码统一为 cause+1。 */
                unsigned cause = core->simcpu->priv == PRIV_M ? 11u
                               : core->simcpu->priv == PRIV_S ? 9u : 8u;
                l->exception = (int)cause + 1;
            }
            else if (i == INSN_EBREAK)
                l->exception = 4;
            else if ((i & SFENCE_VMA_MASK) == INSN_SFENCE_VMA)
                use1 = use2 = 1;
            else if (i != INSN_MRET && i != INSN_SRET && i != INSN_WFI)
                legal = 0;

            l->tval = i == INSN_EBREAK ? l->pc : 0;
        }
        else if (f3 != 4)
        {
            l->csr_addr = i >> 20;
            l->writes_rd = 1;
            use1 = f3 <= 3;
        }
        else
            legal = 0;
        break;
    default:
        legal = 0;
    }
    if (!legal)
    {
        l->exception = 3;
        l->tval = i;
    }

    OperandSource src1 = read_operand(core, l->rs1, use1 && !l->exception, &l->rs1_value);
    OperandSource src2 = read_operand(core, l->rs2, use2 && !l->exception, &l->rs2_value);
    if (src1 == OPERAND_WAIT || src2 == OPERAND_WAIT)
    {
        core->stalled = 1;
        core->stats.stalls++;
        core->next_decode = core->decode;
        return;
    }
    l->rs1_from_wb = src1 == OPERAND_WB;
    l->rs2_from_wb = src2 == OPERAND_WB;
    core->stats.forwarded_operands += (src1 != OPERAND_REGISTER) + (src2 != OPERAND_REGISTER);
    core->next_execute = out;
}
