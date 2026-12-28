#ifndef TLS13_H
#define TLS13_H

#include <stdint.h>

int tls13_hkdf_expand_label(
    const uint8_t secret[32],
    const char *label,
    const uint8_t *context,
    uint8_t context_length,
    uint8_t *output,
    uint16_t output_length
);

int tls13_derive_secret(
    const uint8_t secret[32],
    const char *label,
    const uint8_t transcript_hash[32],
    uint8_t output[32]
);

int tls13_derive_early_secret(
    const uint8_t *psk,
    uint16_t psk_length,
    uint8_t early_secret[32]
);

int tls13_derive_handshake_secret(
    const uint8_t early_secret[32],
    const uint8_t shared_secret[32],
    uint8_t handshake_secret[32]
);

int tls13_derive_handshake_traffic_secrets(
    const uint8_t handshake_secret[32],
    const uint8_t transcript_hash[32],
    uint8_t client_secret[32],
    uint8_t server_secret[32]
);

int tls13_finished_key(
    const uint8_t traffic_secret[32],
    uint8_t finished_key[32]
);


int tls13_derive_record_key_iv(
    const uint8_t traffic_secret[32],
    uint8_t key[16],
    uint8_t iv[12]
);

int tls13_record_nonce(
    const uint8_t iv[12],
    uint64_t sequence_number,
    uint8_t nonce[12]
);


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
);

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
);

#endif
