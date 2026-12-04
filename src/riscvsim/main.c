#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#include "cli.h"
#include "core/csr.h"
#include "system/machine.h"
#include "system/loader.h"
#include "system/memory.h"
#include "utils/trace.h"

enum
{
    STATUS_DONE = 0,
    STATUS_TRAP = 1,
    STATUS_CONFIG = 2,
    STATUS_TIMEOUT = 3
};

static volatile sig_atomic_t stop_signal;

static void request_stop(int signal_number)
{
    if (!stop_signal)
        stop_signal = signal_number;
}

enum
{
    DEFAULT_RAM_SIZE = 1 * 1024 * 1024,
    PAGE_SIZE = 4096
};

typedef struct Image
{
    uint8_t *bytes;
    size_t size;
    int is_elf;
    uint64_t entry;
    uint64_t exec_base;
    size_t count;
} Image;

static int load_image(const char *path, Image *image)
{
    FILE *input = fopen(path, "rb");
    if (!input)
    {
        perror(path);
        return STATUS_CONFIG;
    }
    if (fseek(input, 0, SEEK_END))
    {
        fclose(input);
        return STATUS_CONFIG;
    }
    long length = ftell(input);
    if (length <= 0)
    {
        fputs("image must be nonempty\n", stderr);
        fclose(input);
        return STATUS_CONFIG;
    }
    rewind(input);

    uint8_t *bytes = malloc((size_t)length);
    if (!bytes)
    {
        fputs("out of memory\n", stderr);
        fclose(input);
        return STATUS_CONFIG;
    }
    if (fread(bytes, 1, (size_t)length, input) != (size_t)length)
    {
        fputs("cannot read image\n", stderr);
        free(bytes);
        fclose(input);
        return STATUS_CONFIG;
    }
    fclose(input);

    image->bytes = bytes;
    image->size = (size_t)length;

    image->is_elf = length >= 4 && !memcmp(bytes, "\x7f" "ELF", 4);
    return STATUS_DONE;
}

static int load_raw(const CliConfig *cfg, Image *image, SimMemory *memory)
{
    if (image->size % 4)
    {
        fputs("raw image length must be a multiple of 4 bytes\n", stderr);
        return STATUS_CONFIG;
    }
    uint64_t size = cfg->ram_size ? cfg->ram_size : DEFAULT_RAM_SIZE;
    if (image->size > size)
    {
        fputs("raw image does not fit RAM; raise --ram-size\n", stderr);
        return STATUS_CONFIG;
    }
    if (sim_memory_init(memory, cfg->load_base, (size_t)size))
    {
        fputs("cannot initialize memory (check alignment, address range and device overlap)\n",
              stderr);
        return STATUS_CONFIG;
    }
    memcpy(memory->ram, image->bytes, image->size);
    image->exec_base = cfg->load_base;
    image->entry = cfg->load_base;
    image->count = image->size / 4;
    return STATUS_DONE;
}

