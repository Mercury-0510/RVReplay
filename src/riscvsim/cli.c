#include "cli.h"
#include "core/xlen.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "utils/trace.h"

#if RISCV_XLEN == 64
#define ARCH_NAME "RV64IMA"
#else
#define ARCH_NAME "RV32IMA"
#endif

static const char USAGE[] =
    ARCH_NAME " simulator\n"
    "sim IMAGE [--trace-json FILE] [--base ADDRESS] [--ram-size BYTES]\n"
    "    [--max-cycles N] [--throttle CYCLES_PER_SEC]\n"
    "    [--stop-pc ADDRESS|SYMBOL] [--stage-trace]\n"
    "    [--disk FILE] [--disk-readonly]\n"
    "IMAGE is a matching ELF executable or a raw little-endian RISC-V image;\n"
    "raw images load at --base, ELF images use the addresses they carry.\n"
    "SYMBOL is looked up in the ELF symbol table.\n"
    "Raw image end drains the pipeline; ELF execution is not bounded by its text window.\n"
    "stop-pc stops AFTER retirement; ELF runs otherwise stop on trap or cycle limit.\n"
    "Throttle slows the simulation to CYCLES_PER_SEC for live terminal demos.\n"
    "--disk attaches an existing raw disk image; writes persist unless --disk-readonly.\n"
    "Ctrl-C stops cleanly and prints statistics.\n"
#if !ENABLE_TRACE
    "This build has tracing disabled; --stage-trace and --trace-json are rejected.\n"
#endif
    "Exit: 0 completed, 1 trap, 2 configuration/I/O error, 3 timeout, 128+signal interrupted.\n";

int cli_parse_number(const char *s, uint64_t *out)
{
    char *end;
    if (!*s || *s == '-')
        return -1;
    errno = 0;
    unsigned long long n = strtoull(s, &end, 0);
    if (errno || *end)
        return -1;
    *out = n;
    return 0;
}

typedef struct OptionSpec
{
    const char *name;
    int has_value;
    int id;
} OptionSpec;

enum
{
    OPT_HELP,
    OPT_TRACE_JSON,
    OPT_BASE,
    OPT_RAM_SIZE,
    OPT_MAX_CYCLES,
    OPT_THROTTLE,
    OPT_STOP_PC,
    OPT_DISK,
    OPT_DISK_READONLY,
    OPT_STAGE_TRACE
};

static const OptionSpec OPTION_SPECS[] = {
    {"--help", 0, OPT_HELP},
    {"--stage-trace", 0, OPT_STAGE_TRACE},
    {"--trace-json", 1, OPT_TRACE_JSON},
    {"--base", 1, OPT_BASE},
    {"--ram-size", 1, OPT_RAM_SIZE},
    {"--max-cycles", 1, OPT_MAX_CYCLES},
    {"--throttle", 1, OPT_THROTTLE},
    {"--stop-pc", 1, OPT_STOP_PC},
    {"--disk", 1, OPT_DISK},
    {"--disk-readonly", 0, OPT_DISK_READONLY},
};

static const OptionSpec *find_option(const char *name)
{
    size_t count = sizeof(OPTION_SPECS) / sizeof(OPTION_SPECS[0]);
    for (size_t i = 0; i < count; i++)
        if (!strcmp(OPTION_SPECS[i].name, name))
            return &OPTION_SPECS[i];
    return NULL;
}

