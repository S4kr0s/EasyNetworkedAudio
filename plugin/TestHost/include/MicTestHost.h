#pragma once
#include <CoreFoundation/CoreFoundation.h>

// Test-only. Load the new bundle in this process, without installing it or
// touching the real audio service. Returns zero if the HAL contract is wrong.
uint64_t enaTestLoad(const char *binary);
int32_t enaTestTransfer(CFDataRef block, float *input, size_t sampleCount);
