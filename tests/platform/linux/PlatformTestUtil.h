#pragma once
// The test helpers that need the platform, Linux's side: pictures written and read through the Linux
// image pipeline's codecs (src/platform/linux/ImageCodecs.h), where Windows uses WIC
// (tests/platform/win/PlatformTestUtil.h), the UI thread's loop for questions (Ask.h), and the archive
// worker. Only TestUtil.h includes this, at its end, after the helpers these use
// (TempDir, ReadAll).
#include "FileIo.h"
#include "PathUtil.h"
#include "Utf.h"
#include "formats/Pixels.h"
#include "pdf/Bitmap.h"
#include "platform/WinTypes.h"
#include "platform/linux/ImageCodecs.h"
#include "sandbox/SandboxSettings.h"

#include <cairo.h>
#include <gtest/gtest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>
#include <webp/decode.h>

#include <glib.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

namespace sd::test
{
    // A window a test's own question window can hand Ask (Presenter's `shown`): on Linux a handle
    // nothing looks into.
    inline HWND TestQuestionWindow()
    {
        static int window = 0;
        return reinterpret_cast<HWND>(&window);
    }

    // Archives are read by the sandboxed worker; in the tests the worker is this program (LinuxTestMain.cpp).
    inline void UseTestWorker()
    {
        sandbox::SetWorkerPath(ThisExe());
    }

