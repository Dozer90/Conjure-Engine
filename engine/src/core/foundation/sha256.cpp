#include "conjure/core/hash.h"

#include <algorithm>
#include <array>
#include <bit>
#include <format>

namespace conjure::core::hash {

    namespace {
        // SHA-256 (FIPS 180-4).

        constexpr usize SHA_BLOCK = 64;
        constexpr std::array<u32, 8> SHA_START = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
        };
        constexpr std::array<u32, 64> SHA_ROUNDS = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };

        void sha_block(std::array<u32, 8> &state, std::span<const std::byte> block) noexcept {
            std::array<u32, 64> words = {};
            for (usize index = 0; index < 16; ++index) {
                const usize at = index * 4;
                words[index] = (static_cast<u32>(block[at]) << 24u) | (static_cast<u32>(block[at + 1]) << 16u) |
                  (static_cast<u32>(block[at + 2]) << 8u) | static_cast<u32>(block[at + 3]);
            }
            for (usize index = 16; index < words.size(); ++index) {
                const u32 early = words[index - 15];
                const u32 late = words[index - 2];
                const u32 sigma0 = std::rotr(early, 7) ^ std::rotr(early, 18) ^ (early >> 3u);
                const u32 sigma1 = std::rotr(late, 17) ^ std::rotr(late, 19) ^ (late >> 10u);
                words[index] = words[index - 16] + sigma0 + words[index - 7] + sigma1;
            }
            // The standard's working variables a to h, in that order.
            std::array<u32, 8> work = state;
            for (usize index = 0; index < words.size(); ++index) {
                const u32 sum1 = std::rotr(work[4], 6) ^ std::rotr(work[4], 11) ^ std::rotr(work[4], 25);
                const u32 choice = (work[4] & work[5]) ^ (~work[4] & work[6]);
                const u32 first = work[7] + sum1 + choice + SHA_ROUNDS[index] + words[index];
                const u32 sum0 = std::rotr(work[0], 2) ^ std::rotr(work[0], 13) ^ std::rotr(work[0], 22);
                const u32 majority = (work[0] & work[1]) ^ (work[0] & work[2]) ^ (work[1] & work[2]);
                work = {
                    first + sum0 + majority, work[0], work[1], work[2], work[3] + first, work[4], work[5], work[6]
                };
            }
            for (usize index = 0; index < state.size(); ++index) {
                state[index] += work[index];
            }
        }
    }

    std::string sha256(std::span<const std::byte> bytes) {
        std::array<u32, 8> state = SHA_START;
        const usize whole = bytes.size() - bytes.size() % SHA_BLOCK;
        for (usize offset = 0; offset < whole; offset += SHA_BLOCK) {
            sha_block(state, bytes.subspan(offset, SHA_BLOCK));
        }
        // The rest, a 1 bit, zeros, and the length in bits as the last 8 bytes of a block.
        const std::span<const std::byte> rest = bytes.subspan(whole);
        std::array<std::byte, SHA_BLOCK * 2> tail = {};
        std::copy(rest.begin(), rest.end(), tail.begin());
        tail[rest.size()] = std::byte{0x80};
        const usize tailSize = rest.size() + 9 <= SHA_BLOCK ? SHA_BLOCK : tail.size();
        const u64 bitCount = static_cast<u64>(bytes.size()) * 8;
        for (usize index = 0; index < 8; ++index) {
            tail[tailSize - 1 - index] = static_cast<std::byte>((bitCount >> (8 * index)) & 0xFFu);
        }
        for (usize offset = 0; offset < tailSize; offset += SHA_BLOCK) {
            sha_block(
              state,
              std::span<const std::byte>(tail).subspan(offset, SHA_BLOCK)
            );
        }
        std::string digest = {};
        for (const u32 word : state) {
            digest += std::format("{:08x}", word);
        }
        return digest;
    }
}
