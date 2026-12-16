// The Win32 side of platform/RecycleBin.h: the shell's IFileOperation, so a recycle or a move back is
// on Explorer's own undo stack too (FOF_ALLOWUNDO).
#include "platform/RecycleBin.h"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>

using Microsoft::WRL::ComPtr;

namespace sd::platform
{
    namespace
    {
        ComPtr<IFileOperation> NewOperation(DWORD flags, HWND owner, HRESULT& hr)
        {
            ComPtr<IFileOperation> op;
            hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
            if (SUCCEEDED(hr))
                hr = op->SetOperationFlags(flags);
            if (SUCCEEDED(hr))
                op->SetOwnerWindow(owner);
            return op;
        }

        HRESULT Perform(IFileOperation* op)
        {
            HRESULT hr = op->PerformOperations();
            BOOL aborted = FALSE;
            if (SUCCEEDED(hr) && SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && aborted)
                hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            return hr;
        }
    }

    const wchar_t* RecycleBinName()
    {
        return L"Recycle Bin";
    }

    HRESULT RecycleItems(const std::vector<std::wstring>& paths, HWND owner)
    {
        // FOFX_RECYCLEONDELETE (with FOF_ALLOWUNDO): delete means "move to Recycle Bin", never a hard delete.
        HRESULT hr = S_OK;
        auto op = NewOperation(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | FOFX_RECYCLEONDELETE, owner, hr);
        for (const auto& path : paths)
        {
            if (FAILED(hr))
                break;
            ComPtr<IShellItem> shellItem;
            hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&shellItem));
            if (SUCCEEDED(hr))
                hr = op->DeleteItem(shellItem.Get(), nullptr);
        }
        if (SUCCEEDED(hr))
            hr = Perform(op.Get());
        return hr;
    }

    HRESULT PutItemsBack(const std::vector<PutBack>& items, bool rename, HWND owner, std::vector<std::wstring>&)
    {
        // No FOF_NOCONFIRMATION and no RENAMEONCOLLISION: if a name appears between our check and
        // the move, the shell asks instead of overwriting or putting the item back under a new name.
        HRESULT hr = S_OK;
        auto op = NewOperation(FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR | FOF_NOERRORUI | FOF_SILENT, owner, hr);
        for (const auto& item : items)
        {
            if (FAILED(hr))
                break;
            const std::filesystem::path original(item.to);
            const auto parent = original.parent_path().wstring();
            // The original folder may have been deleted since; recreate it (FOF_NOCONFIRMMKDIR).
            SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
            ComPtr<IShellItem> shellItem, parentItem;
            hr = SHCreateItemFromParsingName(item.from.c_str(), nullptr, IID_PPV_ARGS(&shellItem));
            if (SUCCEEDED(hr))
                hr = SHCreateItemFromParsingName(parent.c_str(), nullptr, IID_PPV_ARGS(&parentItem));
            if (SUCCEEDED(hr))
                hr = rename ? op->RenameItem(shellItem.Get(), original.filename().c_str(), nullptr)
                            : op->MoveItem(shellItem.Get(), parentItem.Get(), original.filename().c_str(), nullptr);
        }
        if (SUCCEEDED(hr))
            hr = Perform(op.Get());
        return hr;
    }
}
