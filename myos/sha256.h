#ifndef SHA256_H
#define SHA256_H

#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t buffer[64];
    uint32_t buffer_length;
} SHA256_CTX;

void sha256_init(SHA256_CTX* ctx);
void sha256_update(SHA256_CTX* ctx, const uint8_t* data, uint32_t length);
void sha256_final(SHA256_CTX* ctx, uint8_t output[32]);
void sha256(const uint8_t* data, uint32_t length, uint8_t output[32]);

#endif