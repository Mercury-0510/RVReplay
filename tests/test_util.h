#ifndef TEST_UTIL_H
#define TEST_UTIL_H


/* Must precede system headers for POSIX test helpers. */
#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>


#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(1); \
    } \
} while (0)

#define BASE UINT32_C(0x80000000)




static inline uint32_t imm(unsigned op, unsigned rd, unsigned f, unsigned rs, int value)
{
    return ((uint32_t)value & 4095) << 20 | rs << 15 | f << 12 | rd << 7 | op;
}


static inline uint32_t reg(unsigned f, unsigned f7)
{
    return f7 << 25 | 2u << 20 | 1u << 15 | f << 12 | 3u << 7 | 0x33;
}


static inline uint32_t store(unsigned f, unsigned rs, unsigned base, int offset)
{
    uint32_t v = (uint32_t)offset & 4095;
    return (v >> 5) << 25 | rs << 20 | base << 15 | f << 12 | (v & 31) << 7 | 0x23;
}


static inline uint32_t branch_regs(unsigned f, unsigned rs1, unsigned rs2, int offset)
{
    uint32_t v = (uint32_t)offset & 8191;
    return (v >> 12) << 31 | ((v >> 5) & 63) << 25 | rs2 << 20 | rs1 << 15 | f << 12 |
           ((v >> 1) & 15) << 8 | ((v >> 11) & 1) << 7 | 0x63;
}

static inline uint32_t branch(unsigned f, int offset)
{
    return branch_regs(f, 1, 2, offset);
}


static inline uint32_t jal(unsigned rd, int offset)
{
    uint32_t v = (uint32_t)offset & 0x1fffff;
    return (v >> 20) << 31 | ((v >> 1) & 1023) << 21 | ((v >> 11) & 1) << 20 |
           ((v >> 12) & 255) << 12 | rd << 7 | 0x6f;
}


static inline uint32_t csr(unsigned f, unsigned rd, unsigned rs1, unsigned addr)
{
    return addr << 20 | rs1 << 15 | f << 12 | rd << 7 | 0x73;
}


static inline uint32_t amo(unsigned f5, unsigned rd, unsigned rs1, unsigned rs2, unsigned order)
{
    return f5 << 27 | order << 25 | rs2 << 20 | rs1 << 15 | 2u << 12 | rd << 7 | 0x2f;
}

#endif
