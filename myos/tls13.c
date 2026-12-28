#include "tls13.h"
#include "aes_gcm.h"
#include "hkdf.h"
#include "hmac.h"
#include "sha256.h"

#include <stddef.h>
#include <stdint.h>

static uint32_t tls13_strlen(const char *s) {
    uint32_t n = 0;

    if (!s)
        return 0;

    while (s[n])
        n++;

    return n;
}

static int tls13_empty_hash(uint8_t output[32]) {
    static const uint8_t empty[1] = {0};
    sha256(empty, 0, output);
    return 0;
}

int tls13_hkdf_expand_label(
    const uint8_t secret[32],
    const char *label,
    const uint8_t *context,
    uint8_t context_length,
    uint8_t *output,
    uint16_t output_length
) {
    static const char prefix[] = "tls13 ";
    uint32_t label_length;
    uint32_t full_label_length;
    uint8_t info[2 + 1 + 255 + 1 + 255];
    uint32_t pos = 0;

    if (!secret || !label || (!context && context_length) ||
        (!output && output_length))
        return -1;

    label_length = tls13_strlen(label);
    full_label_length = 6 + label_length;

    if (full_label_length > 255)
        return -1;

    info[pos++] = (uint8_t)(output_length >> 8);
    info[pos++] = (uint8_t)output_length;
    info[pos++] = (uint8_t)full_label_length;

    for (uint32_t i = 0; i < 6; i++)
        info[pos++] = (uint8_t)prefix[i];

    for (uint32_t i = 0; i < label_length; i++)
        info[pos++] = (uint8_t)label[i];

    info[pos++] = context_length;

    for (uint32_t i = 0; i < context_length; i++)
        info[pos++] = context[i];

    return hkdf_expand_sha256(secret, info, pos, output, output_length);
}

int tls13_derive_secret(
    const uint8_t secret[32],
    const char *label,
    const uint8_t transcript_hash[32],
    uint8_t output[32]
) {
    if (!transcript_hash)
        return -1;

    return tls13_hkdf_expand_label(
        secret, label, transcript_hash, 32, output, 32
    );
}

int tls13_derive_early_secret(
    const uint8_t *psk,
    uint16_t psk_length,
    uint8_t early_secret[32]
) {
    static const uint8_t zero_salt[32] = {0};
    static const uint8_t zero_psk[32] = {0};

    if (!early_secret || (!psk && psk_length))
        return -1;

    if (!psk) {
        psk = zero_psk;
        psk_length = 32;
    }

    return hkdf_extract_sha256(zero_salt, 32, psk, psk_length, early_secret);
}

int tls13_derive_handshake_secret(
    const uint8_t early_secret[32],
    const uint8_t shared_secret[32],
    uint8_t handshake_secret[32]
) {
    uint8_t empty_hash[32];
    uint8_t derived[32];

    if (!early_secret || !shared_secret || !handshake_secret)
        return -1;

    tls13_empty_hash(empty_hash);

    if (tls13_derive_secret(early_secret, "derived", empty_hash, derived) != 0)
        return -1;

    int result = hkdf_extract_sha256(derived, 32,shared_secret, 32,handshake_secret);

    for (int i = 0; i < 32; i++) {
        empty_hash[i] = 0;
        derived[i] = 0;
    }

    return result;
}

int tls13_finished_key(
    const uint8_t traffic_secret[32],
    uint8_t finished_key[32]
) {
    static const uint8_t empty_context[1] = {0};

    if (!traffic_secret || !finished_key)
        return -1;

    return tls13_hkdf_expand_label(
        traffic_secret, "finished",
        empty_context, 0,
        finished_key, 32
    );
}

int tls13_derive_handshake_traffic_secrets(
    const uint8_t handshake_secret[32],
    const uint8_t transcript_hash[32],
    uint8_t client_secret[32],
    uint8_t server_secret[32]
) {
    if (!handshake_secret || !transcript_hash ||
        !client_secret || !server_secret)
        return -1;

    if (tls13_derive_secret(
        handshake_secret,
        "c hs traffic",
        transcript_hash,
        client_secret
    ) != 0)
        return -1;

    if (tls13_derive_secret(
        handshake_secret,
        "s hs traffic",
        transcript_hash,
        server_secret
    ) != 0) {
        for (int i = 0; i < 32; i++)
            client_secret[i] = 0;
        return -1;
    }

    return 0;
}

