#pragma once
#include "platform/WinTypes.h"

#include <string>
#include <sys/stat.h>
#include <vector>

namespace sd::platform
{
    // Moves files, links and folders to new full paths, without ever replacing what is there. On one
    // filesystem that is a rename. To another each is copied to a staging name of ours beside its new one
    // and renamed into place; the originals stay until Finish, which writes everything out to the disk once
    // and only then removes them: those that are still as they were copied. If anything fails before that,
    // the staging copy goes and the original stays whole.
    class ItemMover
    {
    public:
        ItemMover() = default;
        ItemMover(const ItemMover&) = delete;
        ItemMover& operator=(const ItemMover&) = delete;

        struct Result
        {
            HRESULT hr = S_OK;
            bool taken = false;       // something is at `to` already: another name may do
            std::wstring error;       // why not, where the code's own text wouldn't say
        };
        Result Move(const std::wstring& from, const std::wstring& to);

        // A move whose original, or some of it, had to stay: it is at `to` in full as well.
        struct Stayed
        {
            std::wstring from, to;
            std::wstring error;
        };
        std::vector<Stayed> Finish();

    private:
        // Something that was copied, as it was just before.
        struct Copied
        {
            std::string path;
            struct stat was;
        };
        struct Pending
        {
            std::wstring from, to;
            std::vector<Copied> originals;   // a folder after what is in it
        };
        Result MoveAcross(const std::wstring& from, const std::wstring& to);
        static int Copy(const std::string& from, const std::string& to, bool made, std::vector<Copied>& copied);

        std::vector<Pending> m_pending;
        std::vector<Stayed> m_stayed;
    };

    // `path` without a slash at its end, which would make a folder's name empty.
    std::wstring WithoutEndSlash(const std::wstring& path);
}
