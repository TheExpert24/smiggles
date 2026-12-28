#ifndef HKDF_H
#define HKDF_H

#include <stdint.h>

int hkdf_extract_sha256(

    const uint8_t* salt,

    uint32_t salt_length,

    const uint8_t* input_key,

    uint32_t input_key_length,

    uint8_t output[32]

);

int hkdf_sha256(
    const uint8_t* salt,
    uint32_t salt_length,
    const uint8_t* input_key,
    uint32_t input_key_length,
    const uint8_t* info,
    uint32_t info_length,
    uint8_t* output,
    uint32_t output_length
);
int hkdf_expand_sha256(
    const uint8_t prk[32],
    const uint8_t* info,
    uint32_t info_length,
    uint8_t* output,
    uint32_t output_length
);
#endif