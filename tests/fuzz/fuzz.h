#ifndef FREN_FUZZ_H
#define FREN_FUZZ_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A broken invariant is a finding, exactly like a crash. */
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "invariant broken: %s (%s:%d)\n", #cond, __FILE__, __LINE__); abort(); } \
} while (0)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#endif