static uint64_t elf_ram_size(const CliConfig *cfg, const ElfImage *elf)
{
    if (cfg->ram_size)
        return cfg->ram_size;
    uint64_t needed = (uint64_t)elf->ram_limit - elf->ram_base;
    if (needed > CLI_MAX_RAM_SIZE) return UINT64_MAX;
    uint64_t size = (needed + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    return size > DEFAULT_RAM_SIZE ? size : DEFAULT_RAM_SIZE;
}

static int load_elf(const CliConfig *cfg, Image *image, SimMemory *memory)
{
    if (cfg->load_base_given)
    {
        fputs("--base does not apply to an ELF image, which carries its own addresses\n",
              stderr);
        return STATUS_CONFIG;
    }
    const char *why = NULL;
    ElfImage elf;
    if (elf_parse(image->bytes, image->size, &elf, &why))
    {
        fprintf(stderr, "%s\n", why);
        return STATUS_CONFIG;
    }
    uint64_t size = elf_ram_size(cfg, &elf);
    if (size > CLI_MAX_RAM_SIZE)
    {
        fputs("ELF segments need more RAM than the 256 MiB limit\n", stderr);
        return STATUS_CONFIG;
    }
    if (sim_memory_init(memory, elf.ram_base, (size_t)size))
    {
        fputs("cannot initialize memory (check alignment, address range and device overlap)\n",
              stderr);
        return STATUS_CONFIG;
    }
    if (elf_load_segments(&elf, image->bytes, image->size, memory, &why))
    {
        fprintf(stderr, "%s\n", why);
        sim_memory_end(memory);
        return STATUS_CONFIG;
    }
    image->exec_base = elf.exec_base;
    image->entry = elf.entry;
    image->count = (elf.exec_limit - elf.exec_base) / 4;
    return STATUS_DONE;
}

static int resolve_stop(const CliConfig *cfg, const Image *image, CoreConfig *config)
{
    config->stop_pc = 0;
    config->stop_pc_valid = 0;
    if (!cfg->stop)
        return STATUS_DONE;

    uint64_t value;
    if (!cli_parse_number(cfg->stop, &value))
    {
        if (value > RV_MASK) return STATUS_CONFIG;
        config->stop_pc = value;
    }
    else if (!image->is_elf)
    {
        fputs("raw image has no symbol table; --stop-pc takes a number\n", stderr);
        return STATUS_CONFIG;
    }
    else
    {
        const char *why = NULL;
        if (elf_find_symbol(image->bytes, image->size, cfg->stop, &config->stop_pc, &why))
        {
            fprintf(stderr, "%s: %s\n", cfg->stop, why);
            return STATUS_CONFIG;
        }
    }
    if (config->stop_pc & 3)
    {
        fprintf(stderr, "stop-pc must be 4-byte aligned: %s\n", cfg->stop);
        return STATUS_CONFIG;
    }
    config->stop_pc_valid = 1;
    return STATUS_DONE;
}

static int run_program(const CliConfig *cfg, const Image *image, CoreConfig config,
                       SimMemory *memory)
{
    TraceWriter *out = NULL;
#if ENABLE_TRACE
    out = cfg->trace ? trace_open(cfg->trace, cfg->branch_prediction) : NULL;
    if (cfg->trace && !out)
    {
        perror(cfg->trace);
        return STATUS_CONFIG;
    }
#endif

    sim_uart_attach(&memory->uart, 0, stdout);
    config.unrestricted_fetch = image->is_elf;
    config.branch_prediction = cfg->branch_prediction;
    SimMachine machine;
    sim_machine_init(&machine, memory, &(SimMachineSetup){
        .count = image->count,
        .base = image->exec_base,
        .entry = image->entry,
        .trace = out,
        .config = config,
        .throttle = cfg->throttle,
    });
    stop_signal = 0;
    struct sigaction action = {.sa_handler = request_stop, .sa_flags = SA_RESTART};
    /* Either stop signal may arrive while the first one is being recorded. */
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask, SIGINT);
    sigaddset(&action.sa_mask, SIGTERM);
    struct sigaction old_int, old_term;
    const int restore_int = sigaction(SIGINT, &action, &old_int) == 0;
    const int restore_term = sigaction(SIGTERM, &action, &old_term) == 0;
    SimMachineResult result = SIM_MACHINE_TIMEOUT;
    for (uint64_t remaining = cfg->cycles; remaining && !stop_signal;)
    {
        uint64_t limit = cfg->throttle ? 1 : 100000;
        uint64_t batch = remaining < limit ? remaining : limit;
        result = sim_machine_run(&machine, batch);
        remaining -= batch;
#if ENABLE_TRACE
        if (trace_failed(out)) break;
#endif
        if (result != SIM_MACHINE_TIMEOUT)
            break;
    }
    int status = result == SIM_MACHINE_TRAP ? STATUS_TRAP
               : result == SIM_MACHINE_COMPLETE ? STATUS_DONE : STATUS_TIMEOUT;

    const CoreStats *stats = &machine.core.stats;
    fprintf(stderr, "clock=%" PRIu64 " retired=%" PRIu64
        " status=%s reads=%" PRIu64 " writes=%" PRIu64
        " device_reads=%" PRIu64 " device_writes=%" PRIu64
        " priv=%u satp=0x%" PRIx64
        " disk_reads=%" PRIu64 " disk_writes=%" PRIu64 " disk_errors=%" PRIu64
        " data_stalls=%" PRIu64 " forwarded_operands=%" PRIu64 " ex_flushes=%" PRIu64
        " branches=%" PRIu64 " branch_misses=%" PRIu64 "\n",
        machine.cpu.clock, stats->retired,
        stop_signal ? "interrupted" : result == SIM_MACHINE_TRAP ? "trap" :
        status == STATUS_DONE ? "complete" : "timeout",
        memory->reads, memory->writes, memory->device_reads, memory->device_writes,
        machine.cpu.priv, machine.cpu.csr[CSR_SATP],
        memory->disk.reads, memory->disk.writes, memory->disk.errors,
        stats->stalls, stats->forwarded_operands, stats->flushes,
        stats->conditional_branches, stats->branch_mispredictions);

    if (sim_virtio_close(&memory->disk) || memory->disk.failed)
    {
        fputs("disk backend I/O failed\n", stderr);
        status = STATUS_CONFIG;
    }
    if (memory->uart.failed) status = STATUS_CONFIG;
    if (result == SIM_MACHINE_TRAP)
        fprintf(stderr, "trap: pc=0x%" PRIx64 " cause=%" PRIu64 " tval=0x%" PRIx64 "\n",
                machine.cpu.trap_pc, machine.cpu.trap_cause, machine.cpu.trap_value);

#if ENABLE_TRACE
    if (trace_close(out))
    {
        fprintf(stderr, "cannot write trace: %s\n", cfg->trace);
        status = STATUS_CONFIG;
    }
#endif

    if (stop_signal && status != STATUS_CONFIG)
        status = 128 + stop_signal;
    /* Keep the handlers active until the disk and gzip stream are closed. */
    if (restore_int) sigaction(SIGINT, &old_int, NULL);
    if (restore_term) sigaction(SIGTERM, &old_term, NULL);
    return status;
}

int main(int argc, char **argv)
{
    CliConfig cfg;
    ParseResult result = cli_parse_options(argc, argv, &cfg);
    if (result != PARSE_OK)
        return result == PARSE_HELP ? STATUS_DONE : STATUS_CONFIG;

    Image image = {0};
    SimMemory memory = {0};
    CoreConfig config = {0};
    int status = load_image(cfg.image, &image);
    if (!status)
        status = image.is_elf ? load_elf(&cfg, &image, &memory)
                              : load_raw(&cfg, &image, &memory);
    if (!status)
        status = resolve_stop(&cfg, &image, &config);
    if (!status && cfg.disk && sim_virtio_open(&memory.disk, cfg.disk, cfg.disk_readonly))
    {
        fprintf(stderr, "cannot open disk: %s (need an existing regular, nonempty 512-byte image)\n",
                cfg.disk);
        status = STATUS_CONFIG;
    }
    if (!status)
        status = run_program(&cfg, &image, config, &memory);

    sim_memory_end(&memory);
    free(image.bytes);
    return status;
}
