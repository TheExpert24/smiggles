#include "hmac.h"
#include "sha256.h"

void hmac_sha256(
    const uint8_t* key,
    uint32_t key_length,
    const uint8_t* data,
    uint32_t data_length,
    uint8_t output[32]
) {
    uint8_t key_block[64] = {0};
    uint8_t inner_pad[64];
    uint8_t outer_pad[64];
    uint8_t inner_hash[32];

    if (key_length > 64) {
        sha256(key, key_length, key_block);
    } else if (key_length > 0) {
        for (uint32_t i = 0; i < key_length; i++)
            key_block[i] = key[i];
    }

    for (int i = 0; i < 64; i++) {
        inner_pad[i] = key_block[i] ^ 0x36;
        outer_pad[i] = key_block[i] ^ 0x5c;
    }

    SHA256_CTX ctx;

    sha256_init(&ctx);
    sha256_update(&ctx, inner_pad, 64);
    sha256_update(&ctx, data, data_length);
    sha256_final(&ctx, inner_hash);

    sha256_init(&ctx);
    sha256_update(&ctx, outer_pad, 64);
    sha256_update(&ctx, inner_hash, 32);
    sha256_final(&ctx, output);

    for (int i = 0; i < 64; i++) {
        key_block[i] = 0;
        inner_pad[i] = 0;
        outer_pad[i] = 0;
    }

    for (int i = 0; i < 32; i++)
        inner_hash[i] = 0;
}