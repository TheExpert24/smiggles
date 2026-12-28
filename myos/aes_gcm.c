#include "aes_gcm.h"

static const uint8_t sbox[256] = {
0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static uint8_t xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b));
}

static void aes_expand(const uint8_t key[16], uint8_t round[176]) {
    static const uint8_t rcon[10] = {
        1,2,4,8,16,32,64,128,27,54
    };

    for (int i = 0; i < 16; i++)
        round[i] = key[i];

    int generated = 16;
    int r = 0;
    uint8_t t[4];

    while (generated < 176) {
        for (int i = 0; i < 4; i++)
            t[i] = round[generated - 4 + i];

        if ((generated & 15) == 0) {
            uint8_t x = t[0];
            t[0] = sbox[t[1]] ^ rcon[r++];
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[x];
        }

        for (int i = 0; i < 4; i++) {
            round[generated] = round[generated - 16] ^ t[i];
            generated++;
        }
    }
}

static void aes_add(uint8_t s[16], const uint8_t *k) {
    for (int i = 0; i < 16; i++)
        s[i] ^= k[i];
}

static void aes_sub(uint8_t s[16]) {
    for (int i = 0; i < 16; i++)
        s[i] = sbox[s[i]];
}

static void aes_shift(uint8_t s[16]) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++)
        t[i] = s[i];

    s[0]=t[0]; s[1]=t[5]; s[2]=t[10]; s[3]=t[15];
    s[4]=t[4]; s[5]=t[9]; s[6]=t[14]; s[7]=t[3];
    s[8]=t[8]; s[9]=t[13]; s[10]=t[2]; s[11]=t[7];
    s[12]=t[12]; s[13]=t[1]; s[14]=t[6]; s[15]=t[11];
}

static void aes_mix(uint8_t s[16]) {
    for (int i = 0; i < 16; i += 4) {
        uint8_t a=s[i], b=s[i+1], c=s[i+2], d=s[i+3];
        uint8_t x=a^b^c^d;
        s[i]   ^= x ^ xtime(a^b);
        s[i+1] ^= x ^ xtime(b^c);
        s[i+2] ^= x ^ xtime(c^d);
        s[i+3] ^= x ^ xtime(d^a);
    }
}

static void aes_block(const uint8_t in[16], uint8_t out[16],
                      const uint8_t round[176]) {
    uint8_t s[16];

    for (int i = 0; i < 16; i++)
        s[i] = in[i];

    aes_add(s, round);

    for (int r = 1; r < 10; r++) {
        aes_sub(s);
        aes_shift(s);
        aes_mix(s);
        aes_add(s, round + r * 16);
    }

    aes_sub(s);
    aes_shift(s);
    aes_add(s, round + 160);

    for (int i = 0; i < 16; i++)
        out[i] = s[i];
}

static void xor16(uint8_t a[16], const uint8_t b[16]) {
    for (int i = 0; i < 16; i++)
        a[i] ^= b[i];
}

static void gcm_mul(uint8_t x[16], const uint8_t y[16]) {
    uint8_t z[16] = {0};
    uint8_t v[16];

    for (int i = 0; i < 16; i++)
        v[i] = y[i];

    for (int i = 0; i < 128; i++) {
        if ((x[i >> 3] >> (7 - (i & 7))) & 1)
            xor16(z, v);

        uint8_t lsb = v[15] & 1;

        for (int j = 15; j > 0; j--)
            v[j] = (uint8_t)((v[j] >> 1) | (v[j-1] << 7));

        v[0] >>= 1;

        if (lsb)
            v[0] ^= 0xe1;
    }

    for (int i = 0; i < 16; i++)
        x[i] = z[i];
}

static void ghash_part(uint8_t state[16], const uint8_t h[16],
                       const uint8_t *data, size_t length) {
    while (length >= 16) {
        xor16(state, data);
        gcm_mul(state, h);
        data += 16;
        length -= 16;
    }

    if (length) {
        uint8_t block[16] = {0};

        for (size_t i = 0; i < length; i++)
            block[i] = data[i];

        xor16(state, block);
        gcm_mul(state, h);
    }
}

