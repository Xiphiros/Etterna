#ifndef SHA1_FOR_TESTS_H
#define SHA1_FOR_TESTS_H

// SHA-1 as specified in FIPS 180-4, section 6.1. Used only by the standalone
// tests, to stand in for the hash the engine injects into the benchmark key.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sha1_for_tests {

inline auto
rotateLeft(uint32_t value, int bits) -> uint32_t
{
	return (value << bits) | (value >> (32 - bits));
}

inline void
processBlock(const unsigned char* block, std::array<uint32_t, 5>& state)
{
	std::array<uint32_t, 80> w{};
	for (size_t t = 0; t < 16; ++t) {
		w[t] = (static_cast<uint32_t>(block[t * 4]) << 24) |
			   (static_cast<uint32_t>(block[t * 4 + 1]) << 16) |
			   (static_cast<uint32_t>(block[t * 4 + 2]) << 8) |
			   static_cast<uint32_t>(block[t * 4 + 3]);
	}
	for (size_t t = 16; t < 80; ++t) {
		w[t] = rotateLeft(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
	}

	auto a = state[0];
	auto b = state[1];
	auto c = state[2];
	auto d = state[3];
	auto e = state[4];
	for (size_t t = 0; t < 80; ++t) {
		uint32_t f = 0;
		uint32_t k = 0;
		if (t < 20) {
			f = (b & c) | (~b & d);
			k = 0x5A827999U;
		} else if (t < 40) {
			f = b ^ c ^ d;
			k = 0x6ED9EBA1U;
		} else if (t < 60) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8F1BBCDCU;
		} else {
			f = b ^ c ^ d;
			k = 0xCA62C1D6U;
		}
		const auto temp = rotateLeft(a, 5) + f + e + k + w[t];
		e = d;
		d = c;
		c = rotateLeft(b, 30);
		b = a;
		a = temp;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
}

/** Lowercase hexadecimal SHA-1 digest of the bytes of data. */
inline auto
sha1Hex(const std::string& data) -> std::string
{
	std::array<uint32_t, 5> state = {
		0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U
	};

	// Padding: one 0x80 byte, zeros up to 56 mod 64, then the bit length as a
	// 64-bit big-endian integer.
	std::string message = data;
	message += static_cast<char>(0x80);
	while (message.size() % 64 != 56) {
		message += static_cast<char>(0);
	}
	const auto bitLength = static_cast<uint64_t>(data.size()) * 8U;
	for (auto shift = 56; shift >= 0; shift -= 8) {
		message += static_cast<char>((bitLength >> shift) & 0xFFU);
	}

	for (size_t offset = 0; offset < message.size(); offset += 64) {
		processBlock(reinterpret_cast<const unsigned char*>(message.data()) +
					   offset,
					 state);
	}

	static const char digits[] = "0123456789abcdef";
	std::string hex;
	for (const auto word : state) {
		for (auto shift = 28; shift >= 0; shift -= 4) {
			hex += digits[(word >> shift) & 0xFU];
		}
	}
	return hex;
}

} // namespace sha1_for_tests

#endif
