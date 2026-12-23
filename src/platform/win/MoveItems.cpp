// The Windows side of platform/MoveItems.h, through the shell's IFileOperation, and FileMove.h's folder
// and file pickers. STA threads only: IFileOperation is not supported in the MTA.
#include "ErrorText.h"
#include "FileMove.h"
#include "Strings.h"
#include "UiThread.h"
#include "platform/MoveItems.h"

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wil/resource.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <format>

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

namespace sd
{
    namespace
    {
        // The dialog remembers its last folder per client GUID, so "Move to…" reopens where you moved last.
        // {6B1F8E2A-3C47-4D0B-9E55-2A7C1D9F4B63}
        constexpr GUID kMoveDialogGuid = { 0x6b1f8e2a, 0x3c47, 0x4d0b, { 0x9e, 0x55, 0x2a, 0x7c, 0x1d, 0x9f, 0x4b, 0x63 } };

        // The shell reports long paths ("C:\Users\runneradmin\..."), while a path we were handed can use
        // 8.3 short names ("C:\Users\RUNNER~1\..."); compare in the long form. Only works while the item exists.
        std::wstring LongPath(const std::wstring& path)
        {
            const DWORD n = GetLongPathNameW(path.c_str(), nullptr, 0);
            if (n == 0)
                return path;
            std::wstring out(n, L'\0');
            const DWORD written = GetLongPathNameW(path.c_str(), out.data(), n);
            if (written == 0 || written >= n)
                return path;
            out.resize(written);
            return out;
        }

        std::wstring PathOf(IShellItem* item)
        {
            wil::unique_cotaskmem_string path;
            if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                return path.get();
            return {};
        }

        // Collects where each item ended up. With FOF_RENAMEONCOLLISION the shell may pick "name (2)",
        // and PostMoveItem (PostRenameItem for a rename) is the only place that reports the final name.
        // For folders moved across drives it is also called for every file inside; the caller keeps only
        // the top-level items it asked for.
        class MoveSink final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileOperationProgressSink>
        {
        public:
            struct Entry
            {
                std::wstring source;
                std::wstring destination;
                HRESULT hr = S_OK;
            };
            std::vector<Entry> entries;

            IFACEMETHODIMP PostMoveItem(DWORD, IShellItem* item, IShellItem*, LPCWSTR, HRESULT hrMove, IShellItem* created) override
            {
                entries.push_back(Entry{ PathOf(item), PathOf(created), hrMove });
                return S_OK;
            }

            IFACEMETHODIMP StartOperations() override { return S_OK; }
            IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
            IFACEMETHODIMP PostRenameItem(DWORD, IShellItem* item, LPCWSTR, HRESULT hrRename, IShellItem* created) override
            {
                entries.push_back(Entry{ PathOf(item), PathOf(created), hrRename });
                return S_OK;
            }

            IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
            IFACEMETHODIMP ResetTimer() override { return S_OK; }
            IFACEMETHODIMP PauseTimer() override { return S_OK; }
            IFACEMETHODIMP ResumeTimer() override { return S_OK; }
        };

        // Runs what was queued on `op`, and writes down where each queued item ended up.
        void Perform(IFileOperation* op, std::vector<platform::Moving>& items, const std::vector<std::wstring>& longSources)
        {
            auto sink = Microsoft::WRL::Make<MoveSink>();
            DWORD cookie = 0;
            const bool advised = sink && SUCCEEDED(op->Advise(sink.Get(), &cookie));
            const HRESULT performed = op->PerformOperations();
            if (advised)
                op->Unadvise(cookie);

            for (size_t i = 0; i < items.size(); ++i)
            {
                auto& item = items[i];
                if (!item.error.empty())
                    continue;
                bool reported = false;
                for (const auto& e : sink ? sink->entries : std::vector<MoveSink::Entry>{})
                {
                    if (!EqualsNoCase(e.source, longSources[i]) && !EqualsNoCase(e.source, item.from))
                        continue;   // a file inside a moved folder
                    reported = true;
                    if (SUCCEEDED(e.hr) && !e.destination.empty())
                        item.to = e.destination;
                    else
                        item.error = HResultMessage(FAILED(e.hr) ? e.hr : E_FAIL);
                }
                if (!reported)
                    item.error = HResultMessage(FAILED(performed) ? performed : HRESULT_FROM_WIN32(ERROR_CANCELLED));
            }
        }
    }

