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
    "Usage: simulator IMAGE [OPTIONS]\n"
    "IMAGE is a matching ELF executable or a raw little-endian binary.\n"
    "\nOptions\n"
    "  --stop-pc ADDRESS|SYMBOL  Stop after the specified instruction retires.\n"
    "  --max-cycles N           Limit the run to N cycles (default: "
    CLI_STRINGIFY(CLI_DEFAULT_MAX_CYCLES) ").\n"
    "  --base ADDRESS           Load address for a raw image (default: "
    CLI_STRINGIFY(CLI_DEFAULT_LOAD_BASE) ").\n"
    "  --ram-size BYTES         Override the guest RAM size.\n"
    "  --disk FILE              Attach an existing raw disk image. Writes persist.\n"
    "  --disk-readonly          Attach the disk read-only.\n"
    "  --throttle CPS           Limit simulated cycles per second. Zero runs at full speed.\n"
    "  --branch-predictor MODE  none, static, 1bit, or 2bit (default).\n"
#if ENABLE_TRACE
    "  --trace FILE             Write compressed per-cycle state and events (.rvt).\n"
#else
    "This build has tracing disabled.\n"
#endif
    "\nExit: 0 completed, 1 trap, 2 configuration/I/O error, 3 timeout, 128+signal interrupted.\n";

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
    bool has_value;
    int id;
} OptionSpec;

enum
{
    OPT_HELP,
    OPT_TRACE,
    OPT_BASE,
    OPT_RAM_SIZE,
    OPT_MAX_CYCLES,
    OPT_THROTTLE,
    OPT_STOP_PC,
    OPT_DISK,
    OPT_DISK_READONLY,
    OPT_BRANCH_PREDICTOR
};

static const OptionSpec OPTION_SPECS[] = {
    {"--help", false, OPT_HELP},
    {"--trace", true, OPT_TRACE},
    {"--base", true, OPT_BASE},
    {"--ram-size", true, OPT_RAM_SIZE},
    {"--max-cycles", true, OPT_MAX_CYCLES},
    {"--throttle", true, OPT_THROTTLE},
    {"--stop-pc", true, OPT_STOP_PC},
    {"--disk", true, OPT_DISK},
    {"--disk-readonly", false, OPT_DISK_READONLY},
    {"--branch-predictor", true, OPT_BRANCH_PREDICTOR},
};

static const OptionSpec *find_option(const char *name)
{
    size_t count = sizeof(OPTION_SPECS) / sizeof(OPTION_SPECS[0]);
    for (size_t i = 0; i < count; i++)
        if (!strcmp(OPTION_SPECS[i].name, name))
            return &OPTION_SPECS[i];
    return NULL;
}

static int same_file(const char *left, const char *right)
{
    struct stat a, b;
    return left && right && (!strcmp(left, right) ||
        (!stat(left, &a) && !stat(right, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino));
}

ParseResult cli_parse_options(int argc, char **argv, CliConfig *cfg)
{
    *cfg = (CliConfig){
        .load_base = CLI_DEFAULT_LOAD_BASE,
        .cycles = CLI_DEFAULT_MAX_CYCLES,
        .branch_prediction = BRANCH_PREDICT_TWO_BIT,
    };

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
        case OPT_TRACE:
            cfg->trace = value;
            break;
        case OPT_STOP_PC:
            cfg->stop = value;
            break;
        case OPT_DISK:
            cfg->disk = value;
            break;
        case OPT_DISK_READONLY:
            cfg->disk_readonly = true;
            break;
        case OPT_BRANCH_PREDICTOR:
            if (!strcmp(value, "none"))
                cfg->branch_prediction = BRANCH_PREDICT_NONE;
            else if (!strcmp(value, "static"))
                cfg->branch_prediction = BRANCH_PREDICT_STATIC;
            else if (!strcmp(value, "1bit"))
                cfg->branch_prediction = BRANCH_PREDICT_ONE_BIT;
            else if (!strcmp(value, "2bit"))
                cfg->branch_prediction = BRANCH_PREDICT_TWO_BIT;
            else
            {
                fprintf(stderr, "invalid --branch-predictor: %s (use none, static, 1bit, or 2bit)\n",
                        value);
                return PARSE_ERROR;
            }
            break;
        case OPT_BASE:
            if (cli_parse_number(value, &parsed) || parsed > RV_MASK)
            {
                fprintf(stderr, "invalid --base: %s\n", value);
                return PARSE_ERROR;
            }
            cfg->load_base = parsed;
            cfg->load_base_given = true;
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
    if (same_file(cfg->image, cfg->trace) || same_file(cfg->disk, cfg->trace))
    {
        fputs("trace output must differ from input image and disk\n", stderr);
        return PARSE_ERROR;
    }
    if (same_file(cfg->image, cfg->disk))
    {
        fputs("disk must differ from executable image\n", stderr);
        return PARSE_ERROR;
    }

#if !ENABLE_TRACE
    if (cfg->trace)
    {
        fputs("--trace is disabled in this build; reconfigure with -DENABLE_TRACE=ON\n", stderr);
        return PARSE_ERROR;
    }
#endif

    return PARSE_OK;
}
