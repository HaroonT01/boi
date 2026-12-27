#include "crypto.hpp"

#include <algorithm>
#include <cstring>

namespace demonware::crypto {
namespace {
constexpr uint32_t rotl32(const uint32_t x, const unsigned n) { return (x << n) | (x >> (32 - n)); }
constexpr uint32_t rotr32(const uint32_t x, const unsigned n) { return (x >> n) | (x << (32 - n)); }

uint32_t load_be32(const uint8_t *p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

void store_be32(uint8_t *p, const uint32_t v) {
  p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
  p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
  p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
  p[3] = static_cast<uint8_t>(v & 0xFF);
}

uint64_t load_be64(const uint8_t *p) {
  return (static_cast<uint64_t>(load_be32(p)) << 32) | load_be32(p + 4);
}

void store_be64(uint8_t *p, const uint64_t v) {
  store_be32(p, static_cast<uint32_t>(v >> 32));
  store_be32(p + 4, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
}

// ---- Standard DES / 3DES (FIPS 46-3) ----
constexpr uint8_t des_ip[64] = {
    58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30, 22,
    14, 6,  64, 56, 48, 40, 32, 24, 16, 8,  57, 49, 41, 33, 25, 17, 9,  1,  59, 51, 43, 35,
    27, 19, 11, 3,  61, 53, 45, 37, 29, 21, 13, 5,  63, 55, 47, 39, 31, 23, 15, 7,
};

constexpr uint8_t des_fp[64] = {
    40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31, 38, 6, 46, 14, 54, 22,
    62, 30, 37, 5, 45, 13, 53, 21, 61, 29, 36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11,
    51, 19, 59, 27, 34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9, 49, 17, 57, 25,
};

constexpr uint8_t des_e[48] = {
    32, 1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,  8,  9,  10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1,
};

constexpr uint8_t des_p[32] = {
    16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10,
    2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6, 22, 11, 4,  25,
};

constexpr uint8_t des_pc1[56] = {
    57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43, 35, 27, 19, 11, 3,  60, 52, 44, 36,
    63, 55, 47, 39, 31, 23, 15, 7,  62, 54, 46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4,
};

constexpr uint8_t des_pc2[48] = {
    14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,  26, 8,  16, 7,  27, 20, 13, 2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32,
};

constexpr uint8_t des_shifts[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};

constexpr uint8_t des_sbox[8][64] = {
    {14, 4,  13, 1, 2,  15, 11, 8,  3,  10, 6,  12, 5,  9,  0,  7,  0,  15, 7,  4, 14, 2,
     13, 1,  10, 6, 12, 11, 9,  5,  3,  8,  4,  1,  14, 8,  13, 6,  2,  11, 15, 12, 9,  7,
     3,  10, 5,  0, 15, 12, 8,  2,  4,  9,  1,  7,  5,  11, 3,  14, 10, 0,  6,  13},
    {15, 1,  8,  14, 6,  11, 3,  4,  9,  7,  2,  13, 12, 0,  5,  10, 3,  13, 4,  7,  15, 2,
     8,  14, 12, 0,  1,  10, 6,  9,  11, 5,  0,  14, 7,  11, 10, 4,  13, 1,  5,  8,  12, 6,
     9,  3,  2,  15, 13, 8,  10, 1,  3,  15, 4,  2,  11, 6,  7,  12, 0,  5,  14, 9},
    {10, 0,  9,  14, 6,  3,  15, 5,  1,  13, 12, 7,  11, 4,  2,  8,  13, 7,  0,  9,  3,  4,
     6,  10, 2,  8,  5,  14, 12, 11, 15, 1,  13, 6,  4,  9,  8,  15, 3,  0,  11, 1,  2,  12,
     5,  10, 14, 7,  1,  10, 13, 0,  6,  9,  8,  7,  4,  15, 14, 3,  11, 5,  2,  12},
    {7,  13, 14, 3, 0,  6,  9,  10, 1,  2, 8,  5,  11, 12, 4,  15, 13, 8,  11, 5,  6,  15,
     0,  3,  4,  7, 2,  12, 1,  10, 14, 9, 10, 6,  9,  0,  12, 11, 7,  13, 15, 1,  3,  14,
     5,  2,  8,  4, 3,  15, 0,  6,  10, 1, 13, 8,  9,  4,  5,  11, 12, 7,  2,  14},
    {2,  12, 4,  1,  7,  10, 11, 6,  8,  5,  3,  15, 13, 0,  14, 9,  14, 11, 2,  12, 4,  7,
     13, 1,  5,  0,  15, 10, 3,  9,  8,  6,  4,  2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,
     6,  3,  0,  14, 11, 8,  12, 7,  1,  14, 2,  13, 6,  15, 0,  9,  10, 4,  5,  3},
    {12, 1,  10, 15, 9,  2,  6,  8,  0,  13, 3,  4,  14, 7,  5,  11, 10, 15, 4,  2,  7,  12,
     9,  5,  6,  1,  13, 14, 0,  11, 3,  8,  9,  14, 15, 5,  2,  8,  12, 3,  7,  0,  4,  10,
     1,  13, 11, 6,  4,  3,  2,  12, 9,  5,  15, 10, 11, 14, 1,  7,  6,  0,  8,  13},
    {4,  11, 2,  14, 15, 0,  8,  13, 3,  12, 9,  7,  5,  10, 6,  1,  13, 0,  11, 7,  4,  9,
     1,  10, 14, 3,  5,  12, 2,  15, 8,  6,  1,  4,  11, 13, 12, 3,  7,  14, 10, 15, 6,  8,
     0,  5,  9,  2,  6,  11, 13, 8,  1,  4,  10, 7,  9,  5,  0,  15, 14, 2,  3,  12},
    {13, 2,  8,  4,  6,  15, 11, 1,  10, 9,  3,  14, 5,  0,  12, 7,  1,  15, 13, 8,  10, 3,
     7,  4,  12, 5,  6,  11, 0,  14, 9,  2,  7,  11, 4,  1,  9,  12, 14, 2,  0,  6,  10, 13,
     15, 3,  5,  8,  2,  1,  14, 7,  4,  10, 8,  13, 15, 12, 9,  0,  3,  5,  6,  11},
};

template <size_t N>
uint64_t permute(const uint64_t in, const uint8_t (&table)[N], const int in_bits) {
  uint64_t out = 0;
  for (size_t i = 0; i < N; ++i) {
    out = (out << 1) | ((in >> (in_bits - table[i])) & 1ULL);
  }
  return out;
}

struct des_schedule {
  uint64_t subkeys[16]{};
};

des_schedule make_des_schedule(const uint8_t key[8]) {
  const uint64_t k64 = load_be64(key);
  const uint64_t k56 = permute(k64, des_pc1, 64);
  uint32_t c = static_cast<uint32_t>((k56 >> 28) & 0x0FFFFFFFULL);
  uint32_t d = static_cast<uint32_t>(k56 & 0x0FFFFFFFULL);
  des_schedule sched;
  for (int r = 0; r < 16; ++r) {
    const uint8_t s = des_shifts[r];
    c = ((c << s) | (c >> (28 - s))) & 0x0FFFFFFFU;
    d = ((d << s) | (d >> (28 - s))) & 0x0FFFFFFFU;
    const uint64_t cd = (static_cast<uint64_t>(c) << 28) | d;
    sched.subkeys[r] = permute(cd, des_pc2, 56);
  }
  return sched;
}

uint32_t des_feistel(const uint32_t right, const uint64_t subkey) {
  const uint64_t expanded = permute(right, des_e, 32) ^ subkey;
  uint32_t s_out = 0;
  for (int i = 0; i < 8; ++i) {
    const uint8_t six = static_cast<uint8_t>((expanded >> (42 - i * 6)) & 0x3FU);
    const uint8_t row = static_cast<uint8_t>(((six & 0x20U) >> 4) | (six & 0x01U));
    const uint8_t col = static_cast<uint8_t>((six >> 1) & 0x0FU);
    s_out = (s_out << 4) | des_sbox[i][row * 16 + col];
  }
  return static_cast<uint32_t>(permute(s_out, des_p, 32));
}

uint64_t des_block(const uint64_t block, const des_schedule &sched, const bool decrypt) {
  const uint64_t ip = permute(block, des_ip, 64);
  uint32_t l = static_cast<uint32_t>(ip >> 32);
  uint32_t r = static_cast<uint32_t>(ip & 0xFFFFFFFFULL);
  for (int round = 0; round < 16; ++round) {
    const uint64_t sk = sched.subkeys[decrypt ? (15 - round) : round];
    const uint32_t next_r = l ^ des_feistel(r, sk);
    l = r;
    r = next_r;
  }
  const uint64_t pre = (static_cast<uint64_t>(r) << 32) | l;
  return permute(pre, des_fp, 64);
}
} // namespace

std::array<uint8_t, 16> md5(const uint8_t *data, const size_t len) {
  static constexpr uint32_t k[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
  };
  static constexpr unsigned s[64] = {
      7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
  };

  std::vector<uint8_t> msg(data, data + len);
  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) {
    msg.push_back(0x00);
  }
  const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
  for (int i = 0; i < 8; ++i) {
    msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));
  }