ParseResult cli_parse_options(int argc, char **argv, CliConfig *cfg)
{
    *cfg = (CliConfig){.load_base = UINT32_C(0x80000000), .cycles = 100000};

    for (int i = 1; i < argc; i++)
    {
        const char *arg = argv[i];
        const OptionSpec *spec = arg[0] == '-' ? find_option(arg) : NULL;
        if (arg[0] == '-' && !spec)
        {
            fprintf(stderr, "unknown option: %s\n", arg);
            return PARSE_ERROR;
        }

        const char *value = NULL;
        if (spec && spec->has_value)
        {
            if (++i == argc)
            {
                fprintf(stderr, "missing value for %s\n", arg);
                return PARSE_ERROR;
            }
            value = argv[i];
        }

        uint64_t parsed;
        switch (spec ? spec->id : -1)
        {
        case OPT_HELP:
            fputs(USAGE, stdout);
            return PARSE_HELP;
        case OPT_STAGE_TRACE:
            cfg->stage_trace = 1;
            break;
        case OPT_TRACE_JSON:
            cfg->trace = value;
            break;
        case OPT_STOP_PC:
            cfg->stop = value;
            break;
        case OPT_DISK:
            cfg->disk = value;
            break;
        case OPT_DISK_READONLY:
            cfg->disk_readonly = 1;
            break;
        case OPT_BASE:
            if (cli_parse_number(value, &parsed) || parsed > RV_MASK)
            {
                fprintf(stderr, "invalid --base: %s\n", value);
                return PARSE_ERROR;
            }
            cfg->load_base = parsed;
            cfg->load_base_given = 1;
            break;
        case OPT_RAM_SIZE:

            if (cli_parse_number(value, &parsed) || !parsed || parsed > CLI_MAX_RAM_SIZE)
            {
                fprintf(stderr, "invalid --ram-size: %s\n", value);
                return PARSE_ERROR;
            }
            cfg->ram_size = (size_t)parsed;
            break;
        case OPT_MAX_CYCLES:
            if (cli_parse_number(value, &parsed) || !parsed)
            {
                fprintf(stderr, "invalid --max-cycles: %s\n", value);
                return PARSE_ERROR;
            }
            cfg->cycles = parsed;
            break;
        case OPT_THROTTLE:
            if (cli_parse_number(value, &parsed))
            {
                fprintf(stderr, "invalid --throttle: %s\n", value);
                return PARSE_ERROR;
            }
            cfg->throttle = parsed;
            break;
        default:
            if (cfg->image)
            {
                fprintf(stderr, "unexpected extra argument: %s\n", arg);
                return PARSE_ERROR;
            }
            cfg->image = arg;
            break;
        }
    }

    if (!cfg->image)
    {
        fputs("missing image path; use --help\n", stderr);
        return PARSE_ERROR;
    }

    if (cfg->disk_readonly && !cfg->disk)
    {
        fputs("--disk-readonly requires --disk\n", stderr);
        return PARSE_ERROR;
    }
    struct stat input_stat, output_stat;
    int same_trace = cfg->trace && (!strcmp(cfg->image, cfg->trace) ||
        (!stat(cfg->image, &input_stat) && !stat(cfg->trace, &output_stat) &&
         input_stat.st_dev == output_stat.st_dev && input_stat.st_ino == output_stat.st_ino));
    if (cfg->trace && cfg->disk)
        same_trace |= !strcmp(cfg->disk, cfg->trace) ||
            (!stat(cfg->disk, &input_stat) && !stat(cfg->trace, &output_stat) &&
             input_stat.st_dev == output_stat.st_dev && input_stat.st_ino == output_stat.st_ino);
    if (same_trace)
    {
        fputs("trace output must differ from input image and disk\n", stderr);
        return PARSE_ERROR;
    }
    if (cfg->disk && (!strcmp(cfg->image, cfg->disk) ||
        (!stat(cfg->image, &input_stat) && !stat(cfg->disk, &output_stat) &&
         input_stat.st_dev == output_stat.st_dev && input_stat.st_ino == output_stat.st_ino)))
    {
        fputs("disk must differ from executable image\n", stderr);
        return PARSE_ERROR;
    }

#if !ENABLE_TRACE

    if (cfg->stage_trace || cfg->trace)
    {
        fprintf(stderr, "%s is disabled in this build; reconfigure with -DENABLE_TRACE=ON\n",
                cfg->stage_trace ? "--stage-trace" : "--trace-json");
        return PARSE_ERROR;
    }
#endif

    return PARSE_OK;
}
