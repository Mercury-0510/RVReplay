// Shared by the browser and disasm.py: [mnemonic, mask, opcode, operands, XLEN (0 = both)].
const instructionTable = [
    ["lui", "0000007f", "00000037", "{rd}, {upper}", 0],
    ["auipc", "0000007f", "00000017", "{rd}, {upper}", 0],
    ["jal", "0000007f", "0000006f", "{rd}, {jump}", 0],
    ["jalr", "0000707f", "00000067", "{rd}, {imm}({rs1})", 0],
    ["beq", "0000707f", "00000063", "{rs1}, {rs2}, {branch}", 0],
    ["bne", "0000707f", "00001063", "{rs1}, {rs2}, {branch}", 0],
    ["blt", "0000707f", "00004063", "{rs1}, {rs2}, {branch}", 0],
    ["bge", "0000707f", "00005063", "{rs1}, {rs2}, {branch}", 0],
    ["bltu", "0000707f", "00006063", "{rs1}, {rs2}, {branch}", 0],
    ["bgeu", "0000707f", "00007063", "{rs1}, {rs2}, {branch}", 0],
    ["lb", "0000707f", "00000003", "{rd}, {imm}({rs1})", 0],
    ["lh", "0000707f", "00001003", "{rd}, {imm}({rs1})", 0],
    ["lw", "0000707f", "00002003", "{rd}, {imm}({rs1})", 0],
    ["ld", "0000707f", "00003003", "{rd}, {imm}({rs1})", 64],
    ["lbu", "0000707f", "00004003", "{rd}, {imm}({rs1})", 0],
    ["lhu", "0000707f", "00005003", "{rd}, {imm}({rs1})", 0],
    ["lwu", "0000707f", "00006003", "{rd}, {imm}({rs1})", 64],
    ["sb", "0000707f", "00000023", "{rs2}, {store}({rs1})", 0],
    ["sh", "0000707f", "00001023", "{rs2}, {store}({rs1})", 0],
    ["sw", "0000707f", "00002023", "{rs2}, {store}({rs1})", 0],
    ["sd", "0000707f", "00003023", "{rs2}, {store}({rs1})", 64],
    ["addi", "0000707f", "00000013", "{rd}, {rs1}, {imm}", 0],
    ["slti", "0000707f", "00002013", "{rd}, {rs1}, {imm}", 0],
    ["sltiu", "0000707f", "00003013", "{rd}, {rs1}, {imm}", 0],
    ["xori", "0000707f", "00004013", "{rd}, {rs1}, {imm}", 0],
    ["ori", "0000707f", "00006013", "{rd}, {rs1}, {imm}", 0],
    ["andi", "0000707f", "00007013", "{rd}, {rs1}, {imm}", 0],
    ["addiw", "0000707f", "0000001b", "{rd}, {rs1}, {imm}", 64],
    ["slli", "fe00707f", "00001013", "{rd}, {rs1}, {shift}", 32],
    ["slli", "fc00707f", "00001013", "{rd}, {rs1}, {shift}", 64],
    ["slliw", "fe00707f", "0000101b", "{rd}, {rs1}, {shiftw}", 64],
    ["srli", "fe00707f", "00005013", "{rd}, {rs1}, {shift}", 32],
    ["srli", "fc00707f", "00005013", "{rd}, {rs1}, {shift}", 64],
    ["srliw", "fe00707f", "0000501b", "{rd}, {rs1}, {shiftw}", 64],
    ["srai", "fe00707f", "40005013", "{rd}, {rs1}, {shift}", 32],
    ["srai", "fc00707f", "40005013", "{rd}, {rs1}, {shift}", 64],
    ["sraiw", "fe00707f", "4000501b", "{rd}, {rs1}, {shiftw}", 64],
    ["add", "fe00707f", "00000033", "{rd}, {rs1}, {rs2}", 0],
    ["addw", "fe00707f", "0000003b", "{rd}, {rs1}, {rs2}", 64],
    ["sll", "fe00707f", "00001033", "{rd}, {rs1}, {rs2}", 0],
    ["sllw", "fe00707f", "0000103b", "{rd}, {rs1}, {rs2}", 64],
    ["slt", "fe00707f", "00002033", "{rd}, {rs1}, {rs2}", 0],
    ["sltu", "fe00707f", "00003033", "{rd}, {rs1}, {rs2}", 0],
    ["xor", "fe00707f", "00004033", "{rd}, {rs1}, {rs2}", 0],
    ["srl", "fe00707f", "00005033", "{rd}, {rs1}, {rs2}", 0],
    ["srlw", "fe00707f", "0000503b", "{rd}, {rs1}, {rs2}", 64],
    ["or", "fe00707f", "00006033", "{rd}, {rs1}, {rs2}", 0],
    ["and", "fe00707f", "00007033", "{rd}, {rs1}, {rs2}", 0],
    ["mul", "fe00707f", "02000033", "{rd}, {rs1}, {rs2}", 0],
    ["mulw", "fe00707f", "0200003b", "{rd}, {rs1}, {rs2}", 64],
    ["mulh", "fe00707f", "02001033", "{rd}, {rs1}, {rs2}", 0],
    ["mulhsu", "fe00707f", "02002033", "{rd}, {rs1}, {rs2}", 0],
    ["mulhu", "fe00707f", "02003033", "{rd}, {rs1}, {rs2}", 0],
    ["div", "fe00707f", "02004033", "{rd}, {rs1}, {rs2}", 0],
    ["divw", "fe00707f", "0200403b", "{rd}, {rs1}, {rs2}", 64],
    ["divu", "fe00707f", "02005033", "{rd}, {rs1}, {rs2}", 0],
    ["divuw", "fe00707f", "0200503b", "{rd}, {rs1}, {rs2}", 64],
    ["rem", "fe00707f", "02006033", "{rd}, {rs1}, {rs2}", 0],
    ["remw", "fe00707f", "0200603b", "{rd}, {rs1}, {rs2}", 64],
    ["remu", "fe00707f", "02007033", "{rd}, {rs1}, {rs2}", 0],
    ["remuw", "fe00707f", "0200703b", "{rd}, {rs1}, {rs2}", 64],
    ["sub", "fe00707f", "40000033", "{rd}, {rs1}, {rs2}", 0],
    ["subw", "fe00707f", "4000003b", "{rd}, {rs1}, {rs2}", 64],
    ["sra", "fe00707f", "40005033", "{rd}, {rs1}, {rs2}", 0],
    ["sraw", "fe00707f", "4000503b", "{rd}, {rs1}, {rs2}", 64],
    ["amoadd.w{aqrl}", "f800707f", "0000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amoadd.d{aqrl}", "f800707f", "0000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amoswap.w{aqrl}", "f800707f", "0800202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amoswap.d{aqrl}", "f800707f", "0800302f", "{rd}, {rs2}, ({rs1})", 64],
    ["lr.w{aqrl}", "f9f0707f", "1000202f", "{rd}, ({rs1})", 0],
    ["lr.d{aqrl}", "f9f0707f", "1000302f", "{rd}, ({rs1})", 64],
    ["sc.w{aqrl}", "f800707f", "1800202f", "{rd}, {rs2}, ({rs1})", 0],
    ["sc.d{aqrl}", "f800707f", "1800302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amoxor.w{aqrl}", "f800707f", "2000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amoxor.d{aqrl}", "f800707f", "2000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amoor.w{aqrl}", "f800707f", "4000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amoor.d{aqrl}", "f800707f", "4000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amoand.w{aqrl}", "f800707f", "6000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amoand.d{aqrl}", "f800707f", "6000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amomin.w{aqrl}", "f800707f", "8000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amomin.d{aqrl}", "f800707f", "8000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amomax.w{aqrl}", "f800707f", "a000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amomax.d{aqrl}", "f800707f", "a000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amominu.w{aqrl}", "f800707f", "c000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amominu.d{aqrl}", "f800707f", "c000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["amomaxu.w{aqrl}", "f800707f", "e000202f", "{rd}, {rs2}, ({rs1})", 0],
    ["amomaxu.d{aqrl}", "f800707f", "e000302f", "{rd}, {rs2}, ({rs1})", 64],
    ["fence.tso", "ffffffff", "8330000f", "", 0],
    ["pause", "ffffffff", "0100000f", "", 0],
    ["ecall", "ffffffff", "00000073", "", 0],
    ["ebreak", "ffffffff", "00100073", "", 0],
    ["sret", "ffffffff", "10200073", "", 0],
    ["wfi", "ffffffff", "10500073", "", 0],
    ["mret", "ffffffff", "30200073", "", 0],
    ["fence", "f00fffff", "0000000f", "{predecessor}, {successor}", 0],
    ["sfence.vma", "fe007fff", "12000073", "{rs1}, {rs2}", 0],
    ["csrrw", "0000707f", "00001073", "{rd}, {csr}, {rs1}", 0],
    ["csrrs", "0000707f", "00002073", "{rd}, {csr}, {rs1}", 0],
    ["csrrc", "0000707f", "00003073", "{rd}, {csr}, {rs1}", 0],
    ["csrrwi", "0000707f", "00005073", "{rd}, {csr}, {zimm}", 0],
    ["csrrsi", "0000707f", "00006073", "{rd}, {csr}, {zimm}", 0],
    ["csrrci", "0000707f", "00007073", "{rd}, {csr}, {zimm}", 0]
];

const riscvInstructions = new Map();
for (const [name, mask, match, operands, width] of instructionTable) {
    const value = parseInt(match, 16);
    const opcode = value & 0x7f;
    if (!riscvInstructions.has(opcode)) riscvInstructions.set(opcode, []);
    riscvInstructions.get(opcode).push({name, mask: parseInt(mask, 16), value, operands, width});
}

function disassembleRiscv(word, pc, xlen) {
    const rule = (riscvInstructions.get(word & 0x7f) ?? []).find(({mask, value, width}) =>
        (width === 0 || width === xlen) && ((word & mask) >>> 0) === value);
    if (!rule) return '.word 0x' + word.toString(16).padStart(8, '0');
    if (!rule.operands) return rule.name;

    const signed = (value, bits) => {
        const sign = 1 << (bits - 1);
        return (value ^ sign) - sign;
    };
    const target = (offset, bits) =>
        '0x' + BigInt.asUintN(xlen, pc + BigInt(signed(offset, bits))).toString(16).padStart(16, '0');
    const fenceMask = (value) =>
        [[8, 'i'], [4, 'o'], [2, 'r'], [1, 'w']].filter(([bit]) => value & bit).map(([, letter]) => letter).join('') || '0';
    const source = (word >>> 15) & 31;
    const branch = (word >>> 31) << 12 | ((word >>> 7) & 1) << 11 |
        ((word >>> 25) & 63) << 5 | ((word >>> 8) & 15) << 1;
    const jump = (word >>> 31) << 20 | ((word >>> 12) & 255) << 12 |
        ((word >>> 20) & 1) << 11 | ((word >>> 21) & 1023) << 1;
    const fields = {
        rd: 'x' + ((word >>> 7) & 31),
        rs1: 'x' + source,
        rs2: 'x' + ((word >>> 20) & 31),
        imm: signed(word >>> 20, 12),
        upper: '0x' + (word >>> 12).toString(16),
        store: signed((word >>> 25) << 5 | ((word >>> 7) & 31), 12),
        branch: target(branch, 13),
        jump: target(jump, 21),
        shift: (word >>> 20) & (xlen - 1),
        shiftw: (word >>> 20) & 31,
        aqrl: ['', '.rl', '.aq', '.aqrl'][(word >>> 25) & 3],
        predecessor: fenceMask((word >>> 24) & 15),
        successor: fenceMask((word >>> 20) & 15),
        csr: '0x' + (word >>> 20).toString(16).padStart(3, '0'),
        zimm: source
    };
    return (rule.name + ' ' + rule.operands).replace(/\{(\w+)\}/g, (_, field) => fields[field]);
}

function* readRiscvProgram(buffer, xlen, base) {
    const view = new DataView(buffer);
    const elf = view.byteLength >= 4 && view.getUint32(0) === 0x7f454c46;
    const limit = 1n << BigInt(xlen);
    const read16 = offset => view.getUint16(offset, true);
    const read32 = offset => view.getUint32(offset, true);
    const ranges = [];
    if (elf) {
        const wide = xlen === 64;
        if (view.byteLength < (wide ? 64 : 52) ||
            view.getUint8(4) !== (wide ? 2 : 1) || view.getUint8(5) !== 1) {
            throw new Error('ELF 头无效，或位宽与轨迹不匹配');
        }
        if (read16(16) !== 2 || read16(18) !== 243) throw new Error('需要 RISC-V ELF 可执行镜像');
        const word = offset => wide ? view.getBigUint64(offset, true) : BigInt(read32(offset));
        const table = word(wide ? 32 : 28);
        const size = read16(wide ? 54 : 42);
        const count = read16(wide ? 56 : 44);
        if (size !== (wide ? 56 : 32) || table + BigInt(size * count) > BigInt(view.byteLength)) {
            throw new Error('ELF 程序头表无效');
        }
        for (let index = 0; index < count; index += 1) {
            const at = Number(table) + index * size;
            if (read32(at) !== 1 || !(read32(at + (wide ? 4 : 24)) & 1)) continue;
            ranges.push([word(at + (wide ? 16 : 8)), word(at + (wide ? 8 : 4)), word(at + (wide ? 32 : 16))]);
        }
    } else {
        if (view.byteLength % 4 || base % 4n) throw new Error('裸镜像的指令范围无效');
        ranges.push([base, 0n, BigInt(view.byteLength)]);
    }
    let decoded = false;
    for (const [address, offset, size] of ranges) {
        if (offset + size > BigInt(view.byteLength) || address + size > limit) {
            throw new Error('镜像超出文件或地址范围');
        }
        const alignment = Number((-address) & 3n);
        for (let index = alignment; index + 4 <= Number(size); index += 4) {
            decoded = true;
            yield [address + BigInt(index), read32(Number(offset) + index)];
        }
    }
    if (!decoded) throw new Error('镜像没有可反汇编的指令');
}