    // Turns the UI thread's GLib main context (the default one, which GTK runs) until `done` (or `ms`
    // pass): what the app's UI thread does while a worker waits on it (Ask.h).
    inline void PumpUiUntil(const std::atomic<bool>& done, int ms = 15000)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!done && std::chrono::steady_clock::now() < until)
        {
            while (g_main_context_iteration(nullptr, FALSE))
            {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    // Writes a width x height 32bpp PNG with a gradient and a transparent left half. `noise` adds
    // per-pixel noise (opaque), so lossy encodes come out large, like a real photo. The same pixels
    // as on Windows.
    inline HRESULT WritePng(const std::wstring& path, UINT width, UINT height, bool noise = false)
    {
        formats::Image image;
        image.width = width;
        image.height = height;
        image.bgra.resize(static_cast<size_t>(width) * height * 4);
        for (UINT y = 0; y < height; ++y)
            for (UINT x = 0; x < width; ++x)
            {
                uint8_t* p = &image.bgra[(static_cast<size_t>(y) * width + x) * 4];
                p[0] = static_cast<uint8_t>(x * 255 / width);
                p[1] = static_cast<uint8_t>(y * 255 / height);
                p[2] = 128;
                p[3] = x < width / 2 ? 0 : 255;
                if (noise)
                {
                    UINT n = x * 0x9E3779B9u ^ y * 0x85EBCA6Bu;   // repeatable hash (murmur3 finaliser)
                    n ^= n >> 16;
                    n *= 0x85EBCA6Bu;
                    n ^= n >> 13;
                    n *= 0xC2B2AE35u;
                    n ^= n >> 16;
                    p[0] = static_cast<uint8_t>(p[0] / 2 + (n >> 24) / 2);
                    p[1] = static_cast<uint8_t>(p[1] / 2 + ((n >> 16) & 0xFF) / 2);
                    p[2] = static_cast<uint8_t>((n >> 8) & 0xFF);
                    p[3] = 255;
                }
            }
        std::vector<uint8_t> bytes;
        std::wstring error;
        if (const HRESULT hr = formats::EncodePng(image, 0, 0, bytes, error); FAILED(hr))
            return hr;
        return WriteFileBytes(path, std::span<const uint8_t>(bytes), WriteMode::Any) ? S_OK : E_FAIL;
    }

    // A TIFF with a page per picture, as a scanner writes one (Frames' tests).
    inline HRESULT WriteTiffPages(const std::wstring& path, const std::vector<formats::Image>& pages)
    {
        formats::TiffPagesEncoder encoder;
        std::wstring error;
        for (const auto& page : pages)
            if (const HRESULT hr = encoder.Add(page, error); FAILED(hr))
                return hr;
        std::vector<uint8_t> bytes;
        if (const HRESULT hr = encoder.Finish(bytes, error); FAILED(hr))
            return hr;
        return WriteFileBytes(path, std::span<const uint8_t>(bytes), WriteMode::Any) ? S_OK : E_FAIL;
    }

    // Any file the Linux pipeline reads, as straight BGRA, as it is stored (not turned upright), as
    // WIC gives a frame.
    inline bool ReadPixels(const std::wstring& path, formats::Image& out)
    {
        formats::Decoded decoded;
        std::wstring error;
        if (FAILED(formats::DecodeFile(path, decoded, error)))
            return false;
        out = std::move(decoded.image);
        return true;
    }

    // The size of a picture, as it is stored.
    inline bool ImageSize(const std::wstring& path, UINT& width, UINT& height)
    {
        formats::Image image;
        if (!ReadPixels(path, image))
            return false;
        width = image.width;
        height = image.height;
        return true;
    }

    // Does the picture at `path` have an alpha channel? Read from its header: PNG's colour type,
    // TIFF's extra samples, WebP's alpha flag; an AVIF has one when a pixel isn't opaque, as on
    // Windows. Other kinds are not read here: the test fails.
    inline bool HasAlpha(const std::wstring& path)
    {
        if (std::filesystem::path(path).extension() == L".avif")
        {
            formats::Image image;
            return ReadPixels(path, image) && !image.Opaque();
        }
        const auto bytes = ReadAll(path);
        const auto* b = reinterpret_cast<const uint8_t*>(bytes.data());
        if (bytes.size() > 25 && bytes.compare(1, 3, "PNG") == 0)
            return b[25] == 4 || b[25] == 6;   // grey or RGB, with alpha
        if (bytes.size() > 12 && bytes.compare(0, 4, "RIFF") == 0)
        {
            WebPBitstreamFeatures features{};
            return WebPGetFeatures(b, bytes.size(), &features) == VP8_STATUS_OK && features.has_alpha;
        }
        const bool tiffFile = bytes.size() > 4 && (bytes.compare(0, 4, std::string("II*\0", 4)) == 0 || bytes.compare(0, 4, std::string("MM\0*", 4)) == 0);
        if (TIFF* tiff = tiffFile ? TIFFOpen(Narrow(path).c_str(), "r") : nullptr)
        {
            uint16_t count = 0;
            uint16_t* extra = nullptr;
            const bool alpha = TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &count, &extra) && count > 0;
            TIFFClose(tiff);
            return alpha;
        }
        ADD_FAILURE() << "HasAlpha reads PNG, TIFF, WebP and AVIF, not " << Narrow(path);
        return false;
    }

    // Bits per pixel of a PNG or TIFF, from its header (24 for 8-bit RGB); 0 for anything else.
    inline unsigned BitsPerPixel(const std::wstring& path)
    {
        const auto bytes = ReadAll(path);
        const auto* b = reinterpret_cast<const uint8_t*>(bytes.data());
        if (bytes.size() > 25 && bytes.compare(1, 3, "PNG") == 0)
        {
            const unsigned channels = b[25] == 2 ? 3 : b[25] == 4 ? 2 : b[25] == 6 ? 4 : 1;   // RGB, grey+alpha, RGBA; grey or palette
            return b[24] * channels;
        }
        if (TIFF* tiff = TIFFOpen(Narrow(path).c_str(), "r"))
        {
            uint16_t bits = 0, samples = 0;
            TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
            TIFFClose(tiff);
            return static_cast<unsigned>(bits) * samples;
        }
        return 0;
    }

    // Keeps the file at `path` from being read while it lives: no read permission. Root reads a file
    // whatever its permissions, so there it isn't possible; nor where a capability or the filesystem
    // lets it be read all the same, which Held() says after trying.
    class ReadLock
    {
    public:
        static bool Possible() { return geteuid() != 0; }
        explicit ReadLock(const std::wstring& path) : m_path(Narrow(path))
        {
            struct stat st{};
            if (!Possible() || stat(m_path.c_str(), &st) != 0 || chmod(m_path.c_str(), 0) != 0)
                return;
            m_mode = st.st_mode & 07777;
            if (const int fd = open(m_path.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0)
            {
                close(fd);   // read all the same
                chmod(m_path.c_str(), m_mode);
                return;
            }
            m_held = true;
        }
        ~ReadLock()
        {
            if (m_held)
                chmod(m_path.c_str(), m_mode);
        }
        ReadLock(const ReadLock&) = delete;
        ReadLock& operator=(const ReadLock&) = delete;
        bool Held() const { return m_held; }

    private:
        std::string m_path;
        mode_t m_mode = 0;
        bool m_held = false;
    };

    // A w x h PNG (WritePng's gradient) as bytes; the file it was written to is deleted.
    inline std::string PngBytes(const TempDir& dir, UINT w = 64, UINT h = 48)
    {
        const auto path = dir / L"made.png";
        EXPECT_TRUE(SUCCEEDED(WritePng(path, w, h)));
        auto bytes = ReadAll(path);
        std::filesystem::remove(std::filesystem::path(path));
        return bytes;
    }

    // A JPEG with an EXIF block that says `orientation`, put in right after the start marker.
    inline std::vector<uint8_t> WithOrientation(std::vector<uint8_t> jpeg, uint8_t orientation)
    {
        const std::vector<uint8_t> tiff = { 'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, orientation, 0, 0, 0, 0, 0, 0, 0 };
        std::vector<uint8_t> app1 = { 0xFF, 0xE1, 0, 0, 'E', 'x', 'i', 'f', 0, 0 };
        app1.insert(app1.end(), tiff.begin(), tiff.end());
        const size_t length = app1.size() - 2;
        app1[2] = static_cast<uint8_t>(length >> 8);
        app1[3] = static_cast<uint8_t>(length);
        jpeg.insert(jpeg.begin() + 2, app1.begin(), app1.end());
        return jpeg;
    }

    // googletest has EXPECT_HRESULT_SUCCEEDED and its kin on Windows only: the same checks for the
    // shared tests, with the code in hex when one fails.
    inline ::testing::AssertionResult HResultSucceeded(const char* expression, HRESULT hr)
    {
        if (SUCCEEDED(hr))
            return ::testing::AssertionSuccess();
        return ::testing::AssertionFailure() << "Expected: " << expression << " succeeds.\n  Actual: 0x" << std::hex << static_cast<uint32_t>(hr);
    }
    inline ::testing::AssertionResult HResultFailed(const char* expression, HRESULT hr)
    {
        if (FAILED(hr))
            return ::testing::AssertionSuccess();
        return ::testing::AssertionFailure() << "Expected: " << expression << " fails.\n  Actual: 0x" << std::hex << static_cast<uint32_t>(hr);
    }

    // The text shared code last put on the clipboard. The tests have no display, so it goes here (LinuxTestMain.cpp
    // installs this), with Windows' line ends, as the shared tests read it.
    inline std::string& TestClipboard()
    {
        static std::string text;
        return text;
    }
    inline std::wstring ReadClipboard()
    {
        std::wstring out;
        for (const wchar_t c : Widen(TestClipboard()))
            out += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
        return out;
    }

    // A white bitmap with black text, for the real recogniser.
    inline pdf::Bitmap TextBitmap(const wchar_t* text, int width, int height, int fontPx)
    {
        pdf::Bitmap b;
        b.width = static_cast<uint32_t>(width);
        b.height = static_cast<uint32_t>(height);
        b.bgra.assign(static_cast<size_t>(width) * height * 4, 255);
        cairo_surface_t* surface = cairo_image_surface_create_for_data(b.bgra.data(), CAIRO_FORMAT_RGB24, width, height, width * 4);
        cairo_t* cr = cairo_create(surface);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, fontPx);
        cairo_move_to(cr, fontPx, 2 * fontPx);
        cairo_show_text(cr, Narrow(text).c_str());
        cairo_destroy(cr);
        cairo_surface_finish(surface);
        cairo_surface_destroy(surface);
        for (size_t i = 3; i < b.bgra.size(); i += 4)
            b.bgra[i] = 255;
        return b;
    }
}

#define EXPECT_HRESULT_SUCCEEDED(expression) EXPECT_PRED_FORMAT1(::sd::test::HResultSucceeded, (expression))
#define ASSERT_HRESULT_SUCCEEDED(expression) ASSERT_PRED_FORMAT1(::sd::test::HResultSucceeded, (expression))
#define EXPECT_HRESULT_FAILED(expression) EXPECT_PRED_FORMAT1(::sd::test::HResultFailed, (expression))
#define ASSERT_HRESULT_FAILED(expression) ASSERT_PRED_FORMAT1(::sd::test::HResultFailed, (expression))