int tls13_derive_record_key_iv(
    const uint8_t traffic_secret[32],
    uint8_t key[16],
    uint8_t iv[12]
) {
    if (!traffic_secret || !key || !iv)
        return -1;

    if (tls13_hkdf_expand_label(
        traffic_secret, "key", 0, 0, key, 16
    ) != 0)
        return -1;

    if (tls13_hkdf_expand_label(
        traffic_secret, "iv", 0, 0, iv, 12
    ) != 0) {
        for (int i = 0; i < 16; i++)
            key[i] = 0;
        return -1;
    }

    return 0;
}

int tls13_record_nonce(
    const uint8_t iv[12],
    uint64_t sequence_number,
    uint8_t nonce[12]
) {
    if (!iv || !nonce)
        return -1;

    for (int i = 0; i < 12; i++)
        nonce[i] = iv[i];

    for (int i = 0; i < 8; i++) {
        nonce[4 + i] ^= (uint8_t)(
            sequence_number >> (56 - i * 8)
        );
    }

    return 0;
}

#define TLS13_RECORD_HEADER_SIZE 5
#define TLS13_RECORD_TAG_SIZE 16
#define TLS13_RECORD_MAX_CIPHERTEXT 16640

int tls13_record_encrypt(
    const uint8_t key[16],
    const uint8_t iv[12],
    uint64_t sequence_number,
    uint8_t content_type,
    const uint8_t *content,
    uint16_t content_length,
    uint8_t *record,
    uint16_t record_capacity,
    uint16_t *record_length
) {
    if (!key || !iv || !record || !record_length)
        return -1;

    if (content_type < 20 || content_type > 23)
        return -1;

    if (content_length && !content)
        return -1;

    size_t encrypted_length =
        (size_t)content_length + 1 + TLS13_RECORD_TAG_SIZE;

    size_t total_length =
        TLS13_RECORD_HEADER_SIZE + encrypted_length;

    if (encrypted_length > TLS13_RECORD_MAX_CIPHERTEXT ||
        total_length > record_capacity)
        return -1;

    record[0] = 23;
    record[1] = 3;
    record[2] = 3;
    record[3] = (uint8_t)(encrypted_length >> 8);
    record[4] = (uint8_t)encrypted_length;

    uint8_t nonce[12];

    if (tls13_record_nonce(iv, sequence_number, nonce) != 0)
        return -1;

    uint8_t *plaintext = record + TLS13_RECORD_HEADER_SIZE;
    plaintext[content_length] = content_type;

    if (content_length)
        for (uint16_t i = 0; i < content_length; i++)
            plaintext[i] = content[i];

    uint8_t *ciphertext = plaintext;
    uint8_t *tag = record + TLS13_RECORD_HEADER_SIZE +
                   content_length + 1;

    if (aes128_gcm_encrypt(
        key, nonce, record, TLS13_RECORD_HEADER_SIZE,
        plaintext, (size_t)content_length + 1,
        ciphertext, tag) != 0)
        return -1;

    *record_length = (uint16_t)total_length;
    return 0;
}

int tls13_record_decrypt(
    const uint8_t key[16],
    const uint8_t iv[12],
    uint64_t sequence_number,
    const uint8_t *record,
    uint16_t record_length,
    uint8_t *content,
    uint16_t content_capacity,
    uint16_t *content_length,
    uint8_t *content_type
) {
    if (!key || !iv || !record || !content_length || !content_type)
        return -1;

    if (record_length < TLS13_RECORD_HEADER_SIZE + 17)
        return -1;

    if (record[0] != 23 || record[1] != 3 || record[2] != 3)
        return -1;

    size_t encrypted_length =
        ((size_t)record[3] << 8) | record[4];

    if (encrypted_length !=
        (size_t)record_length - TLS13_RECORD_HEADER_SIZE)
        return -1;

    if (encrypted_length > TLS13_RECORD_MAX_CIPHERTEXT)
        return -1;

    size_t plaintext_length =
        encrypted_length - TLS13_RECORD_TAG_SIZE;

    if (plaintext_length > content_capacity)
        return -1;

    if (plaintext_length && !content)
        return -1;

    uint8_t nonce[12];

    if (tls13_record_nonce(iv, sequence_number, nonce) != 0)
        return -1;

    const uint8_t *ciphertext =
        record + TLS13_RECORD_HEADER_SIZE;

    const uint8_t *tag =
        ciphertext + plaintext_length;

    if (aes128_gcm_decrypt(
        key, nonce, record, TLS13_RECORD_HEADER_SIZE,
        ciphertext, plaintext_length, tag, content) != 0)
        return -1;

    size_t end = plaintext_length;

    while (end > 0 && content[end - 1] == 0)
        end--;

    if (end == 0)
        return -1;

    uint8_t type = content[end - 1];

    if (type < 20 || type > 23)
        return -1;

    *content_type = type;
    *content_length = (uint16_t)(end - 1);

    return 0;
}
