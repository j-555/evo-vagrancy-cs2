#pragma once

#include <filesystem>
#include <Windows.h>
#include <shlobj.h>

// per-user state root shared by configs, theme presets and music settings.
// falls back twice when USERPROFILE is missing so first runs still land
// somewhere writable.
inline std::filesystem::path ProfileRoot()
{
    wchar_t profile[32768]{};
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", profile, 32768);
    std::filesystem::path root = (n && n < 32768) ? std::filesystem::path(profile)
                                                  : std::filesystem::path();
    if (root.empty())
    {
        PWSTR known = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &known)))
        {
            root = known;
            CoTaskMemFree(known);
        }
    }
    if (root.empty())
        root = std::filesystem::current_path();
    return root / ".standalone_skinchanger";
}
