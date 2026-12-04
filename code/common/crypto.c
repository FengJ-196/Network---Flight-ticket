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

bool password_has_text(const char *password)
{
    /* UTF-8 encodings of the non-ASCII Unicode White_Space characters. */
    static const char *const spaces[] = {
        "\xc2\x85", "\xc2\xa0", "\xe1\x9a\x80",
        "\xe2\x80\x80", "\xe2\x80\x81", "\xe2\x80\x82", "\xe2\x80\x83",
        "\xe2\x80\x84", "\xe2\x80\x85", "\xe2\x80\x86", "\xe2\x80\x87",
        "\xe2\x80\x88", "\xe2\x80\x89", "\xe2\x80\x8a", "\xe2\x80\xa8",
        "\xe2\x80\xa9", "\xe2\x80\xaf", "\xe2\x81\x9f", "\xe3\x80\x80"
    };
    if (!password) return false;
    for (;;) {
        password += strspn(password, " \t\r\n\v\f");
        if (!*password) return false;
        if ((unsigned char)*password < 128) return true;
        size_t i = 0;
        while (i < sizeof(spaces) / sizeof(spaces[0]) &&
               strncmp(password, spaces[i], strlen(spaces[i])) != 0) ++i;
        if (i == sizeof(spaces) / sizeof(spaces[0])) return true;
        password += strlen(spaces[i]);
    }
}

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
