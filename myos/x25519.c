#include "x25519.h"
#include "tweetnacl.h"

int x25519(
    uint8_t output[32],
    const uint8_t scalar[32],
    const uint8_t point[32]
) {
    if (!output || !scalar || !point)
        return -1;

    if (crypto_scalarmult(output, scalar, point) != 0)
        return -1;

    uint8_t result = 0;

    for (int i = 0; i < 32; i++)
        result |= output[i];

    if (result == 0)
        return -1;

    return 0;
}

int x25519_base(
    uint8_t output[32],
    const uint8_t scalar[32]
) {
    static const uint8_t basepoint[32] = {9};

    return x25519(output, scalar, basepoint);
}