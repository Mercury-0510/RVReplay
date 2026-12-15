#ifndef RISCVSIM_TRACE_ENCODER_H
#define RISCVSIM_TRACE_ENCODER_H

#include "trace_format.h"
#include <zlib.h>

typedef struct TraceBuffer
{
    uint64_t frames[BLOCK_CYCLES][FRAME_FIELDS];
    unsigned count;
} TraceBuffer;

int trace_write_bytes(gzFile file, const void *data, unsigned size);
/* Encode one RVT2 columnar block into file. Returns 0 on success, -1 on write error. */
int trace_encode_block(gzFile file, const TraceBuffer *buffer);

#endif
