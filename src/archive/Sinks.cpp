#include "archive/Sinks.h"
#include "platform/FileNames.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <random>

namespace sd::archive
{
    namespace
    {
        std::vector<std::wstring> Split(const std::wstring& name)
        {
            std::vector<std::wstring> parts;
            size_t start = 0;
            while (start <= name.size())
            {
                const size_t end = std::min(name.find(L'/', start), name.size());
                if (end > start)
                    parts.push_back(name.substr(start, end - start));
                start = end + 1;
            }
            return parts;
        }

        Result WriteError(const std::wstring& what)
        {
            return Fail(Status::Io, platform::DiskFull() ? L"the disk is full" : std::format(L"cannot write {} ({})", what, platform::WhyFailed()));
        }

        // An entry's name as the file system compares names.
        std::wstring KeyOf(const std::wstring& name) { return platform::NameKey(name); }

        // `name` in `folder`.
        std::wstring In(const std::wstring& folder, const std::wstring& name) { return (std::filesystem::path(folder) / name).wstring(); }

        // "name (2).ext" for the n-th file wanting the same name.
        std::wstring Numbered(const std::wstring& path, int n)
        {
            const std::filesystem::path p(path);
            return (p.parent_path() / std::format(L"{} ({}){}", p.stem().wstring(), n, p.extension().wstring())).wstring();
        }
    }

    // ---- GuardSink ------------------------------------------------------------------------------

    GuardSink::GuardSink(IEntrySink& inner, const Limits& limits, uint64_t inputSize, std::wstring rawName)
        : m_inner(inner), m_limits(limits), m_inputSize(inputSize), m_rawName(std::move(rawName))
    {
    }

    Result GuardSink::Charge(uint64_t n)
    {
        bytes += n;
        if (bytes > m_limits.maxTotalBytes)
            return Fail(Status::Limit, std::format(L"it unpacks to more than {} GB", m_limits.maxTotalBytes >> 30));
        if (bytes > m_limits.ratioAfterBytes && m_inputSize > 0 && static_cast<double>(bytes) > m_limits.maxRatio * static_cast<double>(m_inputSize))
            return Fail(Status::Limit, L"it unpacks to far more than its own size (a zip bomb?)");
        return {};
    }

    Result GuardSink::Begin(const Entry& in)
    {
        if (++m_entries > m_limits.maxEntries)
            return Fail(Status::Limit, std::format(L"it has more than {} entries", m_limits.maxEntries));
        Entry e = in;
        m_skip = false;
        m_declared = e.type == EntryType::File ? e.size : -1;
        m_received = 0;
        if (!m_rawName.empty() && e.type == EntryType::File)
            e.name = m_rawName;

        std::vector<std::wstring> parts;
        std::wstring why;
        if (!SafeParts(e.name, parts, &why))
            return Fail(Status::Unsafe, std::format(L"it contains {} (\"{}\"), so nothing was extracted", why, e.name.substr(0, 120)));
        if (e.type == EntryType::Symlink || e.type == EntryType::Other)
        {
            // A link could point anywhere (C:\Windows, or ..\..): never created. Windows also needs
            // Developer Mode to create symlinks at all.
            ++skippedLinks;
            m_skip = true;
            return {};
        }
        if (parts.empty())
        {
            m_skip = true;   // "./" — the root itself
            return {};
        }
        e.name = JoinParts(parts, L'/');
        if (e.type == EntryType::Hardlink)
        {
            std::vector<std::wstring> target;
            if (!SafeParts(e.link, target, nullptr) || target.empty())
            {
                ++skippedLinks;
                m_skip = true;
                return {};
            }
            e.link = JoinParts(target, L'/');
        }
        if (e.type == EntryType::File || e.type == EntryType::Hardlink)
            ++files;
        else if (e.type == EntryType::Directory)
            ++folders;
        return m_inner.Begin(e);
    }

