#include "crypto.h"

#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#endif

static const char hex[] = "0123456789abcdef";

static void encode(char *output, const unsigned char *input, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        output[2 * i] = hex[input[i] >> 4];
        output[2 * i + 1] = hex[input[i] & 15];
    }
    output[2 * bytes] = '\0';
}

bool random_hex(char *output, size_t bytes)
{
    unsigned char input[HASH_BYTES];
    if (bytes > sizeof(input)) return false;
#ifdef _WIN32
    if (BCryptGenRandom(NULL, input, (ULONG)bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return false;
#else
    if (RAND_bytes(input, (int)bytes) != 1) return false;
#endif
    encode(output, input, bytes);
    return true;
}

bool password_hash(const char *password, const char *salt_hex, char hash[HASH_BYTES * 2 + 1])
{
    enum { ITERATIONS = 120000 };
    unsigned char salt[SALT_BYTES], digest[HASH_BYTES];
    if (strlen(salt_hex) != 2 * SALT_BYTES) return false;
    for (size_t i = 0; i < SALT_BYTES; ++i) {
        const char *high = strchr(hex, salt_hex[2 * i]);
        const char *low = strchr(hex, salt_hex[2 * i + 1]);
        if (!high || !low) return false;
        salt[i] = (unsigned char)((high - hex) * 16 + (low - hex));
    }
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) return false;
    NTSTATUS result = BCryptDeriveKeyPBKDF2(algorithm, (PUCHAR)password, (ULONG)strlen(password),
                                          salt, sizeof(salt), ITERATIONS, digest, sizeof(digest), 0);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (result != 0) return false;
#else
    if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, sizeof(salt), ITERATIONS,
                          EVP_sha256(), sizeof(digest), digest) != 1) return false;
#endif
    encode(hash, digest, sizeof(digest));
    return true;
}

bool secure_equal(const char *left, const char *right, size_t length)
{
    volatile unsigned diff = 0;
    for (size_t i = 0; i < length; ++i) diff |= (unsigned char)left[i] ^ (unsigned char)right[i];
    return diff == 0;
}
