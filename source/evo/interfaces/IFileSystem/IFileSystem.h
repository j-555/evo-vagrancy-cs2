#pragma once

#include "../../utils/memory/vfunc/vfunc.h"
#include "../../utils/memory/vtable/vtable.h"

class IFileSystem
{
public:
    // VFileSystem017's IBaseFileSystem slots, matching the local Evo SDK:
    // Read=11, Open=13, Close=14, Size(handle)=17, FileExists=21.
    [[nodiscard]] void* Open(const char* fileName, const char* options, const char* pathID = "GAME")
    {
        return VTable::Call<void*, VTableIndex::kFileOpen>(this, nullptr, fileName, options, pathID);
    }

    [[nodiscard]] int Read(void* output, int size, void* handle)
    {
        return VTable::Call<int, VTableIndex::kFileRead>(this, 0, output, size, handle);
    }

    void Close(void* handle)
    {
        VTable::CallVoid<VTableIndex::kFileClose>(this, handle);
    }

    // IBaseFileSystem methods from VFileSystem017. Keep these as separate
    // wrappers so callers can derive a length from the handle when Size()
    // reports zero for a packed search-path file.
    void Seek(void* handle, int position, int seekType)
    {
        VTable::CallVoid<VTableIndex::kFileSeek>(this, handle, position, seekType);
    }

    [[nodiscard]] unsigned int Tell(void* handle)
    {
        return VTable::Call<unsigned int, VTableIndex::kFileTell>(this, 0, handle);
    }

    [[nodiscard]] unsigned int Size(void* handle)
    {
        return VTable::Call<unsigned int, VTableIndex::kFileSize>(this, 0, handle);
    }

    [[nodiscard]] bool Exists(const char* fileName, const char* pathID = "GAME")
    {
        return VTable::Call<bool, VTableIndex::kFileExists>(this, false, fileName, pathID);
    }
};