    bool PickDestinationFolder(HWND owner, size_t itemCount, std::wstring& folder, std::wstring_view verb)
    {
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
            return false;
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        dialog->SetClientGuid(kMoveDialogGuid);
        const auto title = itemCount == 1 ? std::format(L"{} 1 item to", verb) : std::format(L"{} {} items to", verb, itemCount);
        dialog->SetTitle(title.c_str());
        dialog->SetOkButtonLabel(std::format(L"{} here", verb).c_str());

        BringToFront(owner);
        if (FAILED(dialog->Show(owner)))   // HRESULT_FROM_WIN32(ERROR_CANCELLED) when the user closes it
            return false;
        ComPtr<IShellItem> result;
        if (FAILED(dialog->GetResult(&result)))
            return false;
        folder = PathOf(result.Get());
        return !folder.empty();
    }

    bool PickFiles(HWND owner, std::wstring_view title, std::wstring_view typeName, std::wstring_view patterns,
                   std::vector<std::wstring>& files)
    {
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
            return false;
        const std::wstring name(typeName), spec(patterns), caption(title);
        const COMDLG_FILTERSPEC types[] = { { name.c_str(), spec.c_str() } };
        dialog->SetFileTypes(1, types);
        dialog->SetTitle(caption.c_str());
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        if (FAILED(dialog->Show(owner)))   // HRESULT_FROM_WIN32(ERROR_CANCELLED) when the user closes it
            return false;
        ComPtr<IShellItemArray> results;
        DWORD count = 0;
        if (FAILED(dialog->GetResults(&results)) || FAILED(results->GetCount(&count)))
            return false;
        files.clear();
        for (DWORD i = 0; i < count; ++i)
        {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(results->GetItemAt(i, &item)))
                if (auto path = PathOf(item.Get()); !path.empty())
                    files.push_back(std::move(path));
        }
        return !files.empty();
    }
}

namespace sd::platform
{
    void MoveItems(std::vector<Moving>& items, const std::wstring& folder)
    {
        ComPtr<IFileOperation> op;
        ComPtr<IShellItem> destination;
        HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
        if (SUCCEEDED(hr))
        {
            // No FOF_NOCONFIRMATION on purpose: should the shell ever want to ask (it shouldn't, with
            // RENAMEONCOLLISION), asking beats answering "yes" to a question we did not foresee.
            // FOF_ALLOWUNDO also puts the move on Explorer's own Ctrl+Z stack.
            hr = op->SetOperationFlags(FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION | FOF_NOCONFIRMMKDIR | FOF_NOERRORUI | FOF_SILENT);
        }
        if (SUCCEEDED(hr))
            hr = SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&destination));

        std::vector<std::wstring> longSources;
        size_t queued = 0;
        for (auto& moving : items)
        {
            longSources.push_back(LongPath(moving.from));
            if (FAILED(hr))
            {
                moving.error = HResultMessage(hr);
                continue;
            }
            ComPtr<IShellItem> item;
            const HRESULT itemHr = SHCreateItemFromParsingName(moving.from.c_str(), nullptr, IID_PPV_ARGS(&item));
            if (SUCCEEDED(itemHr) && SUCCEEDED(op->MoveItem(item.Get(), destination.Get(), nullptr, nullptr)))
                ++queued;
            else
                moving.error = HResultMessage(FAILED(itemHr) ? itemHr : E_FAIL);
        }
        if (queued > 0)
            Perform(op.Get(), items, longSources);
    }

    void RenameItems(std::vector<Moving>& items)
    {
        ComPtr<IFileOperation> op;
        HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
        if (SUCCEEDED(hr))
            hr = op->SetOperationFlags(FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION | FOF_NOERRORUI | FOF_SILENT);

        std::vector<std::wstring> longSources;
        size_t queued = 0;
        for (auto& moving : items)
        {
            longSources.push_back(LongPath(moving.from));
            if (FAILED(hr))
            {
                moving.error = HResultMessage(hr);
                continue;
            }
            ComPtr<IShellItem> item;
            const HRESULT itemHr = SHCreateItemFromParsingName(moving.from.c_str(), nullptr, IID_PPV_ARGS(&item));
            if (SUCCEEDED(itemHr) && SUCCEEDED(op->RenameItem(item.Get(), moving.name.c_str(), nullptr)))
                ++queued;
            else
                moving.error = HResultMessage(FAILED(itemHr) ? itemHr : E_FAIL);
        }
        if (queued > 0)
            Perform(op.Get(), items, longSources);
    }

    std::wstring ItemPath(const std::wstring& path) { return LongPath(path); }
    std::wstring FolderPath(const std::wstring& path) { return LongPath(path); }
    bool SamePath(const std::wstring& a, const std::wstring& b)
    {
        if (a.size() != b.size())
            return false;
        std::wstring x(a), y(b);
        std::replace(x.begin(), x.end(), L'/', L'\\');
        std::replace(y.begin(), y.end(), L'/', L'\\');
        return EqualsNoCase(x, y);
    }
}
