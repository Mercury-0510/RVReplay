#ifndef RISCVSIM_CLI_H
#define RISCVSIM_CLI_H

#include "core/branch_predictor.h"

#include <stddef.h>
#include <stdint.h>

#define CLI_MAX_RAM_SIZE (256u * 1024u * 1024u)

typedef struct CliConfig
{
    const char *image;
    const char *trace;
    const char *stop;
    const char *disk;
    int disk_readonly;
    uint64_t load_base;
    size_t ram_size;
    uint64_t cycles;
    uint64_t throttle; /* --throttle：每秒推进多少个模拟周期，0 = 不限速 */
    int load_base_given;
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