    Result GuardSink::Data(const void* data, size_t size)
    {
        if (m_skip)
            return {};
        m_received += size;
        if (m_declared >= 0 && m_received > static_cast<uint64_t>(m_declared))
            return Fail(Status::Corrupt, L"an entry is longer than its header says");
        if (auto r = Charge(size); !r.ok())
            return r;
        return m_inner.Data(data, size);
    }

    Result GuardSink::End()
    {
        if (m_skip)
        {
            m_skip = false;
            return {};
        }
        if (m_declared >= 0 && m_received != static_cast<uint64_t>(m_declared))
            return Fail(Status::Corrupt, L"an entry is shorter than its header says (truncated archive)");
        return m_inner.End();
    }

    // ---- ExtractSink ----------------------------------------------------------------------------

    ExtractSink::ExtractSink(std::wstring root, std::function<Result(uint64_t)> charge) : m_root(std::move(root)), m_charge(std::move(charge)) {}

    Result ExtractSink::MakeFolders(const std::vector<std::wstring>& parts, size_t count)
    {
        std::wstring path = m_root;
        for (size_t i = 0; i < count; ++i)
        {
            path = In(path, parts[i]);
            switch (platform::MakeFolder(path))
            {
            case platform::Folder::Made: break;
            case platform::Folder::Failed: return WriteError(parts[i]);
            case platform::Folder::NotAFolder: return Fail(Status::Corrupt, std::format(L"it has a file and a folder both called \"{}\"", parts[i]));
            }
        }
        return {};
    }

    Result ExtractSink::Begin(const Entry& e)
    {
        const auto parts = Split(e.name);
        if (parts.empty())
            return {};
        const std::wstring wanted = In(m_root, std::filesystem::path(JoinParts(parts, L'/')).make_preferred().wstring());
        if (e.type == EntryType::Directory)
        {
            if (auto r = MakeFolders(parts, parts.size()); !r.ok())
                return r;
            if (e.mtime || e.atime)
                m_folders.push_back({ wanted, { e.mtime, e.atime } });
            return {};
        }
        if (e.type != EntryType::File && e.type != EntryType::Hardlink)
            return {};
        if (auto r = MakeFolders(parts, parts.size() - 1); !r.ok())
            return r;

        std::wstring source;
        if (e.type == EntryType::Hardlink)
        {
            const auto it = m_written.find(KeyOf(e.link));
            if (it == m_written.end())
                return {};   // points at nothing we extracted: skipped
            source = it->second;
        }
        // Create new only; a name taken (by a file that differs only in case) gets a number.
        for (int n = 1; n < 1000; ++n)
        {
            const std::wstring path = n == 1 ? wanted : Numbered(wanted, n);
            if (platform::Look(path))
                continue;
            if (e.type == EntryType::Hardlink)
            {
                // Copied, not linked: a hard link would tie the output to another file's future edits.
                if (const auto info = platform::Look(source); info && m_charge)
                    if (auto r = m_charge(info->size); !r.ok())
                        return r;
                if (!platform::CopyNew(source, path))
                    return WriteError(parts.back());
                m_written[KeyOf(e.name)] = path;
                return {};
            }
            m_file = platform::MakeFile(path, e.runnable);
            if (!m_file)
            {
                if (platform::NameTaken())
                    continue;
                return WriteError(parts.back());
            }
            m_written[KeyOf(e.name)] = path;
            m_mtime = e.mtime;
            m_atime = e.atime;
            return {};
        }
        return Fail(Status::Corrupt, std::format(L"too many entries called \"{}\"", parts.back()));
    }

    Result ExtractSink::Data(const void* bytes, size_t size)
    {
        if (!m_file)
            return {};
        return m_file.Write(bytes, size) ? Result{} : WriteError(L"a file");
    }

    Result ExtractSink::End()
    {
        if (m_file)
        {
            m_file.SetTimes(m_mtime, m_atime);
            if (!m_file.Close())
                return WriteError(L"a file");
        }
        return {};
    }

