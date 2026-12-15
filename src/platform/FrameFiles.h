#pragma once
#include "Action.h"
#include "formats/Pixels.h"
#include "platform/WinTypes.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <string>

// What formats/Frames.cpp needs from the platform to read files of many pictures (animated GIFs,
// multi-page TIFFs) and to write what converting them makes. Windows' bodies are the WIC calls that
// were in Frames.cpp (platform/win); Linux reads with giflib and libtiff and writes with the Linux image
// pipeline's encoders (platform/linux). What a GIF's frames look like once drawn in turn is Frames.cpp's.
namespace sd::platform
{
    // The file: a GIF, with the size of its logical screen (0 when it doesn't say), or a TIFF.
    struct StoredFrames
    {
        bool gif = false;
        uint32_t screenWidth = 0, screenHeight = 0;
        uint32_t count = 0;   // frames or pages
    };

    // One frame or page as the file stores it: its pixels (a GIF frame's transparent colour fully
    // see-through), and for a GIF where it goes on the screen, what becomes of it before the next
    // (`disposal`: 2 cleared, 3 put back as it was, anything else left) and its delay in hundredths
    // of a second.
    struct StoredFrame
    {
        formats::Image picture;
        uint32_t left = 0, top = 0;
        uint32_t disposal = 0;
        uint32_t delay = 0;
    };

    // How many frames (GIF) or pages (TIFF) the file has; 0 when it can't be read.
    uint32_t CountStoredFrames(const std::wstring& path);

    // Reads the frames or pages in order and hands each to `each` (false stops, as S_OK). Fails with
    // the file's error, or HRESULT_FROM_WIN32(ERROR_CANCELLED) when `stop` comes between two.
    using StoredFrameFn = std::function<bool(const StoredFrames& file, const StoredFrame& frame, uint32_t index)>;
    HRESULT ReadStoredFrames(const std::wstring& path, std::stop_token stop, const StoredFrameFn& each, std::wstring& error);

    // `bytes` as the whole of the file at `path`: a conversion's own staging file, replaced. `why`, when
    // it fails, may say what failed (empty: the HRESULT says it all).
    HRESULT WriteWholeFile(const std::wstring& path, std::span<const uint8_t> bytes, std::wstring& why);

    // What writes one conversion's pictures, made once for it (on Windows, one WIC factory for them all).
    class FramePictureWriter
    {
    public:
        FramePictureWriter();
        ~FramePictureWriter();
        FramePictureWriter(const FramePictureWriter&) = delete;
        FramePictureWriter& operator=(const FramePictureWriter&) = delete;

        // Why no picture can be written (Windows: no WIC), or empty when they can.
        std::wstring Missing() const;

        // `picture` in `format` (at `quality` for the lossy ones) as a new file at `path`, never
        // replacing one. `why`, when it fails, says what failed.
        HRESULT WriteNew(const formats::Image& picture, const ImageFormatInfo& format, int quality, const std::wstring& path, std::wstring& why);

    private:
        friend class TiffPagesWriter;
        struct State;
        std::unique_ptr<State> m;
    };

    // One multi-page TIFF, a page at a time, into a staging file. It may hold the file open for as long
    // as it lives: it must be gone before the staging file is renamed or deleted (StagedOutput's Commit
    // and Fail). `why`, when a call fails, may say what failed (empty: the HRESULT says it all).
    class TiffPagesWriter
    {
    public:
        explicit TiffPagesWriter(FramePictureWriter& pictures);
        ~TiffPagesWriter();
        TiffPagesWriter(const TiffPagesWriter&) = delete;
        TiffPagesWriter& operator=(const TiffPagesWriter&) = delete;

        HRESULT Open(const std::wstring& path, std::wstring& why);   // replaces the file's contents
        HRESULT Add(const formats::Image& page, std::wstring& why);
        HRESULT Finish(std::wstring& why);

    private:
        struct State;
        std::unique_ptr<State> m;
    };
}
