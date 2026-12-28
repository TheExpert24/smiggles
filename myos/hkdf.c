#include "hkdf.h"
#include "hmac.h"
#include <stdint.h>

int hkdf_extract_sha256(
    const uint8_t* salt,
    uint32_t salt_length,
    const uint8_t* input_key,
    uint32_t input_key_length,
    uint8_t output[32]
) {
    if ((!input_key && input_key_length) || !output)
        return -1;

    uint8_t zero_salt[32] = {0};

    if (!salt || salt_length == 0) {
        salt = zero_salt;
        salt_length = 32;
    }

    hmac_sha256(salt, salt_length, input_key, input_key_length, output);

    for (int i = 0; i < 32; i++)
        zero_salt[i] = 0;

    return 0;
}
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
) {
    if ((!input_key && input_key_length) ||
        (!info && info_length) ||
        (!output && output_length) ||
        output_length > 255u * 32u ||
        info_length > 514u) {
        return -1;
    }
    uint8_t zero_salt[32] = {0};
    uint8_t prk[32];
    uint8_t previous[32];
    uint8_t block[32 + 514 + 1];

    if (!salt || salt_length == 0) {
        salt = zero_salt;
        salt_length = 32;
    }

    hmac_sha256(salt, salt_length, input_key, input_key_length, prk);

    uint32_t generated = 0;
    uint32_t previous_length = 0;
    uint8_t counter = 1;

    while (generated < output_length) {
        uint32_t block_length = 0;

        for (uint32_t i = 0; i < previous_length; i++)
            block[block_length++] = previous[i];

        for (uint32_t i = 0; i < info_length; i++)
            block[block_length++] = info[i];

        block[block_length++] = counter++;

        hmac_sha256(prk, 32, block, block_length, previous);

        previous_length = 32;

        uint32_t remaining = output_length - generated;
        uint32_t copy_length = remaining < 32 ? remaining : 32;

        for (uint32_t i = 0; i < copy_length; i++)
            output[generated++] = previous[i];
    }

    for (int i = 0; i < 32; i++) {
        prk[i] = 0;
        previous[i] = 0;
    }

    for (uint32_t i = 0; i < sizeof(block); i++)
        block[i] = 0;

    return 0;
}
int hkdf_expand_sha256(
    const uint8_t prk[32],
    const uint8_t* info,
    uint32_t info_length,
    uint8_t* output,
    uint32_t output_length
) {
    if (!prk ||
        (!info && info_length) ||
        (!output && output_length) ||
        output_length > 255u * 32u ||
        info_length > 514u)
        return -1;

    uint8_t previous[32];
    uint8_t block[32 + 514 + 1];

    uint32_t generated = 0;
    uint32_t previous_length = 0;
    uint8_t counter = 1;

    while (generated < output_length) {
        uint32_t block_length = 0;

        for (uint32_t i = 0; i < previous_length; i++)
            block[block_length++] = previous[i];

        for (uint32_t i = 0; i < info_length; i++)
            block[block_length++] = info[i];

        block[block_length++] = counter++;

        hmac_sha256(prk, 32, block, block_length, previous);

        previous_length = 32;

        uint32_t remaining = output_length - generated;
        uint32_t copy_length = remaining < 32 ? remaining : 32;

        for (uint32_t i = 0; i < copy_length; i++)
            output[generated++] = previous[i];
    }

    for (int i = 0; i < 32; i++)
        previous[i] = 0;

    for (uint32_t i = 0; i < sizeof(block); i++)
        block[i] = 0;

    return 0;
}