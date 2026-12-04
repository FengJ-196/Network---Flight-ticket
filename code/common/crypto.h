#ifndef FLIGHT_CRYPTO_H
#define FLIGHT_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>

#define SALT_BYTES 16
#define HASH_BYTES 32

bool random_hex(char *output, size_t bytes);
bool password_has_text(const char *password);
bool password_hash(const char *password, const char *salt_hex, char hash[HASH_BYTES * 2 + 1]);
bool secure_equal(const char *left, const char *right, size_t length);

#endif
