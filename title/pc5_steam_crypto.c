/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Steam's cryptography (pc5_steam_base.h), on mbedTLS: its symmetric scheme (AES-256-ECB for the
 * IV, then CBC) for chunks and file names, and RSA PKCS#1 v1.5 for a password signing in. After
 * Playden's src/steam/backend (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright
 * Playden contributors), written again in C for PC5. */
#include "pc5_steam_base.h"
#include "mbedtls/aes.h"
#include "mbedtls/bignum.h"
#include "mbedtls/rsa.h"

int steam_random(void *data, size_t size)
{
    return steam_net.random ? steam_net.random(data, size) : -1;
}

long pc5_steam_symmetric_decrypt(const uint8_t key[32], const uint8_t *in, size_t size, uint8_t *out)
{
    mbedtls_aes_context aes;
    uint8_t iv[16];
    long result = -1;
    if (size <= 16 || size % 16) return -1;
    mbedtls_aes_init(&aes);
    if (mbedtls_aes_setkey_dec(&aes, key, 256) || mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, in, iv) ||
        mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, size - 16, iv, in + 16, out))
        goto out;
    size_t n = size - 16;
    uint8_t pad = out[n - 1];
    if (!pad || pad > 16 || pad > n) goto out;
    for (size_t i = 0; i < pad; i++)
        if (out[n - 1 - i] != pad) goto out;
    result = (long)(n - pad);
out:
    mbedtls_aes_free(&aes);
    return result;
}

static int rng(void *context, unsigned char *data, size_t size)
{
    (void)context;
    if (steam_random(data, size)) return -1;
    /* PKCS#1 v1.5's padding takes no zero byte: those mbedTLS asks for again itself */
    return 0;
}

int steam_rsa_encrypt(const char *modulus_hex, const char *exponent_hex, const char *text, char *out, size_t out_size)
{
    mbedtls_rsa_context rsa;
    mbedtls_mpi n, e;
    uint8_t cipher[512];
    int result = -1;
    size_t length = strlen(text);
    if (strlen(modulus_hex) > 1024 || strlen(exponent_hex) > 16) return -1;
    mbedtls_rsa_init(&rsa);
    mbedtls_mpi_init(&n);
    mbedtls_mpi_init(&e);
    if (mbedtls_mpi_read_string(&n, 16, modulus_hex) || mbedtls_mpi_read_string(&e, 16, exponent_hex) ||
        mbedtls_rsa_import(&rsa, &n, NULL, NULL, NULL, &e) || mbedtls_rsa_complete(&rsa))
        goto out;
    size_t key_bytes = mbedtls_rsa_get_len(&rsa);
    if (key_bytes > sizeof(cipher) || length + 11 > key_bytes) goto out;
    if (mbedtls_rsa_pkcs1_encrypt(&rsa, rng, NULL, length, (const unsigned char *)text, cipher)) goto out;
    result = steam_base64(cipher, key_bytes, out, out_size);
out:
    mbedtls_mpi_free(&n);
    mbedtls_mpi_free(&e);
    mbedtls_rsa_free(&rsa);
    memset(cipher, 0, sizeof(cipher));
    return result;
}
