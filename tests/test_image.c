#include "test_util.h"
#include "system/loader.h"
#include "system/memory.h"
#include <string.h>

enum { EHDR_SIZE=RISCV_XLEN==64?64:52, PHDR_SIZE=RISCV_XLEN==64?56:32,
       SHDR_SIZE=RISCV_XLEN==64?64:40, SYM_SIZE=RISCV_XLEN==64?24:16 };

enum
{
    ET_EXEC = 2,
    ET_DYN = 3,
    EM_RISCV = 243,
    EM_X86_64 = 62,
    PT_LOAD = 1,
    PF_X = 1,
    PF_W = 2,
    PF_R = 4,
    SHT_SYMTAB = 2,
    SHT_STRTAB = 3,
};

#define BLOB_CAP 1024

static unsigned cases;

typedef struct Blob
{
    uint8_t bytes[BLOB_CAP];
    size_t size;
} Blob;

static void put_bytes(Blob *b, const void *data, size_t count)
{
    CHECK(b->size + count <= sizeof(b->bytes));
    memcpy(b->bytes + b->size, data, count);
    b->size += count;
}

static void put8(Blob *b, uint8_t value)
{
    put_bytes(b, &value, 1);
}

static void put16(Blob *b, uint16_t value)
{
    uint8_t raw[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
    put_bytes(b, raw, sizeof(raw));
}

static void put32(Blob *b, uint32_t value)
{
    uint8_t raw[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16),
                      (uint8_t)(value >> 24)};
    put_bytes(b, raw, sizeof(raw));
}

static void put64(Blob *b, uint64_t value)
{
    put32(b, (uint32_t)value);
    put32(b, (uint32_t)(value >> 32));
}

static void put_addr(Blob *b, uint64_t value)
{
    if (RISCV_XLEN==64) put64(b,value); else put32(b,(uint32_t)value);
}

static void put_zeros(Blob *b, size_t count)
{
    CHECK(b->size + count <= sizeof(b->bytes));
    memset(b->bytes + b->size, 0, count);
    b->size += count;
}

typedef struct Ehdr
{
    uint8_t cls, data;
    uint8_t shnum;
    uint16_t etype, machine, phentsize, shentsize;
    uint64_t phoff, shoff;
} Ehdr;

static Ehdr default_ehdr(void)
{
    return (Ehdr){.cls = RISCV_XLEN == 64 ? 2 : 1,
                  .data = 1,
                  .etype = ET_EXEC,
                  .machine = EM_RISCV,
                  .phoff = EHDR_SIZE,
                  .phentsize = PHDR_SIZE,
                  .shentsize = SHDR_SIZE};
}

static void write_ehdr(Blob *b, const Ehdr *h, uint8_t phnum, uint64_t entry)
{
    uint8_t ident[16] = {0x7f, 'E', 'L', 'F'};
    ident[4] = h->cls;
    ident[5] = h->data;
    ident[6] = 1;
    put_bytes(b, ident, sizeof(ident));
    put16(b, h->etype);
    put16(b, h->machine);
    put32(b, 1);
    put_addr(b, entry);
    put_addr(b, h->phoff);
    put_addr(b, h->shoff);
    put32(b, 0);
    put16(b, EHDR_SIZE);
    put16(b, h->phentsize);
    put16(b, phnum);
    put16(b, h->shentsize);
    put16(b, h->shnum);
    put16(b, 0);
}

static void write_phdr(Blob *b, uint32_t type, uint32_t offset, uint64_t vaddr, uint32_t filesz,
                       uint32_t memsz, uint32_t flags)
{
    put32(b, type);
    if (RISCV_XLEN==64) put32(b,flags);
    put_addr(b, offset);
    put_addr(b, vaddr);
    put_addr(b, vaddr);
    put_addr(b, filesz);
    put_addr(b, memsz);
    if (RISCV_XLEN==32) put32(b,flags);
    put_addr(b, 0x1000);
}

static void write_shdr(Blob *b, uint32_t type, uint32_t offset, uint32_t size, uint32_t link)
{
    put32(b, 0);
    put32(b, type);
    put_addr(b, 0);
    put_addr(b, 0);
    put_addr(b, offset);
    put_addr(b, size);
    put32(b, link);
    put32(b, 0);
    put_addr(b, 8);
    put_addr(b, type == SHT_SYMTAB ? SYM_SIZE : 0);
}

typedef struct Segment
{
    uint64_t vaddr;
    const void *data;
    uint32_t filesz;
    uint32_t memsz;
    uint32_t flags;
} Segment;

