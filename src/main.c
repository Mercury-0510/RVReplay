#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>

#include "cli.h"
#include "core/csr.h"
#include "system/image.h"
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
    config->stop_pc_valid = true;
    return STATUS_DONE;
}

static void report_stats(const SimMachine *machine, const SimMemory *memory,
                         SimMachineResult result, int status)
{
    const CoreStats *stats = &machine->core.stats;
    const char *run_status = stop_signal ? "interrupted"
                           : result == SIM_MACHINE_TRAP ? "trap"
                           : status == STATUS_DONE ? "complete" : "timeout";
    fprintf(stderr, "clock=%" PRIu64 " retired=%" PRIu64
        " status=%s reads=%" PRIu64 " writes=%" PRIu64
        " device_reads=%" PRIu64 " device_writes=%" PRIu64
        " priv=%u satp=0x%" PRIx64
        " disk_reads=%" PRIu64 " disk_writes=%" PRIu64 " disk_errors=%" PRIu64
        " data_stalls=%" PRIu64 " forwarded_operands=%" PRIu64 " ex_flushes=%" PRIu64
        " branches=%" PRIu64 " branch_misses=%" PRIu64 "\n",
        machine->cpu.clock, stats->retired, run_status,
        memory->reads, memory->writes, memory->device_reads, memory->device_writes,
        machine->cpu.priv, machine->cpu.csr[CSR_SATP],
        memory->disk.reads, memory->disk.writes, memory->disk.errors,
        stats->stalls, stats->forwarded_operands, stats->flushes,
        stats->conditional_branches, stats->branch_mispredictions);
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
        uint64_t limit = cfg->throttle ? 1 : CLI_RUN_BATCH_CYCLES;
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

    report_stats(&machine, memory, result, status);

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
    int status = STATUS_DONE;
    const ImageOptions options = {
        .load_base = cfg.load_base,
        .ram_size = cfg.ram_size,
        .max_ram_size = CLI_MAX_RAM_SIZE,
        .load_base_given = cfg.load_base_given,
    };
    if (image_load(cfg.image, &options, &image, &memory))
        status = STATUS_CONFIG;
    if (!status)
        status = resolve_stop(&cfg, &image, &config);
    if (!status && cfg.disk && sim_virtio_open(&memory.disk, cfg.disk, cfg.disk_readonly))
    {
        fprintf(stderr, "cannot open disk: %s (need an existing regular, nonempty %u-byte image)\n",
                cfg.disk, (unsigned)VIRTIO_SECTOR_SIZE);
        status = STATUS_CONFIG;
    }
    if (!status)
        status = run_program(&cfg, &image, config, &memory);

    sim_memory_end(&memory);
    image_discard(&image);
    return status;
}
