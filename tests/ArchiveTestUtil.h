#pragma once
#include "PipelineRunner.h"
#include "TestUtil.h"
#include "archive/ArchiveReader.h"
#include "platform/EntryNames.h"

#include <archive.h>
#include <archive_entry.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Shared by the archive tests of every platform: archives as a hostile tool would write them, and the engine run
// as the app runs it, with this program as its worker.
namespace sd::test
{
    struct Crafted
    {
        std::string name;
        std::string data;
        int type = AE_IFREG;        // AE_IFREG, AE_IFDIR, AE_IFLNK
        std::string link;           // symlink target, or hard link target (with AE_IFREG)
        unsigned mode = 0644;
    };

    // Writes an archive with exactly the names given, the way a malicious tool would: libarchive's
    // writer does not clean names, only extraction should. A ZIP with a `password` is encrypted with
    // ZipCrypto (the password's UTF-8 bytes, as 7-Zip writes them), or as `encryption` says.
    inline void WriteCrafted(const std::wstring& path, const char* format, const std::vector<Crafted>& entries, bool store = false,
                             const char* password = nullptr, const char* encryption = "traditional")
    {
        const platform::ArchiveText text;
        struct archive* a = archive_write_new();
        if (std::string_view(format) == "zip")
        {
            archive_write_set_format_zip(a);
            if (store)
                archive_write_set_format_option(a, "zip", "compression", "store");
            if (password)
            {
                ASSERT_EQ(archive_write_set_format_option(a, "zip", "encryption", encryption), ARCHIVE_OK) << archive_error_string(a);
                ASSERT_EQ(archive_write_set_passphrase(a, password), ARCHIVE_OK) << archive_error_string(a);
            }
        }
        else
            archive_write_set_format_pax_restricted(a);
        ASSERT_EQ(platform::OpenArchiveFile(a, path), ARCHIVE_OK);
        for (const auto& c : entries)
        {
            struct archive_entry* e = archive_entry_new();
            archive_entry_copy_pathname(e, c.name.c_str());
            archive_entry_set_filetype(e, static_cast<unsigned>(c.type));
            archive_entry_set_perm(e, c.mode);
            archive_entry_set_mtime(e, 1589718896, 0);   // 2020-05-17 12:34:56 UTC
            if (c.type == AE_IFLNK)
                archive_entry_copy_symlink(e, c.link.c_str());
            else if (!c.link.empty())
                archive_entry_copy_hardlink(e, c.link.c_str());
            archive_entry_set_size(e, c.type == AE_IFREG && c.link.empty() ? static_cast<la_int64_t>(c.data.size()) : 0);
            ASSERT_GE(archive_write_header(a, e), ARCHIVE_WARN) << archive_error_string(a);
            if (c.type == AE_IFREG && c.link.empty() && !c.data.empty())
                archive_write_data(a, c.data.data(), c.data.size());
            archive_entry_free(e);
        }
        archive_write_close(a);
        archive_write_free(a);
    }

    // Relative path -> contents of every file under `root` ("sub/a.txt"), and "dir/" for folders.
    inline std::map<std::wstring, std::string> Tree(const std::filesystem::path& root)
    {
        std::map<std::wstring, std::string> out;
        for (const auto& e : std::filesystem::recursive_directory_iterator(root))
        {
            auto rel = std::filesystem::relative(e.path(), root).generic_wstring();
            if (e.is_directory())
                out[rel + L"/"] = "";
            else
                out[rel] = ReadAll(e.path().wstring());
        }
        return out;
    }

    // `name` ("sub/a.txt") in `folder`, as this platform writes paths.
    inline std::wstring In(const std::wstring& folder, const std::wstring& name)
    {
        return (std::filesystem::path(folder) / std::filesystem::path(name).make_preferred()).wstring();
    }

    class ArchiveTest : public ::testing::Test
    {
    protected:
        ArchiveTest() : recipes(dir), runner(std::make_shared<const ImageCodecs>(), nullptr) { UseTestWorker(); }
        ItemResult Run(const char* id, const std::wstring& source, std::stop_token stop = {})
        {
            return runner.Run(recipes.Get(id), 0, source, stop);
        }
        ItemResult Batch(const char* id, const std::vector<std::wstring>& sources, std::stop_token stop = {})
        {
            return runner.RunBatch(recipes.Get(id), 0, sources, stop);
        }
        TempDir dir;
        Recipes recipes;
        PipelineRunner runner;
    };
}