static void build(Blob *b, const Ehdr *h, uint64_t entry, const Segment *segs, size_t count)
{
    b->size = 0;
    write_ehdr(b, h, (uint8_t)count, entry);
    uint32_t data_at = EHDR_SIZE + (uint32_t)count * PHDR_SIZE;
    for (size_t i = 0; i < count; ++i)
    {
        write_phdr(b, PT_LOAD, data_at, segs[i].vaddr, segs[i].filesz, segs[i].memsz,
                   segs[i].flags);
        data_at += segs[i].filesz;
    }
    for (size_t i = 0; i < count; ++i)
        put_bytes(b, segs[i].data, segs[i].filesz);
}

static void build_code(Blob *b, const Ehdr *h, uint64_t vaddr, uint64_t entry)
{
    static const uint8_t CODE[4] = {0x13, 0x00, 0x00, 0x00};
    const Segment seg = {
        .vaddr = vaddr, .data = CODE, .filesz = 4, .memsz = 4, .flags = PF_R | PF_X};
    build(b, h, entry, &seg, 1);
}

static void with_symbol(Blob *b, const char *name, uint64_t value)
{
    static const uint8_t INFO[2] = {0x12, 0x00};
    size_t name_len = strlen(name);
    uint32_t sym_at = EHDR_SIZE + PHDR_SIZE + 8;
    uint32_t str_at = sym_at + SYM_SIZE;
    uint32_t str_len = (uint32_t)name_len + 2;
    Ehdr h = default_ehdr();
    h.shoff = str_at + str_len;
    h.shnum = 3;

    b->size = 0;
    write_ehdr(b, &h, 1, BASE);
    write_phdr(b, PT_LOAD, EHDR_SIZE + PHDR_SIZE, BASE, 8, 8, PF_R | PF_X);
    put32(b, 0x00500093);
    put32(b, 0x00100013);

    put32(b, 1);
    if (RISCV_XLEN==32) { put_addr(b,value); put_addr(b,0); }
    put_bytes(b, INFO, sizeof(INFO));
    put16(b, 1);
    if (RISCV_XLEN==64) { put_addr(b,value); put_addr(b,0); }
    put8(b, 0);
    put_bytes(b, name, name_len);
    put8(b, 0);

    put_zeros(b, SHDR_SIZE);
    write_shdr(b, SHT_SYMTAB, sym_at, SYM_SIZE, 2);
    write_shdr(b, SHT_STRTAB, str_at, str_len, 0);
}

static void check_rejected(const Blob *blob, const char *needle)
{
    ElfImage image;
    const char *error = NULL;
    CHECK(elf_parse(blob->bytes, blob->size, &image, &error) != 0);
    CHECK(error != NULL && strstr(error, needle) != NULL);
    cases++;
}

static void test_rejections(void)
{
    static const uint8_t CODE[4] = {0x13, 0x00, 0x00, 0x00};
    const Segment read_only = {
        .vaddr = BASE, .data = CODE, .filesz = 4, .memsz = 4, .flags = PF_R};
    const Segment disjoint[2] = {
        {.vaddr = BASE, .data = CODE, .filesz = 4, .memsz = 4, .flags = PF_R | PF_X},
        {.vaddr = BASE + 0x2000, .data = CODE, .filesz = 4, .memsz = 4, .flags = PF_R | PF_X}};
    const Segment shrunk = {
        .vaddr = BASE, .data = CODE, .filesz = 4, .memsz = 2, .flags = PF_R | PF_X};
    Blob b;
    Ehdr h;

    b.size = 0;
    put_bytes(&b, "\x7f" "ELF", 4);
    check_rejected(&b, "smaller than an ELF header");

    h = default_ehdr();
    h.cls = RISCV_XLEN == 64 ? 1 : 2;
    build_code(&b, &h, BASE, BASE);
    check_rejected(&b, "ELF class");

    h = default_ehdr();
    h.data = 2;
    build_code(&b, &h, BASE, BASE);
    check_rejected(&b, "little-endian");

    h = default_ehdr();
    h.machine = EM_X86_64;
    build_code(&b, &h, BASE, BASE);
    check_rejected(&b, "not built for RISC-V");

    h = default_ehdr();
    h.etype = ET_DYN;
    build_code(&b, &h, BASE, BASE);
    check_rejected(&b, "only executable");

    h = default_ehdr();
    h.phoff = 0x1000;
    b.size = 0;
    write_ehdr(&b, &h, 1, BASE);
    check_rejected(&b, "truncated");

    h = default_ehdr();
    b.size = 0;
    write_ehdr(&b, &h, 1, BASE);
    write_phdr(&b, PT_LOAD, 0x1000, BASE, 4, 4, PF_R | PF_X);
    check_rejected(&b, "past the end of the file");

    h = default_ehdr();
    b.size = 0;
    write_ehdr(&b, &h, 1, BASE);
    write_phdr(&b, 0, 0, 0, 0, 0, 0);
    check_rejected(&b, "no loadable segment");

    h = default_ehdr();
    build(&b, &h, BASE, &read_only, 1);
    check_rejected(&b, "no executable segment");

    h = default_ehdr();
    build(&b, &h, BASE, disjoint, 2);
    check_rejected(&b, "not contiguous");

    h = default_ehdr();
    build_code(&b, &h, BASE, BASE + 0x4000);
    check_rejected(&b, "outside the executable");

    h = default_ehdr();
    build(&b, &h, BASE, &shrunk, 1);
    check_rejected(&b, "smaller in memory");
}

