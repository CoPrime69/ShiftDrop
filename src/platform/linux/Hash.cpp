// The Linux version of src/Hash.cpp: SHA-256 (FIPS 180-4) of a file, computed here rather than with a
// crypto library, since a file's checksum for Undo is all ShiftDrop needs. The NIST test vectors in
// HelperTests hold it, and Windows' CNG, to the same answers.
#include "Hash.h"
#include "Utf.h"
#include "platform/linux/OpenFile.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace sd
{
    namespace
    {
        constexpr std::array<uint32_t, 64> kRound = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
        };

        class Sha256
        {
        public:
            void Add(const uint8_t* data, size_t size)
            {
                m_total += size;
                while (size > 0)
                {
                    const size_t take = std::min(size, m_block.size() - m_used);
                    std::copy(data, data + take, m_block.begin() + static_cast<ptrdiff_t>(m_used));
                    m_used += take;
                    data += take;
                    size -= take;
                    if (m_used == m_block.size())
                    {
                        Compress();
                        m_used = 0;
                    }
                }
            }

            std::array<uint8_t, 32> Finish()
            {
                const uint64_t bits = m_total * 8;
                const uint8_t one = 0x80, zero = 0;
                Add(&one, 1);
                while (m_used != 56)
                    Add(&zero, 1);
                for (int i = 7; i >= 0; --i)
                {
                    const auto b = static_cast<uint8_t>(bits >> (i * 8));
                    Add(&b, 1);
                }
                std::array<uint8_t, 32> digest{};
                for (size_t i = 0; i < 8; ++i)
                    for (size_t j = 0; j < 4; ++j)
                        digest[i * 4 + j] = static_cast<uint8_t>(m_state[i] >> (24 - 8 * j));
                return digest;
            }

        private:
            void Compress()
            {
                std::array<uint32_t, 64> w{};
                for (size_t i = 0; i < 16; ++i)
                    w[i] = uint32_t{ m_block[i * 4] } << 24 | uint32_t{ m_block[i * 4 + 1] } << 16 | uint32_t{ m_block[i * 4 + 2] } << 8 |
                           m_block[i * 4 + 3];
                for (size_t i = 16; i < 64; ++i)
                {
                    const uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                    const uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
                }
                auto [a, b, c, d, e, f, g, h] = m_state;
                for (size_t i = 0; i < 64; ++i)
                {
                    const uint32_t t1 = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
                    const uint32_t t2 = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
                    h = g;
                    g = f;
                    f = e;
                    e = d + t1;
                    d = c;
                    c = b;
                    b = a;
                    a = t1 + t2;
                }
                const std::array<uint32_t, 8> add = { a, b, c, d, e, f, g, h };
                for (size_t i = 0; i < 8; ++i)
                    m_state[i] += add[i];
            }

            std::array<uint32_t, 8> m_state = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
            std::array<uint8_t, 64> m_block{};
            size_t m_used = 0;
            uint64_t m_total = 0;
        };
    }

    std::string Sha256File(const std::wstring& path, uint64_t* size)
    {
        const int fd = platform::OpenRegularFile(Narrow(path), O_RDONLY);
        if (fd < 0)
            return {};
        posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
        Sha256 hash;
        std::vector<uint8_t> buffer(1 << 20);
        uint64_t total = 0;
        for (;;)
        {
            const ssize_t n = read(fd, buffer.data(), buffer.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
            {
                close(fd);
                return {};
            }
            if (n == 0)
                break;
            total += static_cast<uint64_t>(n);
            hash.Add(buffer.data(), static_cast<size_t>(n));
        }
        close(fd);
        if (size)
            *size = total;

        static const char hex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (const uint8_t b : hash.Finish())
        {
            out.push_back(hex[b >> 4]);
            out.push_back(hex[b & 15]);
        }
        return out;
    }
}
