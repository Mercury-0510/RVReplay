#include "loader.h"
#include <string.h>

/* Only the ELF field layout varies with XLEN. */
#if RISCV_XLEN == 64
enum { EHDR_SIZE=64, PHDR_SIZE=56, SHDR_SIZE=64, SYM_SIZE=24,
       E_PHOFF=32, E_SHOFF=40, E_FLAGS=48, E_SIZE=52, E_PHENT=54, E_PHNUM=56,
       E_SHENT=58, E_SHNUM=60, P_FLAGS=4, P_OFFSET=8, P_ADDR=16, P_FILESZ=32,
       P_MEMSZ=40, S_OFFSET=24, S_SIZE=32, S_LINK=40, S_ENT=56, Y_INFO=4,
       Y_SHNDX=6, Y_VALUE=8 };
#else
enum { EHDR_SIZE=52, PHDR_SIZE=32, SHDR_SIZE=40, SYM_SIZE=16,
       E_PHOFF=28, E_SHOFF=32, E_FLAGS=36, E_SIZE=40, E_PHENT=42, E_PHNUM=44,
       E_SHENT=46, E_SHNUM=48, P_FLAGS=24, P_OFFSET=4, P_ADDR=8, P_FILESZ=16,
       P_MEMSZ=20, S_OFFSET=16, S_SIZE=20, S_LINK=24, S_ENT=36, Y_INFO=12,
       Y_SHNDX=14, Y_VALUE=4 };
#endif

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t rdaddr(const uint8_t *p)
{
#if RISCV_XLEN == 64
    return rd32(p) | (uint64_t)rd32(p + 4) << 32;
#else
    return rd32(p);
#endif
}

static int fail(const char **error, const char *message)
{
    if (error) *error = message;
    return -1;
}

static int fits(uint64_t offset, uint64_t length, size_t size)
{
    return offset <= size && length <= size - offset;
}

static int header(const uint8_t *buf, size_t size, const char **error)
{
    if (size < EHDR_SIZE) return fail(error, "file is smaller than an ELF header");
    if (memcmp(buf, "\x7f" "ELF", 4)) return fail(error, "not an ELF file");
    if (buf[4] != (RISCV_XLEN == 64 ? 2 : 1))
        return fail(error, "ELF class does not match RISCV_XLEN");
    if (buf[5] != 1) return fail(error, "only little-endian images are supported");
    if (buf[6] != 1 || rd32(buf + 20) != 1 || rd16(buf + E_SIZE) != EHDR_SIZE)
        return fail(error, "invalid ELF header version or size");
    if (rd16(buf + 16) != 2) return fail(error, "only executable ELF images are supported");
    if (rd16(buf + 18) != 243) return fail(error, "ELF image is not built for RISC-V");
    if (rd32(buf + E_FLAGS) & 7) return fail(error, "ELF requires unsupported compressed or floating-point ABI");
    return 0;
}

int elf_parse(const uint8_t *buf, size_t size, ElfImage *image, const char **error)
{
    if (header(buf, size, error)) return -1;
    uint64_t phoff = rdaddr(buf + E_PHOFF), entry = rdaddr(buf + 24);
    uint16_t phnum = rd16(buf + E_PHNUM);
    if (rd16(buf + E_PHENT) != PHDR_SIZE)
        return fail(error, "unexpected program header entry size");
    if (!phnum) return fail(error, "ELF image has no program headers");
    if (!fits(phoff, (uint64_t)phnum * PHDR_SIZE, size))
        return fail(error, "program header table is truncated");

    int loaded = 0, executable = 0;
    uint64_t ram_lo = UINT64_MAX, ram_hi = 0, exec_lo = UINT64_MAX, exec_hi = 0;
    for (uint16_t i = 0; i < phnum; i++) {
        const uint8_t *ph = buf + phoff + (size_t)i * PHDR_SIZE;
        if (rd32(ph) != 1) continue;
        uint64_t offset = rdaddr(ph + P_OFFSET), addr = rdaddr(ph + P_ADDR);
        uint64_t filesz = rdaddr(ph + P_FILESZ), memsz = rdaddr(ph + P_MEMSZ);
        if (memsz < filesz) return fail(error, "segment is smaller in memory than in the file");
        if (!fits(offset, filesz, size)) return fail(error, "segment extends past the end of the file");
        if (memsz > RV_MASK - addr) return fail(error, "segment address range overflows");
        if (!memsz) continue;
        if (addr < ram_lo) ram_lo = addr;
        if (addr + memsz > ram_hi) ram_hi = addr + memsz;
        loaded = 1;
        if (!(rd32(ph + P_FLAGS) & 1)) continue;
        if (addr < exec_lo) exec_lo = addr;
        if (addr + memsz > exec_hi) exec_hi = addr + memsz;
        executable = 1;
    }
    if (!loaded) return fail(error, "ELF image has no loadable segment");
    if (!executable) return fail(error, "ELF image has no executable segment");
    /* Check the union without assuming that program headers are sorted. */
    uint64_t end = exec_lo;
    while (end < exec_hi) {
        uint64_t next = end;
        for (uint16_t i = 0; i < phnum; i++) {
            const uint8_t *ph = buf + phoff + (size_t)i * PHDR_SIZE;
            uint64_t addr = rdaddr(ph + P_ADDR), memsz = rdaddr(ph + P_MEMSZ);
            if (rd32(ph) == 1 && (rd32(ph + P_FLAGS) & 1) && addr <= end && addr + memsz > next)
                next = addr + memsz;
        }
        if (next == end) return fail(error, "executable segments are not contiguous");
        end = next;
    }
    if ((exec_lo | exec_hi | entry) & 3) return fail(error, "executable addresses must be 4-byte aligned");
    if (entry < exec_lo || entry >= exec_hi)
        return fail(error, "entry point lies outside the executable segments");
    *image = (ElfImage){entry, ram_lo & ~UINT64_C(0xfff), ram_hi,
                        exec_lo, exec_hi, phoff, phnum};
    return 0;
}

