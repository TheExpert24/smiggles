#ifndef HMAC_H
#define HMAC_H

#include <stdint.h>

void hmac_sha256(
    const uint8_t* key,
    uint32_t key_length,
    const uint8_t* data,
    uint32_t data_length,
    uint8_t output[32]
);

#endif