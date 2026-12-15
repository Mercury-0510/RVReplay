#ifndef SIM_IMAGE_H
#define SIM_IMAGE_H

#include "memory.h"
#include "../core/core.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Image
{
    uint8_t *bytes;
    size_t size;
    bool is_elf;
    uint64_t entry;
    uint64_t exec_base;
    size_t count;
} Image;

typedef struct ImageOptions
{
    uint64_t load_base;
    uint64_t ram_size;
    uint64_t max_ram_size;
    bool load_base_given;
} ImageOptions;

/* Load a raw binary or ELF image into memory. Prints diagnostics and returns 0 on success,
 * -1 on failure. The caller must release image->bytes with image_discard(). */
int image_load(const char *path, const ImageOptions *options, Image *image, SimMemory *memory);
void image_discard(Image *image);

#endif
