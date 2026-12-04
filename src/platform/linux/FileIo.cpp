// The Linux version of src/FileIo.cpp. Failures say what Windows' do, with the same Win32 error numbers
// ("cannot write taken.txt (error 80)"), and leave errno set.
#include "FileIo.h"
#include "PathUtil.h"
#include "Utf.h"
#include "platform/WinTypes.h"
#include "platform/linux/Errno.h"
#include "platform/linux/OpenFile.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <format>
#include <sys/stat.h>
#include <unistd.h>

namespace sd
{
    namespace
    {
        constexpr size_t kChunk = 1u << 24;

        // Closes the file however the function ends.
        struct Fd
        {
            int fd;
            ~Fd()
            {
                if (fd >= 0)
                    close(fd);
            }
            // Closes it now and says whether that worked: a network filesystem (NFS, SMB) may only report
            // a full disk or quota when the file is closed.
            bool Close()
            {
                const int r = close(fd);
                fd = -1;
                return r == 0 || errno == EINTR;   // after EINTR the file is closed all the same
            }
        };

        // The Win32 code for errno `e` (Errno.h), or `e` itself when Windows has none.
        unsigned long Code(int e)
        {
            const auto code = platform::Win32CodeOfErrno(e);
            return code ? code : static_cast<unsigned long>(e);
        }

        bool Fail(std::wstring* error, std::wstring text, int e)
        {
            if (error)
                *error = std::move(text);
            errno = e;
            return false;
        }

        template <class Bytes>
        bool Read(const std::wstring& path, Bytes& bytes, std::wstring* error, uint64_t maxBytes)
        {
            const Fd file{ platform::OpenRegularFile(Narrow(path), O_RDONLY) };
            if (file.fd < 0)
            {
                const int e = errno;
                return Fail(error, std::format(L"cannot open {} (error {})", path, Code(e)), e);
            }
            posix_fadvise(file.fd, 0, 0, POSIX_FADV_SEQUENTIAL);
            struct stat st{};
            if (fstat(file.fd, &st) != 0)
            {
                const int e = errno;
                return Fail(error, std::format(L"cannot read {} (error {})", path, Code(e)), e);
            }
            if (static_cast<uint64_t>(st.st_size) > maxBytes)
            {
                const auto cap = maxBytes % (1ull << 30) == 0 ? std::format(L"{} GB", maxBytes >> 30) : std::format(L"{} MB", maxBytes >> 20);
                return Fail(error, std::format(L"file is too large (over {})", cap), EFBIG);
            }
            bytes.resize(static_cast<size_t>(st.st_size));
            size_t done = 0;
            while (done < bytes.size())
            {
                const ssize_t n = read(file.fd, bytes.data() + done, std::min(bytes.size() - done, kChunk));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    return Fail(error, std::format(L"cannot read {}", path), n == 0 ? EIO : errno);   // shorter than its size: it changed
                done += static_cast<size_t>(n);
            }
            return true;
        }

        bool Write(const std::wstring& path, const void* data, size_t size, WriteMode mode, std::wstring* error)
        {
            // Existing never creates (a staging file is already there: StagedOutput reserved it), New
            // never replaces, Any does either.
            const int flags = O_WRONLY | (mode == WriteMode::Existing ? O_TRUNC : mode == WriteMode::New ? O_CREAT | O_EXCL : O_CREAT);
            Fd file{ platform::OpenRegularFile(Narrow(path), flags) };
            if (file.fd < 0)
            {
                const int e = errno;
                // A taken name reads as Windows' CREATE_NEW reports it.
                const auto code = mode == WriteMode::New && e == EEXIST ? ERROR_FILE_EXISTS : Code(e);
                return Fail(error,
                            mode == WriteMode::New ? std::format(L"cannot write {} (error {})", FileName(path), code)
                                                   : std::format(L"cannot write the output (error {})", code),
                            e);
            }
            const auto* bytes = static_cast<const char*>(data);
            size_t done = 0;
            while (done < size)
            {
                const ssize_t n = write(file.fd, bytes + done, std::min(size - done, kChunk));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                {
                    const int e = n == 0 ? EIO : errno;
                    return Fail(error, std::format(L"cannot write the output (error {})", Code(e)), e);
                }
                done += static_cast<size_t>(n);
            }
            // Any keeps an old file's length: cut what is past the new end, then put it on disk.
            if (mode == WriteMode::Any && (ftruncate(file.fd, static_cast<off_t>(size)) != 0 || fsync(file.fd) != 0))
            {
                const int e = errno;
                return Fail(error, std::format(L"cannot write the output (error {})", Code(e)), e);
            }
            if (!file.Close())
            {
                const int e = errno;
                return Fail(error, std::format(L"cannot write the output (error {})", Code(e)), e);
            }
            return true;
        }
    }

    bool ReadFileBytes(const std::wstring& path, std::string& bytes, std::wstring* error, uint64_t maxBytes)
    {
        return Read(path, bytes, error, maxBytes);
    }

    bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& bytes, std::wstring* error, uint64_t maxBytes)
    {
        return Read(path, bytes, error, maxBytes);
    }

    bool WriteFileBytes(const std::wstring& path, std::string_view bytes, WriteMode mode, std::wstring* error)
    {
        return Write(path, bytes.data(), bytes.size(), mode, error);
    }

    bool WriteFileBytes(const std::wstring& path, std::span<const uint8_t> bytes, WriteMode mode, std::wstring* error)
    {
        return Write(path, bytes.data(), bytes.size(), mode, error);
    }
}
