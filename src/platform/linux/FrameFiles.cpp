// Linux's side of FrameFiles.h. A file's frames are read with giflib and libtiff (Gif.cpp, Tiff.cpp),
// from the whole file in memory; which one is told by its first bytes, as WIC tells. Pictures are
// written with the Linux image pipeline's encoders (EncodePicture.h) and FileIo, a multi-page TIFF
// with libtiff in memory, then into its staging file.
#include "platform/FrameFiles.h"
#include "ErrorText.h"
#include "FileIo.h"
#include "platform/Errors.h"
#include "platform/linux/EncodePicture.h"
#include "platform/linux/ImageCodecs.h"

#include <cstring>
#include <format>

namespace sd::platform
{
    namespace
    {
        enum class Kind
        {
            Other,
            Gif,
            Tiff,
        };

        Kind KindOf(std::span<const uint8_t> bytes)
        {
            const auto starts = [&](const char* magic, size_t n) { return bytes.size() >= n && std::memcmp(bytes.data(), magic, n) == 0; };
            if (starts("GIF87a", 6) || starts("GIF89a", 6))
                return Kind::Gif;
            // Classic TIFF and BigTIFF, either byte order.
            if (starts("II*\0", 4) || starts("MM\0*", 4) || starts("II+\0", 4) || starts("MM\0+", 4))
                return Kind::Tiff;
            return Kind::Other;
        }

        // The code of the read or write that just failed.
        HRESULT LastFailure()
        {
            const HRESULT hr = LastErrorCode();
            return FAILED(hr) ? hr : E_FAIL;
        }

        // The whole file at `path` (a staging file, replaced) as `bytes`.
        HRESULT WriteStaging(const std::wstring& path, std::span<const uint8_t> bytes, std::wstring& why)
        {
            if (!WriteFileBytes(path, bytes, WriteMode::Existing, &why))
                return LastFailure();
            return S_OK;
        }
    }

    uint32_t CountStoredFrames(const std::wstring& path)
    {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(path, bytes))
            return 0;
        switch (KindOf(bytes))
        {
        case Kind::Gif: return formats::CountGifFrames(bytes);
        case Kind::Tiff: return formats::CountTiffPages(bytes);
        default: return 0;
        }
    }

    HRESULT ReadStoredFrames(const std::wstring& path, std::stop_token stop, const StoredFrameFn& each, std::wstring& error)
    {
        std::vector<uint8_t> bytes;
        if (std::wstring why; !ReadFileBytes(path, bytes, &why))
        {
            const HRESULT hr = LastFailure();
            error = std::format(L"decode: {}", why);
            return hr;
        }
        const Kind kind = KindOf(bytes);
        if (kind == Kind::Other)
        {
            error = L"decode: not a GIF or a TIFF file";
            return formats::kBadImage;
        }

        StoredFrames file;
        file.gif = kind == Kind::Gif;
        file.count = file.gif ? formats::CountGifFrames(bytes) : formats::CountTiffPages(bytes);
        if (file.count == 0)
        {
            error = L"decode: no picture in the file can be read";
            return formats::kBadImage;
        }
        bool cancelled = false, tooBig = false;
        uint32_t delivered = 0;
        std::wstring why;
        HRESULT hr = S_OK;
        if (file.gif)
            hr = formats::ReadGifFrames(
                bytes,
                [&](const formats::GifScreen& screen, formats::GifFrame& frame, uint32_t index) {
                    if (stop.stop_requested())
                        return !(cancelled = true);
                    // The first frame settles the canvas Frames.cpp draws on: refused before memory is
                    // set aside when the file claims one no picture of its size has.
                    if (index == 0 && !formats::GifCanvasFits(screen, frame, bytes.size()))
                        return !(tooBig = true);
                    file.screenWidth = screen.width;
                    file.screenHeight = screen.height;
                    StoredFrame stored;
                    stored.picture = std::move(frame.picture);
                    stored.left = frame.left;
                    stored.top = frame.top;
                    stored.disposal = static_cast<uint32_t>(frame.disposal);
                    stored.delay = static_cast<uint32_t>(frame.delay);
                    ++delivered;
                    // Nothing is read past the last whole frame: the file may be cut short there.
                    return each(file, stored, index) && index + 1 < file.count;
                },
                why);
        else
            hr = formats::ReadTiffPages(
                bytes,
                [&](formats::Decoded& page, uint32_t index, uint32_t) {
                    if (stop.stop_requested())
                        return !(cancelled = true);
                    // As stored, orientation tag and all, as WIC gives a TIFF's pages.
                    StoredFrame stored;
                    stored.picture = std::move(page.image);
                    ++delivered;
                    return each(file, stored, index);
                },
                why);
        if (cancelled || (FAILED(hr) && stop.stop_requested()))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (tooBig)
        {
            error = L"decode: GIF: unsupported size";
            return formats::kBadImage;
        }
        if (FAILED(hr))
        {
            error = std::format(L"frame {}: {}", delivered + 1, why.empty() ? HResultText(hr) : why);
            return hr;
        }
        return S_OK;
    }

    HRESULT WriteWholeFile(const std::wstring& path, std::span<const uint8_t> bytes, std::wstring& why)
    {
        return WriteStaging(path, bytes, why);
    }

    struct FramePictureWriter::State
    {
    };

    FramePictureWriter::FramePictureWriter() : m(std::make_unique<State>()) {}
    FramePictureWriter::~FramePictureWriter() = default;

    std::wstring FramePictureWriter::Missing() const
    {
        return {};
    }

    HRESULT FramePictureWriter::WriteNew(const formats::Image& frame, const ImageFormatInfo& format, int quality, const std::wstring& path,
                                         std::wstring& why)
    {
        std::vector<uint8_t> bytes;
        if (const HRESULT hr = EncodePicture(frame, format, quality, bytes, why); FAILED(hr))
            return hr;
        // A new file in the conversion's own new staging folder: never replaces anything.
        if (!WriteFileBytes(path, bytes, WriteMode::New, &why))
            return LastFailure();
        return S_OK;
    }

    struct TiffPagesWriter::State
    {
        std::wstring path;
        formats::TiffPagesEncoder pages;
    };

    TiffPagesWriter::TiffPagesWriter(FramePictureWriter&) : m(std::make_unique<State>()) {}
    TiffPagesWriter::~TiffPagesWriter() = default;

    HRESULT TiffPagesWriter::Open(const std::wstring& path, std::wstring&)
    {
        m->path = path;
        return S_OK;
    }

    HRESULT TiffPagesWriter::Add(const formats::Image& page, std::wstring& why)
    {
        return m->pages.Add(page, why);
    }

    HRESULT TiffPagesWriter::Finish(std::wstring& why)
    {
        std::vector<uint8_t> bytes;
        if (const HRESULT hr = m->pages.Finish(bytes, why); FAILED(hr))
            return hr;
        return WriteStaging(m->path, bytes, why);
    }
}