int elf_load_segments(const ElfImage *image, const uint8_t *buf, size_t size,
                      SimMemory *memory, const char **error)
{
    if (!memory->ram || !fits(image->phoff, (uint64_t)image->phnum * PHDR_SIZE, size))
        return fail(error, "invalid segment table or RAM");
    for (uint16_t i = 0; i < image->phnum; i++) {
        const uint8_t *ph = buf + image->phoff + (size_t)i * PHDR_SIZE;
        if (rd32(ph) != 1) continue;
        uint64_t offset = rdaddr(ph + P_OFFSET), addr = rdaddr(ph + P_ADDR);
        uint64_t filesz = rdaddr(ph + P_FILESZ), memsz = rdaddr(ph + P_MEMSZ);
        if (filesz > memsz || !fits(offset, filesz, size))
            return fail(error, "segment extends past the end of the file");
        if (addr < memory->base || !fits(addr - memory->base, memsz, memory->size))
            return fail(error, "segment does not fit in RAM; raise --ram-size");
        uint8_t *dest = memory->ram + (addr - memory->base);
        memcpy(dest, buf + offset, (size_t)filesz);
        memset(dest + filesz, 0, (size_t)(memsz - filesz));
    }
    return 0;
}

int elf_find_symbol(const uint8_t *buf, size_t size, const char *name,
                    uint64_t *addr, const char **error)
{
    if (header(buf, size, error)) return -1;
    uint64_t shoff = rdaddr(buf + E_SHOFF);
    uint16_t shnum = rd16(buf + E_SHNUM);
    if (rd16(buf + E_SHENT) != SHDR_SIZE || !shnum)
        return fail(error, "ELF image has no section header table");
    if (!fits(shoff, (uint64_t)shnum * SHDR_SIZE, size))
        return fail(error, "section header table is truncated");
    for (uint16_t i = 0; i < shnum; i++) {
        const uint8_t *sh = buf + shoff + (size_t)i * SHDR_SIZE;
        if (rd32(sh + 4) != 2) continue;
        uint32_t link = rd32(sh + S_LINK);
        if (link >= shnum) return fail(error, "symbol table links to a missing string table");
        const uint8_t *str = buf + shoff + (size_t)link * SHDR_SIZE;
        uint64_t sym_off = rdaddr(sh + S_OFFSET), sym_len = rdaddr(sh + S_SIZE);
        uint64_t str_off = rdaddr(str + S_OFFSET), str_len = rdaddr(str + S_SIZE);
        if (rdaddr(sh + S_ENT) != SYM_SIZE || sym_len % SYM_SIZE)
            return fail(error, "invalid symbol table entry size");
        if (!fits(sym_off, sym_len, size) || !fits(str_off, str_len, size))
            return fail(error, "symbol or string table is truncated");
        for (uint64_t at = 0; at < sym_len; at += SYM_SIZE) {
            const uint8_t *sym = buf + sym_off + at;
            uint32_t name_at = rd32(sym);
            if (name_at >= str_len) continue;
            const char *text = (const char *)buf + str_off + name_at;
            if (!memchr(text, 0, (size_t)(str_len - name_at))) continue;
            if (!strcmp(text, name) && rd16(sym + Y_SHNDX)) {
                *addr = rdaddr(sym + Y_VALUE);
                return 0;
            }
        }
    }
    return fail(error, "symbol not found in ELF image or no symbol table");
}