  uint32_t a0 = 0x67452301;
  uint32_t b0 = 0xefcdab89;
  uint32_t c0 = 0x98badcfe;
  uint32_t d0 = 0x10325476;

  for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
    uint32_t m[16];
    std::memcpy(m, msg.data() + chunk, 64);
    uint32_t a = a0, b = b0, c = c0, d = d0;
    for (unsigned i = 0; i < 64; ++i) {
      uint32_t f = 0;
      unsigned g = 0;
      if (i < 16) {
        f = (b & c) | ((~b) & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | ((~d) & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | (~d));
        g = (7 * i) % 16;
      }
      const uint32_t tmp = d;
      d = c;
      c = b;
      b = b + rotl32(a + f + k[i] + m[g], s[i]);
      a = tmp;
    }
    a0 += a;
    b0 += b;
    c0 += c;
    d0 += d;
  }

  std::array<uint8_t, 16> out{};
  std::memcpy(out.data() + 0, &a0, 4);
  std::memcpy(out.data() + 4, &b0, 4);
  std::memcpy(out.data() + 8, &c0, 4);
  std::memcpy(out.data() + 12, &d0, 4);
  return out;
}

std::array<uint8_t, 20> sha1(const uint8_t *data, const size_t len) {
  std::vector<uint8_t> msg(data, data + len);
  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) {
    msg.push_back(0x00);
  }
  const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));
  }

  uint32_t h0 = 0x67452301;
  uint32_t h1 = 0xEFCDAB89;
  uint32_t h2 = 0x98BADCFE;
  uint32_t h3 = 0x10325476;
  uint32_t h4 = 0xC3D2E1F0;

  for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = load_be32(msg.data() + chunk + i * 4);
    }
    for (int i = 16; i < 80; ++i) {
      w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
    for (int i = 0; i < 80; ++i) {
      uint32_t f = 0, k = 0;
      if (i < 20) {
        f = (b & c) | ((~b) & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      const uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rotl32(b, 30);
      b = a;
      a = temp;
    }
    h0 += a;
    h1 += b;
    h2 += c;
    h3 += d;
    h4 += e;
  }

  std::array<uint8_t, 20> out{};
  store_be32(out.data() + 0, h0);
  store_be32(out.data() + 4, h1);
  store_be32(out.data() + 8, h2);
  store_be32(out.data() + 12, h3);
  store_be32(out.data() + 16, h4);
  return out;
}

std::array<uint8_t, 20> hmac_sha1(const uint8_t *key, const size_t key_len, const uint8_t *data,
                                  const size_t data_len) {
  std::array<uint8_t, 64> block{};
  if (key_len > 64) {
    const auto hashed = sha1(key, key_len);
    std::memcpy(block.data(), hashed.data(), hashed.size());
  } else if (key_len > 0) {
    std::memcpy(block.data(), key, key_len);
  }

  std::vector<uint8_t> inner(64 + data_len);
  for (size_t i = 0; i < 64; ++i) {
    inner[i] = static_cast<uint8_t>(block[i] ^ 0x36);
  }
  if (data_len > 0) {
    std::memcpy(inner.data() + 64, data, data_len);
  }
  const auto inner_hash = sha1(inner.data(), inner.size());

  std::array<uint8_t, 64 + 20> outer{};
  for (size_t i = 0; i < 64; ++i) {
    outer[i] = static_cast<uint8_t>(block[i] ^ 0x5C);
  }
  std::memcpy(outer.data() + 64, inner_hash.data(), inner_hash.size());
  return sha1(outer.data(), outer.size());
}

std::array<uint8_t, 32> sha256(const uint8_t *data, const size_t len) {
  static constexpr uint32_t k[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
  };

  std::vector<uint8_t> msg(data, data + len);
  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) {
    msg.push_back(0x00);
  }
  const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));
  }

  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

  for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = load_be32(msg.data() + chunk + i * 4);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
      const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t temp2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  std::array<uint8_t, 32> out{};
  for (int i = 0; i < 8; ++i) {
    store_be32(out.data() + i * 4, h[i]);
  }
  return out;
}

