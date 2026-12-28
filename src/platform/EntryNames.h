#pragma once
#include "Secret.h"

#include <string>
#include <string_view>

struct archive;

// What the archives (src/archive) ask of the system about names and text: names from an archive made into ones
// a file can have here, names and passwords in old code pages, and libarchive's own use of text.
namespace sd::platform
{
    // ---- One entry's name (archive/Entries.cpp's SafeParts, which refuses "/..." and "..") ----
    // Does `c` separate folders in a name, besides '/'? (Archives made on Windows sometimes have '\'.)
    bool AlsoSeparates(wchar_t c);
    // Why `name`, which doesn't start with a separator, is still not inside the folder, or null: a drive letter.
    const wchar_t* LeavesFolder(std::wstring_view name);
    // Makes one part of a name a file name of this system. Returns why it must be refused instead, or null.
    const wchar_t* MakeFileName(std::wstring& part);

    // ---- Text without a charset ----
    // The code page old DOS and Windows ZIP tools wrote names in on this PC; on Linux, most PCs' (437).
    unsigned OemCodePage();
    // False when `raw` isn't all valid UTF-8, or the code page isn't known.
    bool FromUtf8(std::string_view raw, std::wstring& text);
    bool FromCodePage(unsigned codePage, std::string_view raw, std::wstring& text);
    // ZIP stores no charset for its password: WinZip AES and 7-Zip use UTF-8, older tools the ANSI or OEM
    // code page. False when `password` can't be written in it.
    enum class PasswordText
    {
        Utf8,
        Ansi,
        Oem,
    };
    bool EncodePassword(PasswordText form, std::wstring_view password, SecretBytes& bytes);

    // ---- libarchive ----
    // Linux: it reads and writes names in the thread's locale, which is a UTF-8 one for as long as this lives.
    class ArchiveText
    {
    public:
        ArchiveText();
        ~ArchiveText();
        ArchiveText(const ArchiveText&) = delete;
        ArchiveText& operator=(const ArchiveText&) = delete;

    private:
        void* m_before = nullptr;
    };
    // The charset libarchive is told that ZIP names without the UTF-8 flag are in; empty: it hands them over as
    // they are, and FromUtf8 and FromCodePage read them.
    std::string UnflaggedNames();
    // archive_write_open_filename, with a wide path. libarchive's code.
    int OpenArchiveFile(struct archive* a, const std::wstring& path);

    // Do files say themselves whether they can be run (Linux)? Then an archive's go on saying so.
    bool FilesSayRunnable();
}
