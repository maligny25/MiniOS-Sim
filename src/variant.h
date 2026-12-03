#ifndef VARIANT_H
#define VARIANT_H

#include <stdint.h>

void gen_seed(uint32_t seed);
uint32_t gen_next(uint32_t k);
int run_variant(int argc, char *argv[]);

#endif