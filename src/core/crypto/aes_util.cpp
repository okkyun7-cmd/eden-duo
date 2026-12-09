// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>
#include <openssl/err.h>
#include <openssl/evp.h>
#if defined(__aarch64__) && (defined(__ANDROID__) || defined(__linux__))
#include <arm_neon.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#define EDEN_HAS_ARMV8_AES_CE_PATH 1
#endif
#include "common/assert.h"
#include "common/logging.h"
#include "core/crypto/aes_util.h"
#include "core/crypto/key_manager.h"

namespace Core::Crypto {
namespace {
using NintendoTweak = std::array<u8, 16>;
constexpr std::size_t AesBlockBytes = 16;

#ifdef EDEN_HAS_ARMV8_AES_CE_PATH
bool HasArmv8Aes() {
    static const bool supported = (getauxval(AT_HWCAP) & HWCAP_AES) != 0;
    return supported;
}

constexpr std::array<u8, 256> AesSbox = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

constexpr std::array<u8, 10> AesRcon = {
    0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36,
};

void ExpandAes128Key(const u8* key, std::array<std::array<u8, 16>, 11>& rk) {
    std::memcpy(rk[0].data(), key, 16);
    for (std::size_t round = 1; round <= 10; ++round) {
        const auto& prev = rk[round - 1];
        auto& cur = rk[round];
        cur[0] = prev[0] ^ AesSbox[prev[13]] ^ AesRcon[round - 1];
        cur[1] = prev[1] ^ AesSbox[prev[14]];
        cur[2] = prev[2] ^ AesSbox[prev[15]];
        cur[3] = prev[3] ^ AesSbox[prev[12]];
        for (std::size_t i = 4; i < 16; ++i) {
            cur[i] = prev[i] ^ cur[i - 4];
        }
    }
}

inline void IncrementCtr128BE(std::array<u8, 16>& ctr) {
    for (int i = 15; i >= 0; --i) {
        if (++ctr[static_cast<std::size_t>(i)] != 0) {
            break;
        }
    }
}

__attribute__((target("crypto"))) void Aes128CtrArmv8(
    const std::array<std::array<u8, 16>, 11>& rk_bytes, const std::array<u8, 16>& iv,
    const u8* src, std::size_t size, u8* dest) {
    uint8x16_t rk[11];
    for (std::size_t i = 0; i < 11; ++i) {
        rk[i] = vld1q_u8(rk_bytes[i].data());
    }

    std::array<u8, 16> ctr = iv;
    std::size_t offset = 0;

    // 4-block pipelined loop to saturate A720 AES execution units
    while (offset + 64 <= size) {
        uint8x16_t s0 = vld1q_u8(ctr.data());
        IncrementCtr128BE(ctr);
        uint8x16_t s1 = vld1q_u8(ctr.data());
        IncrementCtr128BE(ctr);
        uint8x16_t s2 = vld1q_u8(ctr.data());
        IncrementCtr128BE(ctr);
        uint8x16_t s3 = vld1q_u8(ctr.data());
        IncrementCtr128BE(ctr);

        for (std::size_t r = 0; r < 9; ++r) {
            s0 = vaesmcq_u8(vaeseq_u8(s0, rk[r]));
            s1 = vaesmcq_u8(vaeseq_u8(s1, rk[r]));
            s2 = vaesmcq_u8(vaeseq_u8(s2, rk[r]));
            s3 = vaesmcq_u8(vaeseq_u8(s3, rk[r]));
        }
        s0 = veorq_u8(vaeseq_u8(s0, rk[9]), rk[10]);
        s1 = veorq_u8(vaeseq_u8(s1, rk[9]), rk[10]);
        s2 = veorq_u8(vaeseq_u8(s2, rk[9]), rk[10]);
        s3 = veorq_u8(vaeseq_u8(s3, rk[9]), rk[10]);

        vst1q_u8(dest + offset + 0, veorq_u8(s0, vld1q_u8(src + offset + 0)));
        vst1q_u8(dest + offset + 16, veorq_u8(s1, vld1q_u8(src + offset + 16)));
        vst1q_u8(dest + offset + 32, veorq_u8(s2, vld1q_u8(src + offset + 32)));
        vst1q_u8(dest + offset + 48, veorq_u8(s3, vld1q_u8(src + offset + 48)));
        offset += 64;
    }

    while (offset + 16 <= size) {
        uint8x16_t s = vld1q_u8(ctr.data());
        IncrementCtr128BE(ctr);
        for (std::size_t r = 0; r < 9; ++r) {
            s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
        }
        s = veorq_u8(vaeseq_u8(s, rk[9]), rk[10]);
        vst1q_u8(dest + offset, veorq_u8(s, vld1q_u8(src + offset)));
        offset += 16;
    }

    const std::size_t tail = size - offset;
    if (tail > 0) {
        uint8x16_t s = vld1q_u8(ctr.data());
        for (std::size_t r = 0; r < 9; ++r) {
            s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
        }
        s = veorq_u8(vaeseq_u8(s, rk[9]), rk[10]);
        std::array<u8, 16> keystream{};
        vst1q_u8(keystream.data(), s);
        for (std::size_t i = 0; i < tail; ++i) {
            dest[offset + i] = src[offset + i] ^ keystream[i];
        }
    }
}
#endif

NintendoTweak CalculateNintendoTweak(std::size_t sector_id) {
    NintendoTweak out{};
    for (std::size_t i = 0xF; i <= 0xF; --i) {
        out[i] = sector_id & 0xFF;
        sector_id >>= 8;
    }
    return out;
}
} // Anonymous namespace

// Structure to hide OpenSSL types from header file
struct CipherContext {
    EVP_CIPHER_CTX* encryption_context = nullptr;
    EVP_CIPHER_CTX* decryption_context = nullptr;
    EVP_CIPHER* cipher = nullptr;
#ifdef EDEN_HAS_ARMV8_AES_CE_PATH
    bool use_armv8_ctr = false;
    std::array<std::array<u8, 16>, 11> armv8_round_keys{};
    std::array<u8, 16> armv8_iv{};
#endif
};

static inline const std::string GetCipherName(Mode mode, u32 key_size) {
    std::string cipher;
    std::size_t effective_bits = key_size * 8;
    switch (mode) {
    case Mode::CTR:
        cipher = "CTR";
        break;
    case Mode::ECB:
        cipher = "ECB";
        break;
    case Mode::XTS:
        cipher = "XTS";
        effective_bits /= 2;
        break;
    default:
        UNREACHABLE();
    }
    return std::format("AES-{}-{}", effective_bits, cipher);
};

static EVP_CIPHER *GetCipher(Mode mode, u32 key_size) {
    static auto const fetch_cipher = [](Mode m, u32 k) {
        return EVP_CIPHER_fetch(nullptr, GetCipherName(m, k).c_str(), nullptr);
    };
    static const struct {
        EVP_CIPHER* ctr_16 = fetch_cipher(Mode::CTR, 16);
        EVP_CIPHER* ecb_16 = fetch_cipher(Mode::ECB, 16);
        EVP_CIPHER* xts_16 = fetch_cipher(Mode::XTS, 16);
        EVP_CIPHER* ctr_32 = fetch_cipher(Mode::CTR, 32);
        EVP_CIPHER* ecb_32 = fetch_cipher(Mode::ECB, 32);
        EVP_CIPHER* xts_32 = fetch_cipher(Mode::XTS, 32);
    } ciphers = {};
    switch (mode) {
    case Mode::CTR:
        return key_size == 16 ? ciphers.ctr_16 : ciphers.ctr_32;
    case Mode::ECB:
        return key_size == 16 ? ciphers.ecb_16 : ciphers.ecb_32;
    case Mode::XTS:
        return key_size == 16 ? ciphers.xts_16 : ciphers.xts_32;
    default:
        UNIMPLEMENTED();
    }
    return nullptr;
}

// TODO: WHY TEMPLATE???????
template <typename Key>
Crypto::AESCipher<Key>::AESCipher(Key key, Mode mode) : ctx(std::make_unique<CipherContext>()) {
    ctx->encryption_context = EVP_CIPHER_CTX_new();
    ctx->decryption_context = EVP_CIPHER_CTX_new();
    ctx->cipher = GetCipher(mode, sizeof(Key));
    if (ctx->cipher) {
        EVP_CIPHER_up_ref(ctx->cipher);
    } else {
        UNIMPLEMENTED();
    }

    ASSERT(ctx->encryption_context && ctx->decryption_context && ctx->cipher && "OpenSSL cipher context failed init!");
    // now init ciphers
    ASSERT(EVP_CipherInit_ex2(ctx->encryption_context, ctx->cipher, key.data(), NULL, 1, NULL));
    ASSERT(EVP_CipherInit_ex2(ctx->decryption_context, ctx->cipher, key.data(), NULL, 0, NULL));

    EVP_CIPHER_CTX_set_padding(ctx->encryption_context, 0);
    EVP_CIPHER_CTX_set_padding(ctx->decryption_context, 0);

#ifdef EDEN_HAS_ARMV8_AES_CE_PATH
    if (mode == Mode::CTR && sizeof(Key) == 16 && HasArmv8Aes()) {
        ExpandAes128Key(key.data(), ctx->armv8_round_keys);
        ctx->use_armv8_ctr = true;
    }
#endif
}

template <typename Key>
AESCipher<Key>::~AESCipher() {
    EVP_CIPHER_CTX_free(ctx->encryption_context);
    EVP_CIPHER_CTX_free(ctx->decryption_context);
    EVP_CIPHER_free(ctx->cipher);
}

template <typename Key>
void AESCipher<Key>::Transcode(const u8* src, std::size_t size, u8* dest, Op op) const {
    if (size == 0)
        return;

#ifdef EDEN_HAS_ARMV8_AES_CE_PATH
    if (ctx->use_armv8_ctr) {
        Aes128CtrArmv8(ctx->armv8_round_keys, ctx->armv8_iv, src, size, dest);
        return;
    }
#endif

    auto* const context = op == Op::Encrypt ? ctx->encryption_context : ctx->decryption_context;

    // reset
    ASSERT(EVP_CipherInit_ex(context, nullptr, nullptr, nullptr, nullptr, -1));

    const int block_size = EVP_CIPHER_CTX_get_block_size(context);
    ASSERT(block_size > 0 && block_size <= int(AesBlockBytes));

    const std::size_t whole_block_bytes = size - (size % block_size);
    int written = 0;

    if (whole_block_bytes != 0) {
        ASSERT(EVP_CipherUpdate(context, dest, &written, src, static_cast<int>(whole_block_bytes)));

        if (std::size_t(written) != whole_block_bytes) {
            LOG_WARNING(Crypto, "Not all data was processed requested={:016X}, actual={:016X}.",
                        whole_block_bytes, written);
        }
    }

    // tail
    const std::size_t tail = size - whole_block_bytes;
    if (tail == 0)
        return;

    std::array<u8, AesBlockBytes> tail_buffer{};
    std::memcpy(tail_buffer.data(), src + whole_block_bytes, tail);

    int tail_written = 0;

    ASSERT(EVP_CipherUpdate(context, tail_buffer.data(), &tail_written, tail_buffer.data(), block_size));

    if (tail_written != block_size) {
        LOG_WARNING(Crypto, "Tail block not fully processed requested={:016X}, actual={:016X}.",
                    block_size, tail_written);
    }

    std::memcpy(dest + whole_block_bytes, tail_buffer.data(), tail);
}

template <typename Key>
void AESCipher<Key>::XTSTranscode(const u8* src, std::size_t size, u8* dest, std::size_t sector_id, std::size_t sector_size, Op op) {
    ASSERT(size % sector_size == 0 && "XTS decryption size must be a multiple of sector size.");
    for (std::size_t i = 0; i < size; i += sector_size) {
        SetIV(CalculateNintendoTweak(sector_id++));
        Transcode(src + i, sector_size, dest + i, op);
    }
}

template <typename Key>
void AESCipher<Key>::SetIV(std::span<const u8> data) {
#ifdef EDEN_HAS_ARMV8_AES_CE_PATH
    if (ctx->use_armv8_ctr) {
        ASSERT(data.size() == ctx->armv8_iv.size());
        std::memcpy(ctx->armv8_iv.data(), data.data(), ctx->armv8_iv.size());
        return;
    }
#endif
    const int ret_enc = EVP_CipherInit_ex(ctx->encryption_context, nullptr, nullptr, nullptr, data.data(), -1);
    const int ret_dec = EVP_CipherInit_ex(ctx->decryption_context, nullptr, nullptr, nullptr, data.data(), -1);
    ASSERT(ret_enc == 1 && ret_dec == 1 && "Failed to set IV on OpenSSL contexts");
}

template class AESCipher<Key128>;
template class AESCipher<Key256>;
} // namespace Core::Crypto
