#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace demonware::crypto {
std::array<uint8_t, 16> md5(const uint8_t *data, size_t len);
std::array<uint8_t, 20> sha1(const uint8_t *data, size_t len);
std::array<uint8_t, 20> hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data, size_t data_len);
std::array<uint8_t, 32> sha256(const uint8_t *data, size_t len);

// Standard 3DES (DES-EDE3-CBC) with 24-byte key and 8-byte IV.
// Input length is padded to an 8-byte multiple on encrypt if needed (zero-pad or PKCS#7 optional).
std::vector<uint8_t> des3_cbc_encrypt(const uint8_t key[24], const uint8_t iv[8], const uint8_t *data, size_t len);
std::vector<uint8_t> des3_cbc_decrypt(const uint8_t key[24], const uint8_t iv[8], const uint8_t *data, size_t len);

// Derives an 8-byte Demonware IV from a 32-bit IV seed (first 8 bytes of MD5(seed)).
std::array<uint8_t, 8> derive_iv(uint32_t seed);
} // namespace demonware::crypto
