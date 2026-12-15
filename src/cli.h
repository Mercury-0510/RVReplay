#ifndef RISCVSIM_CLI_H
#define RISCVSIM_CLI_H

#include "core/branch_predictor.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CLI_MAX_RAM_SIZE (256u * 1024u * 1024u)
#define CLI_DEFAULT_LOAD_BASE 0x80000000
#define CLI_DEFAULT_MAX_CYCLES 100000
#define CLI_RUN_BATCH_CYCLES 100000
#define CLI_STRINGIFY_(value) #value
#define CLI_STRINGIFY(value) CLI_STRINGIFY_(value)

typedef struct CliConfig
{
    const char *image;
    const char *trace;
    const char *stop;
    const char *disk;
    bool disk_readonly;
    uint64_t load_base;
    size_t ram_size;
    uint64_t cycles;
    uint64_t throttle; /* --throttle：每秒推进多少个模拟周期，0 = 不限速 */
    bool load_base_given;
    BranchPredictionMode branch_prediction;
} CliConfig;

typedef enum ParseResult
{
    PARSE_OK,
    PARSE_HELP,
    PARSE_ERROR
} ParseResult;

ParseResult cli_parse_options(int argc, char **argv, CliConfig *cfg);

int cli_parse_number(const char *s, uint64_t *out);

#endif