std::vector<uint8_t> des3_cbc_encrypt(const uint8_t key[24], const uint8_t iv[8], const uint8_t *data,
                                      const size_t len) {
  const des_schedule k1 = make_des_schedule(key);
  const des_schedule k2 = make_des_schedule(key + 8);
  const des_schedule k3 = make_des_schedule(key + 16);

  const size_t padded_len = ((len + 7) / 8) * 8;
  std::vector<uint8_t> out(padded_len, 0);
  uint64_t prev = load_be64(iv);

  for (size_t offset = 0; offset < padded_len; offset += 8) {
    uint8_t block_bytes[8]{};
    const size_t avail = offset < len ? std::min<size_t>(8, len - offset) : 0;
    if (avail > 0) {
      std::memcpy(block_bytes, data + offset, avail);
    }
    uint64_t blk = load_be64(block_bytes) ^ prev;
    blk = des_block(blk, k1, false);
    blk = des_block(blk, k2, true);
    blk = des_block(blk, k3, false);
    store_be64(out.data() + offset, blk);
    prev = blk;
  }
  return out;
}

std::vector<uint8_t> des3_cbc_decrypt(const uint8_t key[24], const uint8_t iv[8], const uint8_t *data,
                                      const size_t len) {
  const des_schedule k1 = make_des_schedule(key);
  const des_schedule k2 = make_des_schedule(key + 8);
  const des_schedule k3 = make_des_schedule(key + 16);

  const size_t usable = (len / 8) * 8;
  std::vector<uint8_t> out(usable, 0);
  uint64_t prev = load_be64(iv);

  for (size_t offset = 0; offset < usable; offset += 8) {
    const uint64_t cipher = load_be64(data + offset);
    uint64_t blk = des_block(cipher, k3, true);
    blk = des_block(blk, k2, false);
    blk = des_block(blk, k1, true);
    store_be64(out.data() + offset, blk ^ prev);
    prev = cipher;
  }
  return out;
}

std::array<uint8_t, 8> derive_iv(const uint32_t seed) {
  uint8_t raw[4];
  std::memcpy(raw, &seed, sizeof(raw));
  const auto hash = md5(raw, sizeof(raw));
  std::array<uint8_t, 8> iv{};
  std::memcpy(iv.data(), hash.data(), iv.size());
  return iv;
}
} // namespace demonware::crypto
