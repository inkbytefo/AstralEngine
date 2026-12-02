#include "sha256.hpp"

#include <algorithm>
#include <cstring>

namespace astral::shader::detail {

namespace {

constexpr uint32_t kRoundConstants[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U,
};

[[nodiscard]] constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32U - n));
}

} // namespace

Sha256::Sha256() noexcept {
    state_[0] = 0x6a09e667U;
    state_[1] = 0xbb67ae85U;
    state_[2] = 0x3c6ef372U;
    state_[3] = 0xa54ff53aU;
    state_[4] = 0x510e527fU;
    state_[5] = 0x9b05688cU;
    state_[6] = 0x1f83d9abU;
    state_[7] = 0x5be0cd19U;
}

void Sha256::transform(const uint8_t block[64]) noexcept {
    uint32_t w[64]{};
    for (uint32_t i = 0U; i < 16U; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4U]) << 24U) |
               (static_cast<uint32_t>(block[i * 4U + 1U]) << 16U) |
               (static_cast<uint32_t>(block[i * 4U + 2U]) << 8U) |
               static_cast<uint32_t>(block[i * 4U + 3U]);
    }
    for (uint32_t i = 16U; i < 64U; ++i) {
        const uint32_t s0 = rotr(w[i - 15U], 7U) ^ rotr(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
        const uint32_t s1 = rotr(w[i - 2U], 17U) ^ rotr(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];

    for (uint32_t i = 0U; i < 64U; ++i) {
        const uint32_t s1 = rotr(e, 6U) ^ rotr(e, 11U) ^ rotr(e, 25U);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = h + s1 + ch + kRoundConstants[i] + w[i];
        const uint32_t s0 = rotr(a, 2U) ^ rotr(a, 13U) ^ rotr(a, 22U);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(std::span<const uint8_t> data) noexcept {
    size_t offset = 0U;
    while (offset < data.size()) {
        const size_t take = std::min(size_t{64U} - buffer_len_, data.size() - offset);
        std::memcpy(buffer_ + buffer_len_, data.data() + offset, take);
        buffer_len_ += take;
        offset += take;
        if (buffer_len_ == 64U) {
            transform(buffer_);
            bit_len_ += 512U;
            buffer_len_ = 0U;
        }
    }
}

void Sha256::update(std::string_view text) noexcept {
    update(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

void Sha256::update_u32(uint32_t value) noexcept {
    const uint8_t bytes[4] = {
        static_cast<uint8_t>(value & 0xFFU),
        static_cast<uint8_t>((value >> 8U) & 0xFFU),
        static_cast<uint8_t>((value >> 16U) & 0xFFU),
        static_cast<uint8_t>((value >> 24U) & 0xFFU),
    };
    update(bytes);
}

std::array<uint8_t, 32> Sha256::finish() noexcept {
    bit_len_ += static_cast<uint64_t>(buffer_len_) * 8U;
    buffer_[buffer_len_++] = 0x80U;
    if (buffer_len_ > 56U) {
        std::memset(buffer_ + buffer_len_, 0, 64U - buffer_len_);
        transform(buffer_);
        buffer_len_ = 0U;
    }
    std::memset(buffer_ + buffer_len_, 0, 56U - buffer_len_);
    for (uint32_t i = 0U; i < 8U; ++i) {
        buffer_[63U - i] = static_cast<uint8_t>((bit_len_ >> (i * 8U)) & 0xFFU);
    }
    transform(buffer_);

    std::array<uint8_t, 32> digest{};
    for (uint32_t i = 0U; i < 8U; ++i) {
        digest[i * 4U] = static_cast<uint8_t>((state_[i] >> 24U) & 0xFFU);
        digest[i * 4U + 1U] = static_cast<uint8_t>((state_[i] >> 16U) & 0xFFU);
        digest[i * 4U + 2U] = static_cast<uint8_t>((state_[i] >> 8U) & 0xFFU);
        digest[i * 4U + 3U] = static_cast<uint8_t>(state_[i] & 0xFFU);
    }
    return digest;
}

std::string Sha256::to_hex(const std::array<uint8_t, 32>& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64U, '0');
    for (size_t i = 0U; i < 32U; ++i) {
        out[i * 2U] = kHex[(digest[i] >> 4U) & 0xFU];
        out[i * 2U + 1U] = kHex[digest[i] & 0xFU];
    }
    return out;
}

uint64_t Sha256::to_u64(const std::array<uint8_t, 32>& digest) noexcept {
    uint64_t val = 0U;
    for (size_t i = 0U; i < 8U; ++i) {
        val = (val << 8U) | static_cast<uint64_t>(digest[i]);
    }
    return val;
}

} // namespace astral::shader::detail
