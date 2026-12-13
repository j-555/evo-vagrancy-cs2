#pragma once
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <cstring>

namespace Weather::Assets {
    inline bool Deploy() {
        try {
            wchar_t path[32768]{};
            const auto client=GetModuleHandleW(L"client.dll");
            if(!client || !GetModuleFileNameW(client,path,32768)) return false;
            auto root=std::filesystem::path(path).parent_path().parent_path().parent_path();
            root/=L"particles/vagrancy";
            HMODULE module=nullptr;
            if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&Deploy),&module)) return false;
            struct Asset {int id;const wchar_t* name;};
            constexpr Asset assets[]{{4102,L"world_floating_v4.vpcf_c"},
                {4105,L"velocity_stars.vpcf_c"}};
            std::filesystem::create_directories(root);
            for(const auto& asset:assets) {
                auto resource=FindResourceW(module,MAKEINTRESOURCEW(asset.id),MAKEINTRESOURCEW(10));if(!resource) return false;
                auto loaded=LoadResource(module,resource);const auto size=SizeofResource(module,resource);
                const auto data=static_cast<const char*>(LockResource(loaded));if(!data || !size) return false;
                const auto destination=root/asset.name;
                std::ifstream existing(destination,std::ios::binary);
                std::vector<char> bytes((std::istreambuf_iterator<char>(existing)),{});existing.close();
                if(bytes.size()==size && !std::memcmp(bytes.data(),data,size)) continue;
                auto temporary=destination;temporary+=L".tmp";
                {std::ofstream file(temporary,std::ios::binary|std::ios::trunc);file.write(data,size);if(!file) return false;}
                if(!MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
            }
            return true;
        } catch(...) {return false;}
    }
}