static void test_load_segments(void)
{
    static const uint8_t CODE[8] = {0x93, 0x00, 0x50, 0x00, 0x13, 0x00, 0x10, 0x00};
    static const uint8_t DATA[4] = {0xef, 0xbe, 0xad, 0xde};
    const Segment segs[2] = {
        {.vaddr = BASE, .data = CODE, .filesz = 8, .memsz = 8, .flags = PF_R | PF_X},
        {.vaddr = BASE + 0x1000, .data = DATA, .filesz = 4, .memsz = 16, .flags = PF_R | PF_W}};
    Blob b;
    Ehdr h = default_ehdr();
    ElfImage image;
    SimMemory memory;
    const char *error = NULL;

    build(&b, &h, BASE, segs, 2);
    CHECK(elf_parse(b.bytes, b.size, &image, &error) == 0);
    CHECK(image.entry == BASE && image.phoff == EHDR_SIZE && image.phnum == 2);

    CHECK(image.ram_base == BASE && image.ram_limit == BASE + 0x1010);
    CHECK(image.exec_base == BASE && image.exec_limit == BASE + 8);

    CHECK(sim_memory_init(&memory, image.ram_base, 8192) == 0);
    memset(memory.ram, 0xff, memory.size);
    CHECK(elf_load_segments(&image, b.bytes, b.size, &memory, &error) == 0);
    CHECK(memcmp(memory.ram, CODE, sizeof(CODE)) == 0);
    CHECK(memcmp(memory.ram + 0x1000, DATA, sizeof(DATA)) == 0);
    for (unsigned i = sizeof(DATA); i < 16; ++i)
        CHECK(memory.ram[0x1000 + i] == 0);
    sim_memory_end(&memory);
    cases++;
}

static void test_symbols(void)
{
    Blob b;
    Ehdr h = default_ehdr();
    uint64_t addr = 0;
    const char *error = NULL;

    with_symbol(&b, "finish", BASE + 4);
    CHECK(elf_find_symbol(b.bytes, b.size, "finish", &addr, &error) == 0);
    CHECK(addr == BASE + 4);

    error = NULL;
    CHECK(elf_find_symbol(b.bytes, b.size, "absent", &addr, &error) != 0);
    CHECK(error != NULL && strstr(error, "symbol not found") != NULL);
    cases++;

    build_code(&b, &h, BASE, BASE);
    error = NULL;
    CHECK(elf_find_symbol(b.bytes, b.size, "finish", &addr, &error) != 0);
    CHECK(error != NULL && strstr(error, "no section header table") != NULL);
    cases++;
}

int main(void)
{
    Blob high;
    Ehdr h = default_ehdr();
    ElfImage image;
    const char *error = NULL;
    uint64_t address = RISCV_XLEN==64 ? UINT64_C(0x1234567800000000) : BASE;
    build_code(&high, &h, address, address);
    CHECK(elf_parse(high.bytes, high.size, &image, &error) == 0 && image.entry == address);
    SimMemory memory;
    CHECK(sim_memory_init(&memory, address, 4096) == 0);
    CHECK(elf_load_segments(&image, high.bytes, high.size, &memory, &error) == 0);
    CHECK(memory.ram[0] == 0x13);
    sim_memory_end(&memory);
    with_symbol(&high, "high", address);
    uint64_t symbol;
    CHECK(elf_find_symbol(high.bytes, high.size, "high", &symbol, &error) == 0 && symbol == address);
    build_code(&high, &h, RV_MASK - 3, RV_MASK - 3);
    check_rejected(&high, "overflows");
    h.phoff = RV_MASK;
    build_code(&high, &h, address, address);
    check_rejected(&high, "truncated");
    test_rejections();
    test_load_segments();
    test_symbols();
    printf("LOADER: %u directed cases passed\n", cases);
    return 0;
}
