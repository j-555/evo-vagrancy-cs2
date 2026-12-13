#pragma once

// local-manifest updater, v1 (no network, no signing, no silent install).
//
// flow: version.json -> tools/publish.ps1 -> evo-manifest.json (+ evo.dll.new
// placed beside the launcher) -> launcher verifies -> restart -> re-verify
// -> replace evo.dll. Only evo.dll is staged; launcher self-replacement is
// explicitly out of scope (manifest may list evo_launcher.exe for inventory).
//
// ordering per plan: parse -> schema==1? -> channel==selected? -> filename
// allowlist (evo.dll only) -> path stays in launcher dir -> sizes sane ->
// hashes -> eligibility. SHA-256 is authoritative for artifact identity;
// version string is display/ordering only.

#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace Updater
{
    inline constexpr int kManifestSchema = 1;
    inline constexpr std::uint64_t kMaxSaneFileBytes = 64u * 1024u * 1024u;

    struct ManifestFile
    {
        std::string name;
        std::string sha256;
        std::uint64_t size = 0;
    };

    struct Manifest
    {
        int schema = 0;
        std::string evo;
        std::string channel;
        std::vector<ManifestFile> files;
        bool ok = false;
        std::string error;
    };

    // --- Minimal SHA-256 over a file (self-contained, no new lib dep). ---
    struct Sha256
    {
        std::uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        std::uint64_t total = 0;
        std::uint8_t buf[64]{};
        std::size_t buflen = 0;
        static std::uint32_t Rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
        void Block(const std::uint8_t* p)
        {
            static const std::uint32_t k[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
                0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
                0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
                0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138,
                0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624,
                0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
                0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f,
                0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
            std::uint32_t w[64]{};
            for (int i = 0; i < 16; ++i)
                w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
                    (std::uint32_t(p[i * 4 + 2]) << 8) | std::uint32_t(p[i * 4 + 3]);
            for (int i = 16; i < 64; ++i)
            {
                const std::uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const std::uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; ++i)
            {
                const std::uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
                const std::uint32_t ch = (e & f) ^ (~e & g);
                const std::uint32_t t1 = hh + S1 + ch + k[i] + w[i];
                const std::uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
                const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
                const std::uint32_t t2 = S0 + maj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
        void Update(const std::uint8_t* data, std::size_t len)
        {
            total += len;
            while (len)
            {
                const std::size_t take = buflen + len > sizeof(buf) ? sizeof(buf) - buflen : len;
                std::memcpy(buf + buflen, data, take);
                buflen += take;
                data += take;
                len -= take;
                if (buflen == sizeof(buf))
                {
                    Block(buf);
                    buflen = 0;
                }
            }
        }
        std::string Hex()
        {
            std::uint64_t bits = total * 8;
            std::uint8_t pad = 0x80;
            Update(&pad, 1);
            std::uint8_t zero = 0;
            while (buflen != 56)
                Update(&zero, 1);
            std::uint8_t lenb[8]{};
            for (int i = 0; i < 8; ++i)
                lenb[i] = static_cast<std::uint8_t>(bits >> (56 - i * 8));
            std::memcpy(buf + buflen, lenb, 8);
            Block(buf);
            char out[65]{};
            for (int i = 0; i < 8; ++i)
                std::snprintf(out + i * 8, 9, "%08x", h[i]);
            return std::string(out, 64);
        }
    };

    inline bool Sha256File(const std::wstring& path, std::string& outHex, std::uint64_t& outSize)
    {
        outHex.clear();
        outSize = 0;
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f)
            return false;
        Sha256 s;
        std::uint8_t chunk[1 << 16]{};
        std::size_t n = 0;
        while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0)
        {
            outSize += n;
            if (outSize > kMaxSaneFileBytes)
            {
                std::fclose(f);
                return false;
            }
            s.Update(chunk, n);
        }
        std::fclose(f);
        outHex = s.Hex();
        for (char& c : outHex)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return true;
    }

    inline std::string ToLower(std::string s)
    {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    // strict minimal JSON extractors for our known manifest shape.
    inline bool ExtractInt(const std::string& json, const char* key, long long& out)
    {
        const std::string k = std::string("\"") + key + "\"";
        const std::size_t p = json.find(k);
        if (p == std::string::npos)
            return false;
        const std::size_t c = json.find(':', p + k.size());
        if (c == std::string::npos)
            return false;
        out = std::strtoll(json.c_str() + c + 1, nullptr, 10);
        return true;
    }

    inline bool ExtractString(const std::string& json, const char* key, std::string& out)
    {
        const std::string k = std::string("\"") + key + "\"";
        const std::size_t p = json.find(k);
        if (p == std::string::npos)
            return false;
        const std::size_t c = json.find(':', p + k.size());
        if (c == std::string::npos)
            return false;
        // null literal allowed (signature).
        std::size_t v = c + 1;
        while (v < json.size() && (json[v] == ' ' || json[v] == '\t' || json[v] == '\n' || json[v] == '\r'))
            ++v;
        if (json.compare(v, 4, "null") == 0)
        {
            out.clear();
            return true;
        }
        const std::size_t q1 = json.find('"', v);
        if (q1 == std::string::npos)
            return false;
        const std::size_t q2 = json.find('"', q1 + 1);
        if (q2 == std::string::npos)
            return false;
        out = json.substr(q1 + 1, q2 - q1 - 1);
        return true;
    }

    inline Manifest ParseManifest(const std::string& json)
    {
        Manifest m;
        long long schema = 0;
        if (!ExtractInt(json, "schema", schema))
        {
            m.error = "manifest: missing schema";
            return m;
        }
        m.schema = static_cast<int>(schema);
        if (m.schema != kManifestSchema)
        {
            m.error = "manifest: unsupported schema";
            return m;
        }
        if (!ExtractString(json, "evo", m.evo) || m.evo.empty())
        {
            m.error = "manifest: missing evo version";
            return m;
        }
        if (!ExtractString(json, "channel", m.channel) || m.channel.empty())
        {
            m.error = "manifest: missing channel";
            return m;
        }
        // files[] entries: scan for {"name","sha256","size"} triples in order.
        std::size_t pos = 0;
        while (pos < json.size())
        {
            const std::size_t np = json.find("\"name\"", pos);
            if (np == std::string::npos)
                break;
            const std::size_t q1 = json.find('"', np + 6);
            const std::size_t q2 = q1 == std::string::npos ? std::string::npos : json.find('"', q1 + 1);
            if (q1 == std::string::npos || q2 == std::string::npos)
                break;
            ManifestFile f;
            f.name = json.substr(q1 + 1, q2 - q1 - 1);
            const std::size_t sp = json.find("\"sha256\"", q2);
            if (sp == std::string::npos || sp > q2 + 512)
                break;
            const std::size_t s1 = json.find('"', sp + 8);
            const std::size_t s2 = s1 == std::string::npos ? std::string::npos : json.find('"', s1 + 1);
            if (s1 == std::string::npos || s2 == std::string::npos)
                break;
            f.sha256 = ToLower(json.substr(s1 + 1, s2 - s1 - 1));
            const std::size_t zp = json.find("\"size\"", s2);
            if (zp == std::string::npos || zp > s2 + 512)
                break;
            const std::size_t zc = json.find(':', zp + 6);
            if (zc == std::string::npos)
                break;
            f.size = std::strtoull(json.c_str() + zc + 1, nullptr, 10);
            m.files.push_back(f);
            pos = zc + 1;
            if (m.files.size() >= 8)
                break;
        }
        if (m.files.empty())
        {
            m.error = "manifest: no files";
            return m;
        }
        m.ok = true;
        return m;
    }

    inline std::wstring DirOfModule()
    {
        std::vector<wchar_t> buffer(static_cast<std::size_t>(MAX_PATH));
        DWORD length = 0;
        for (;;)
        {
            length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length)
                return {};
            if (length < buffer.size())
                break;
            if (buffer.size() >= 32768)
                return {};
            buffer.resize(buffer.size() * 2);
        }
        std::wstring path(buffer.data(), length);
        const std::size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        return path.substr(0, slash + 1);
    }

    inline std::string ReadAllText(const std::wstring& path)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f)
            return {};
        std::string out;
        char chunk[4096]{};
        std::size_t n = 0;
        while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0)
        {
            if (out.size() + n > 1u * 1024u * 1024u)
                break; // manifests are small; refuse garbage
            out.append(chunk, n);
        }
        std::fclose(f);
        return out;
    }

    inline const ManifestFile* FindFile(const Manifest& m, const char* name)
    {
        if (!name)
            return nullptr;
        for (const auto& f : m.files)
        {
            if (f.name == name)
                return &f;
        }
        return nullptr;
    }

    inline bool IsAllowedStageName(const std::string& name)
    {
        // evo.dll stages for the startup swap. The launcher executable stages
        // for the rename-and-restart self-update (never hot-swapped in-use).
        return name == "evo.dll";
    }

    inline bool IsAllowedExeName(const std::string& name)
    {
        return name == "evo_launcher.exe";
    }

    // full path of the running module (used for self rename/relaunch).
    inline std::wstring OwnPath()
    {
        std::vector<wchar_t> buffer(static_cast<std::size_t>(MAX_PATH));
        DWORD length = 0;
        for (;;)
        {
            length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length)
                return {};
            if (length < buffer.size())
                break;
            if (buffer.size() >= 32768)
                return {};
            buffer.resize(buffer.size() * 2);
        }
        return std::wstring(buffer.data(), length);
    }
}
