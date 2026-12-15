#include "image.h"
#include "loader.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    DEFAULT_RAM_SIZE = 1 * 1024 * 1024,
    PAGE_SIZE = 4096
};

static int read_image_bytes(const char *path, Image *image)
{
    FILE *input = fopen(path, "rb");
    if (!input)
    {
        perror(path);
        return -1;
    }
    if (fseek(input, 0, SEEK_END))
    {
        fclose(input);
        return -1;
    }
    long length = ftell(input);
    if (length <= 0)
    {
        fputs("image must be nonempty\n", stderr);
        fclose(input);
        return -1;
    }
    rewind(input);

    uint8_t *bytes = malloc((size_t)length);
    if (!bytes)
    {
        fputs("out of memory\n", stderr);
        fclose(input);
        return -1;
    }
    if (fread(bytes, 1, (size_t)length, input) != (size_t)length)
    {
        fputs("cannot read image\n", stderr);
        free(bytes);
        fclose(input);
        return -1;
    }
    fclose(input);

    image->bytes = bytes;
    image->size = (size_t)length;
    image->is_elf = length >= 4 && !memcmp(bytes, "\x7f" "ELF", 4);
    return 0;
}

static void report_memory_init_failure(void)
{
    fputs("cannot initialize memory (check alignment, address range and device overlap)\n",
          stderr);
}

static void report_ram_limit(const char *subject, uint64_t max_ram_size)
{
    if (max_ram_size % (1024u * 1024u) == 0)
        fprintf(stderr, "%s than the %" PRIu64 " MiB limit\n",
                subject, max_ram_size / (1024u * 1024u));
    else
        fprintf(stderr, "%s than the %" PRIu64 "-byte limit\n", subject, max_ram_size);
}

static int load_raw(const ImageOptions *options, Image *image, SimMemory *memory)
{
    if (image->size % 4)
    {
        fputs("raw image length must be a multiple of 4 bytes\n", stderr);
        return -1;
    }
    uint64_t size = options->ram_size ? options->ram_size : DEFAULT_RAM_SIZE;
    if (image->size > size)
    {
        fputs("raw image does not fit RAM; raise --ram-size\n", stderr);
        return -1;
    }
    if (sim_memory_init(memory, options->load_base, (size_t)size))
    {
        report_memory_init_failure();
        return -1;
    }
    memcpy(memory->ram, image->bytes, image->size);
    image->exec_base = options->load_base;
    image->entry = options->load_base;
    image->count = image->size / 4;
    return 0;
}

static uint64_t elf_ram_size(const ImageOptions *options, const ElfImage *elf)
{
    if (options->ram_size)
        return options->ram_size;
    uint64_t needed = (uint64_t)elf->ram_limit - elf->ram_base;
    if (needed > options->max_ram_size) return UINT64_MAX;
    uint64_t size = (needed + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    return size > DEFAULT_RAM_SIZE ? size : DEFAULT_RAM_SIZE;
}

static int load_elf(const ImageOptions *options, Image *image, SimMemory *memory)
{
    if (options->load_base_given)
    {
        fputs("--base does not apply to an ELF image, which carries its own addresses\n",
              stderr);
        return -1;
    }
    const char *why = NULL;
    ElfImage elf;
    if (elf_parse(image->bytes, image->size, &elf, &why))
    {
        fprintf(stderr, "%s\n", why);
        return -1;
    }
    if (options->ram_size > options->max_ram_size)
    {
        report_ram_limit("requested RAM size exceeds", options->max_ram_size);
        return -1;
    }
    uint64_t size = elf_ram_size(options, &elf);
    if (size > options->max_ram_size)
    {
        report_ram_limit("ELF segments need more RAM", options->max_ram_size);
        return -1;
    }
    if (sim_memory_init(memory, elf.ram_base, (size_t)size))
    {
        report_memory_init_failure();
        return -1;
    }
    if (elf_load_segments(&elf, image->bytes, image->size, memory, &why))
    {
        fprintf(stderr, "%s\n", why);
        sim_memory_end(memory);
        return -1;
    }
    image->exec_base = elf.exec_base;
    image->entry = elf.entry;
    image->count = (elf.exec_limit - elf.exec_base) / 4;
    return 0;
}

int image_load(const char *path, const ImageOptions *options, Image *image, SimMemory *memory)
{
    if (read_image_bytes(path, image))
        return -1;
    return image->is_elf ? load_elf(options, image, memory)
                         : load_raw(options, image, memory);
}

void image_discard(Image *image)
{
    free(image->bytes);
    *image = (Image){0};
}
