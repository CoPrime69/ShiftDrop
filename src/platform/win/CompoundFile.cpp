// The Win32 side of platform/CompoundFile.h: COM's structured storage.
#include "platform/CompoundFile.h"

#include <windows.h>
#include <objbase.h>
#include <wil/resource.h>
#include <wrl/client.h>

#include <cstring>

namespace sd::platform
{
    CompoundRead ReadCompoundStream(const std::string& bytes, std::initializer_list<const wchar_t*> names, std::string& out)
    {
        using Microsoft::WRL::ComPtr;
        // An in-memory ILockBytes over a copy of the file, so a workbook open in Excel still reads.
        wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes.size()));
        if (!memory)
            return CompoundRead::OutOfMemory;
        if (void* p = GlobalLock(memory.get()))
        {
            std::memcpy(p, bytes.data(), bytes.size());
            GlobalUnlock(memory.get());
        }
        ComPtr<ILockBytes> lockBytes;
        if (FAILED(CreateILockBytesOnHGlobal(memory.get(), FALSE, &lockBytes)))
            return CompoundRead::Unreadable;
        ComPtr<IStorage> storage;
        if (FAILED(StgOpenStorageOnILockBytes(lockBytes.Get(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &storage)))
            return CompoundRead::NotCompound;
        ComPtr<IStream> stream;
        bool found = false;
        for (const wchar_t* name : names)
            if (!found)
                found = SUCCEEDED(storage->OpenStream(name, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream));
        if (!found)
            return CompoundRead::NoStream;
        STATSTG stat{};
        stream->Stat(&stat, STATFLAG_NONAME);
        if (stat.cbSize.QuadPart > (1ull << 31))
            return CompoundRead::TooLarge;
        std::string data(static_cast<size_t>(stat.cbSize.QuadPart), '\0');
        ULONG read = 0;
        if (!data.empty() && (FAILED(stream->Read(data.data(), static_cast<ULONG>(data.size()), &read)) || read != data.size()))
            return CompoundRead::Unreadable;
        out = std::move(data);
        return CompoundRead::Ok;
    }

    bool CanReadCompoundFiles(std::wstring*)
    {
        return true;
    }
}
