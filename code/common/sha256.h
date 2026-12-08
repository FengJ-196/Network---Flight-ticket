#ifndef FLIGHT_SHA256_H
#define FLIGHT_SHA256_H
#include <stdbool.h>
#include <stddef.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif
/* Used by the standalone build driver and the OAuth PKCE challenge. */
static inline bool sha256_bytes(const void *data, size_t length, unsigned char digest[32])
{
#ifdef _WIN32
    BCRYPT_ALG_HANDLE provider;
    if (length > 0xffffffffu || BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, NULL, 0)) return false;
    BCRYPT_HASH_HANDLE hash = NULL;
    NTSTATUS status = BCryptCreateHash(provider, &hash, NULL, 0, NULL, 0, 0);
    if (!status) status = BCryptHashData(hash, (PUCHAR)data, (ULONG)length, 0);
    if (!status) status = BCryptFinishHash(hash, digest, 32, 0);
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(provider, 0);
    return status == 0;
#else
    return EVP_Digest(data, length, digest, NULL, EVP_sha256(), NULL) == 1;
#endif
}
#endif