    void ExtractSink::Finish()
    {
        for (auto it = m_folders.rbegin(); it != m_folders.rend(); ++it)
            platform::SetItemTimes(it->first, it->second.first, it->second.second);
    }

    bool ExtractSink::FlattenSingleFolder()
    {
        const auto top = platform::List(m_root);
        if (top.size() != 1 || !top.front().folder)
            return false;
        const auto only = In(m_root, top.front().name);
        // Move it aside first: it may contain an entry with its own name ("Photos/Photos").
        thread_local std::mt19937 rng{ std::random_device{}() };
        const auto aside = In(m_root, std::format(L"~{:08x}.sdflat", static_cast<unsigned>(rng())));
        if (!platform::Rename(only, aside))
            return false;
        bool ok = true;
        for (const auto& item : platform::List(aside))
            ok &= platform::Rename(In(aside, item.name), In(m_root, item.name));
        if (ok)
            platform::RemoveFolder(aside);
        else   // put back what is left under its real name rather than leave a "~....sdflat" folder
            platform::Rename(aside, only);
        return ok;
    }

    // ---- FileSink -------------------------------------------------------------------------------

    Result FileSink::Begin(const Entry& e)
    {
        if (e.type != EntryType::File || m_done)
            return {};
        m_file = platform::Rewrite(m_path);
        if (!m_file)
            return WriteError(L"the output");
        m_mtime = e.mtime;
        m_atime = e.atime;
        return {};
    }

    Result FileSink::Data(const void* bytes, size_t size)
    {
        if (!m_file)
            return {};
        return m_file.Write(bytes, size) ? Result{} : WriteError(L"the output");
    }

    Result FileSink::End()
    {
        if (m_file)
        {
            m_file.SetTimes(m_mtime, m_atime);
            m_done = true;
            if (!m_file.Close())
                return WriteError(L"the output");
        }
        return {};
    }

    // ---- WriteSink ------------------------------------------------------------------------------

    WriteSink::WriteSink(ArchiveWriter& writer, WriteFormat format, std::wstring spoolFolder)
        : m_writer(writer), m_format(format), m_spoolFolder(std::move(spoolFolder))
    {
    }

    Result WriteSink::Begin(const Entry& e)
    {
        m_entry = e;
        m_skip = false;
        m_spooled = 0;
        // Only tar can store a hard link; ZIP and 7z have no such entry.
        if (e.type == EntryType::Hardlink && m_format != WriteFormat::TarGz)
        {
            m_skip = true;
            return {};
        }
        if (e.type != EntryType::File || e.size >= 0)
            return m_writer.Add(e);
        // Unknown size: spool.
        m_spool = platform::TemporaryIn(m_spoolFolder);
        return m_spool ? Result{} : WriteError(L"a temporary file");
    }

    Result WriteSink::Data(const void* bytes, size_t size)
    {
        if (m_skip)
            return {};
        if (m_spool)
        {
            m_spooled += size;
            return m_spool.Write(bytes, size) ? Result{} : WriteError(L"a temporary file");
        }
        return m_writer.Write(bytes, size);
    }

    Result WriteSink::End()
    {
        if (m_skip || !m_spool)
            return {};
        m_entry.size = static_cast<int64_t>(m_spooled);
        if (auto r = m_writer.Add(m_entry); !r.ok())
            return r;
        int64_t start = 0;
        if (!m_spool.Seek(0, SEEK_SET, start))
            return WriteError(L"a temporary file");
        std::vector<char> buffer(1 << 20);
        for (uint64_t left = m_spooled; left > 0;)
        {
            size_t read = 0;
            if (!m_spool.Read(buffer.data(), static_cast<size_t>(std::min<uint64_t>(left, buffer.size())), read) || read == 0)
                return WriteError(L"a temporary file");
            if (auto r = m_writer.Write(buffer.data(), read); !r.ok())
                return r;
            left -= read;
        }
        m_spool.Close();
        return {};
    }
}
