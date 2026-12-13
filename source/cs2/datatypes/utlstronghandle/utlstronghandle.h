#pragma once

struct ResourceBinding_t
{
    void* pData;
};

template<typename T>
class C_StrongHandle
{
public:
    operator T*() const
    {
        return pBinding ? static_cast<T*>(pBinding->pData) : nullptr;
    }

    const ResourceBinding_t* pBinding;
};
