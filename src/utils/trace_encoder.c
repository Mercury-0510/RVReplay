#include "trace_encoder.h"
#include <stdint.h>

enum ColumnMode { ZERO, XOR, DELTA };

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
    for (; word >= 128; word >>= 7) ++bytes;
    return bytes;
}

static uint8_t *put_varint(uint8_t *out, uint64_t word)
{
    for (; word >= 128; word >>= 7)
        *out++ = (uint8_t)(word | 128);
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
        if ((mask | delta) >= 128)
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
    uint8_t header[2 + (FRAME_FIELDS + 3) / 4] = {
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
        header[2 + field / 4] |= (uint8_t)(modes[field] << (2 * (field % 4)));
    }
    if (trace_write_bytes(file, header, sizeof(header)))
        return -1;

    uint8_t column[BLOCK_CYCLES * 10];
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