static void put64(uint8_t out[8], uint64_t x) {
    for (int i = 7; i >= 0; i--) {
        out[i] = (uint8_t)x;
        x >>= 8;
    }
}

static void increment32(uint8_t counter[16]) {
    for (int i = 15; i >= 12; i--) {
        counter[i]++;
        if (counter[i])
            break;
    }
}

static int valid_args(const uint8_t *key, const uint8_t *nonce,
                      const uint8_t *aad, size_t aad_length,
                      const uint8_t *input, size_t input_length,
                      const uint8_t *output, const uint8_t *tag) {
    if (!key || !nonce || !tag)
        return 0;
    if (aad_length && !aad)
        return 0;
    if (input_length && (!input || !output))
        return 0;
    if (input_length > 0xfffffffeULL * 16ULL)
        return 0;
    if (aad_length > UINT64_MAX / 8 || input_length > UINT64_MAX / 8)
        return 0;
    return 1;
}

static void gcm_tag(const uint8_t round[176], const uint8_t nonce[12],
                    const uint8_t *aad, size_t aad_length,
                    const uint8_t *ciphertext, size_t ciphertext_length,
                    uint8_t tag[16]) {
    uint8_t h[16] = {0};
    uint8_t state[16] = {0};
    uint8_t j0[16] = {0};
    uint8_t lengths[16];

    aes_block(h, h, round);
    ghash_part(state, h, aad, aad_length);
    ghash_part(state, h, ciphertext, ciphertext_length);

    put64(lengths, (uint64_t)aad_length * 8);
    put64(lengths + 8, (uint64_t)ciphertext_length * 8);

    xor16(state, lengths);
    gcm_mul(state, h);

    for (int i = 0; i < 12; i++)
        j0[i] = nonce[i];

    j0[15] = 1;
    aes_block(j0, tag, round);
    xor16(tag, state);
}

static void gcm_crypt(const uint8_t round[176], const uint8_t nonce[12],
                      const uint8_t *input, size_t length,
                      uint8_t *output) {
    uint8_t counter[16] = {0};
    uint8_t stream[16];

    for (int i = 0; i < 12; i++)
        counter[i] = nonce[i];

    counter[15] = 1;

    while (length) {
        increment32(counter);
        aes_block(counter, stream, round);

        size_t n = length < 16 ? length : 16;

        for (size_t i = 0; i < n; i++)
            output[i] = input[i] ^ stream[i];

        input += n;
        output += n;
        length -= n;
    }
}

int aes128_gcm_encrypt(
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t *aad,
    size_t aad_length,
    const uint8_t *plaintext,
    size_t plaintext_length,
    uint8_t *ciphertext,
    uint8_t tag[16]) {

    if (!valid_args(key, nonce, aad, aad_length,
                    plaintext, plaintext_length, ciphertext, tag))
        return -1;

    uint8_t round[176];
    aes_expand(key, round);

    gcm_crypt(round, nonce, plaintext, plaintext_length, ciphertext);
    gcm_tag(round, nonce, aad, aad_length, ciphertext, plaintext_length, tag);

    return 0;
}

int aes128_gcm_decrypt(
    const uint8_t key[16],
    const uint8_t nonce[12],
    const uint8_t *aad,
    size_t aad_length,
    const uint8_t *ciphertext,
    size_t ciphertext_length,
    const uint8_t tag[16],
    uint8_t *plaintext) {

    if (!valid_args(key, nonce, aad, aad_length,
                    ciphertext, ciphertext_length, plaintext, tag))
        return -1;

    uint8_t round[176];
    uint8_t expected[16];

    aes_expand(key, round);
    gcm_tag(round, nonce, aad, aad_length,
            ciphertext, ciphertext_length, expected);

    uint8_t difference = 0;

    for (int i = 0; i < 16; i++)
        difference |= expected[i] ^ tag[i];

    if (difference)
        return -1;

    gcm_crypt(round, nonce, ciphertext, ciphertext_length, plaintext);

    return 0;
}
