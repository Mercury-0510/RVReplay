#include "trace_encoder.h"
#include <stdint.h>

enum ColumnMode { ZERO, XOR, DELTA };

enum
{
    VARINT_VALUE_BITS = 7,
    VARINT_VALUE_MASK = (1 << VARINT_VALUE_BITS) - 1,
    VARINT_CONTINUATION_BIT = 1 << VARINT_VALUE_BITS,
    VARINT_MAX_BYTES = 10,
    COUNT_BYTES = 2,
    MODE_BITS = 2,
    MODES_PER_BYTE = 8 / MODE_BITS
};

_Static_assert(BLOCK_CYCLES <= UINT16_MAX, "block cycle count must fit in 16 bits");

int trace_write_bytes(gzFile file, const void *data, unsigned size)
{
    return gzwrite(file, data, size) == (int)size ? 0 : -1;
}

static uint64_t zigzag_delta(uint64_t value, uint64_t previous)
{
    const uint64_t delta = value - previous;
    return (delta << 1) ^ (UINT64_C(0) - (delta >> 63));
}

static unsigned varint_size(uint64_t word)
{
    unsigned bytes = 1;
    for (; word >= VARINT_CONTINUATION_BIT; word >>= VARINT_VALUE_BITS) ++bytes;
    return bytes;
}

static uint8_t *put_varint(uint8_t *out, uint64_t word)
{
    for (; word >= VARINT_CONTINUATION_BIT; word >>= VARINT_VALUE_BITS)
        *out++ = (uint8_t)((word & VARINT_VALUE_MASK) | VARINT_CONTINUATION_BIT);
    *out++ = (uint8_t)word;
    return out;
}

static enum ColumnMode column_mode(const TraceBuffer *buffer, unsigned field)
{
    uint64_t previous = 0;
    unsigned xor_size = 0;
    unsigned delta_size = 0;
    for (unsigned row = 0; row < buffer->count; ++row)
    {
        const uint64_t value = buffer->frames[row][field];
        const uint64_t mask = value ^ previous;
        const uint64_t delta = zigzag_delta(value, previous);
        /* Equal one-byte costs cancel when comparing the two encodings. */
        if ((mask | delta) >= VARINT_CONTINUATION_BIT)
        {
            xor_size += varint_size(mask);
            delta_size += varint_size(delta);
        }
        previous = value;
    }
    return delta_size < xor_size ? DELTA : XOR;
}

int trace_encode_block(gzFile file, const TraceBuffer *buffer)
{
    if (buffer->count > BLOCK_CYCLES)
        return -1;
    uint8_t header[COUNT_BYTES + (FRAME_FIELDS + MODES_PER_BYTE - 1) / MODES_PER_BYTE] = {
        (uint8_t)buffer->count, (uint8_t)(buffer->count >> 8)
    };
    /* One contiguous pass skips strided encoding scans for all-zero columns. */
    uint64_t nonzero[FRAME_FIELDS] = {0};
    for (unsigned row = 0; row < buffer->count; ++row)
        for (unsigned field = 0; field < FRAME_FIELDS; ++field)
            nonzero[field] |= buffer->frames[row][field];
    enum ColumnMode modes[FRAME_FIELDS];
    for (unsigned field = 0; field < FRAME_FIELDS; ++field)
    {
        modes[field] = nonzero[field] ? column_mode(buffer, field) : ZERO;
        header[COUNT_BYTES + field / MODES_PER_BYTE] |=
            (uint8_t)(modes[field] << (MODE_BITS * (field % MODES_PER_BYTE)));
    }
    if (trace_write_bytes(file, header, sizeof(header)))
        return -1;

    uint8_t column[BLOCK_CYCLES * VARINT_MAX_BYTES];
    for (unsigned field = 0; field < FRAME_FIELDS; ++field)
    {
        if (modes[field] == ZERO) continue;
        uint8_t *out = column;
        uint64_t previous = 0;
        for (unsigned row = 0; row < buffer->count; ++row)
        {
            const uint64_t value = buffer->frames[row][field];
            out = put_varint(out, modes[field] == XOR ? value ^ previous : zigzag_delta(value, previous));
            previous = value;
        }
        if (trace_write_bytes(file, column, (unsigned)(out - column)))
            return -1;
    }
    return 0;
}
