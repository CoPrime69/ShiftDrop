// The Win32 side of officebridge/OfficeBridge.h: which office apps are installed. Microsoft's are run in
// OfficeCom.cpp, LibreOffice in LibreOffice.cpp.
#include "officebridge/OfficeBridge.h"
#include "PathUtil.h"

#include <objbase.h>
#include <shlobj.h>
#include <wil/resource.h>

#include <filesystem>
#include <format>

namespace sd::office
{
    namespace
    {
        std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* value, DWORD view)
        {
            wchar_t buffer[MAX_PATH * 2]{};
            DWORD size = sizeof(buffer);
            if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | view, nullptr, buffer, &size) != ERROR_SUCCESS)
                return {};
            return buffer;
        }

        // Is `progId` registered with an out-of-process server (an installed Office app)?
        bool HasLocalServer(const wchar_t* progId)
        {
            CLSID clsid{};
            if (FAILED(CLSIDFromProgID(progId, &clsid)))
                return false;
            wchar_t guid[64]{};
            StringFromGUID2(clsid, guid, 64);
            const auto key = std::format(L"CLSID\\{}\\LocalServer32", guid);
            HKEY h = nullptr;
            for (const DWORD view : { KEY_WOW64_64KEY, KEY_WOW64_32KEY })
                if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key.c_str(), 0, KEY_READ | view, &h) == ERROR_SUCCESS)
                {
                    RegCloseKey(h);
                    return true;
                }
            return false;
        }

        std::wstring FindSoffice()
        {
            // The installer records the program folder (".../LibreOffice/program") here.
            for (const HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
                for (const DWORD view : { RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY })
                {
                    auto dir = RegString(root, L"SOFTWARE\\LibreOffice\\UNO\\InstallPath", nullptr, view);
                    if (!dir.empty())
                    {
                        auto exe = (std::filesystem::path(dir) / L"soffice.exe").wstring();
                        if (IsFile(exe))
                            return exe;
                    }
                }
            for (const auto id : { FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86 })
            {
                wil::unique_cotaskmem_string dir;
                if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &dir)))
                {
                    auto exe = (std::filesystem::path(dir.get()) / L"LibreOffice" / L"program" / L"soffice.exe").wstring();
                    if (IsFile(exe))
                        return exe;
                }
            }
            return {};
        }

    }

    Apps DetectApps()
    {
        Apps apps;
        apps.word = HasLocalServer(L"Word.Application");
        apps.excel = HasLocalServer(L"Excel.Application");
        apps.powerpoint = HasLocalServer(L"PowerPoint.Application");
        apps.soffice = FindSoffice();
        return apps;
    }
}
