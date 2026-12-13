#pragma once

// compile-time string obfuscation (self-made, header-only, CRT-only).
//
// goal: keep static identifiers (IPC event names, log filenames, window
// classes, config names) out of the binary's string tables, where file and
// memory scanners look first. Plaintext only ever exists in short-lived
// thread-local buffers at runtime.
//
// usage:
//   const char* p = CRYPT("evo_debug.log");        // narrow
//   const wchar_t* w = CRYPT_W(L"Local\\evo_x");   // wide
//
// notes:
// - Salt mixes __LINE__ so identical literals at different sites encrypt
//   differently. Don't put CRYPT twice on one physical line and expect
//   different streams (same line => same stream; still correct, just shared).
// - Display strings (menu text, console diagnostics) stay plaintext on purpose.

#include <cstddef>
#include <cstdint>

namespace StrCrypt
{
    constexpr std::uint64_t kGolden = 0x9E3779B97F4A7C15ull;

    constexpr std::uint64_t Mix(std::uint64_t z) // splitmix64 finalize
    {
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    constexpr std::uint8_t Key(std::size_t i, std::uint64_t salt)
    {
        return static_cast<std::uint8_t>(Mix(static_cast<std::uint64_t>(i) + salt * kGolden) >> 17);
    }

    template <std::size_t N>
    struct EncA
    {
        char c[N]{};
        constexpr EncA(const char (&s)[N], std::uint64_t salt)
        {
            for (std::size_t i = 0; i < N; ++i)
                c[i] = static_cast<char>(s[i] ^ static_cast<char>(Key(i, salt)));
        }
    };

    template <std::size_t N>
    struct EncW
    {
        wchar_t c[N]{};
        constexpr EncW(const wchar_t (&s)[N], std::uint64_t salt)
        {
            for (std::size_t i = 0; i < N; ++i)
            {
                const std::uint64_t k = (static_cast<std::uint64_t>(Key(i * 2, salt)) << 8) |
                    static_cast<std::uint64_t>(Key(i * 2 + 1, salt));
                c[i] = static_cast<wchar_t>(s[i] ^ static_cast<wchar_t>(k & 0xFFFFu));
            }
        }
    };
}

#define EVO_CRYPT_SALT(__line) (static_cast<std::uint64_t>(__line) * 2654435761ull + 0x9E37ull)

// SEH-safe variants: decrypt into a caller-provided stack buffer (no
// thread_local, no dynamic init; usable inside __try and DllMain).
//   char buf[sizeof("...")]; CRYPT_INTO("...", buf);
#define CRYPT_INTO(s, buf)                                                        \
    do {                                                                         \
        constexpr auto evo_crypt_e =                                             \
            ::StrCrypt::EncA<sizeof(s)>(s, EVO_CRYPT_SALT(__LINE__));            \
        for (std::size_t evo_crypt_i = 0; evo_crypt_i < sizeof(s); ++evo_crypt_i) \
            (buf)[evo_crypt_i] = evo_crypt_e.c[evo_crypt_i] ^                    \
                static_cast<char>(::StrCrypt::Key(evo_crypt_i, EVO_CRYPT_SALT(__LINE__))); \
    } while (0)

#define CRYPT_W_INTO(s, buf)                                                      \
    do {                                                                         \
        constexpr auto evo_crypt_e =                                               \
            ::StrCrypt::EncW<sizeof(s) / sizeof(wchar_t)>(s, EVO_CRYPT_SALT(__LINE__)); \
        for (std::size_t evo_crypt_i = 0; evo_crypt_i < sizeof(s) / sizeof(wchar_t); ++evo_crypt_i) \
        {                                                                          \
            const std::uint64_t evo_crypt_k =                                      \
                (static_cast<std::uint64_t>(::StrCrypt::Key(evo_crypt_i * 2, EVO_CRYPT_SALT(__LINE__))) << 8) | \
                static_cast<std::uint64_t>(::StrCrypt::Key(evo_crypt_i * 2 + 1, EVO_CRYPT_SALT(__LINE__))); \
            (buf)[evo_crypt_i] =                                                   \
                static_cast<wchar_t>(evo_crypt_e.c[evo_crypt_i] ^ static_cast<wchar_t>(evo_crypt_k & 0xFFFFu)); \
        }                                                                          \
    } while (0)

#define CRYPT(s)                                                                 \
    ([&]() -> const char* {                                                      \
        thread_local char evo_crypt_buf[sizeof(s)]{};                            \
        constexpr auto evo_crypt_e =                                             \
            ::StrCrypt::EncA<sizeof(s)>(s, EVO_CRYPT_SALT(__LINE__));            \
        for (std::size_t evo_crypt_i = 0; evo_crypt_i < sizeof(s); ++evo_crypt_i) \
            evo_crypt_buf[evo_crypt_i] = evo_crypt_e.c[evo_crypt_i] ^             \
                static_cast<char>(::StrCrypt::Key(evo_crypt_i, EVO_CRYPT_SALT(__LINE__))); \
        return evo_crypt_buf;                                                    \
    }())

#define CRYPT_W(s)                                                                 \
    ([&]() -> const wchar_t* {                                                     \
        thread_local wchar_t evo_crypt_buf[sizeof(s) / sizeof(wchar_t)]{};         \
        constexpr auto evo_crypt_e =                                               \
            ::StrCrypt::EncW<sizeof(s) / sizeof(wchar_t)>(s, EVO_CRYPT_SALT(__LINE__)); \
        for (std::size_t evo_crypt_i = 0; evo_crypt_i < sizeof(s) / sizeof(wchar_t); ++evo_crypt_i) \
        {                                                                          \
            const std::uint64_t evo_crypt_k =                                      \
                (static_cast<std::uint64_t>(::StrCrypt::Key(evo_crypt_i * 2, EVO_CRYPT_SALT(__LINE__))) << 8) | \
                static_cast<std::uint64_t>(::StrCrypt::Key(evo_crypt_i * 2 + 1, EVO_CRYPT_SALT(__LINE__))); \
            evo_crypt_buf[evo_crypt_i] =                                           \
                static_cast<wchar_t>(evo_crypt_e.c[evo_crypt_i] ^ static_cast<wchar_t>(evo_crypt_k & 0xFFFFu)); \
        }                                                                          \
        return evo_crypt_buf;                                                      \
    }())
