#pragma once
// The test helpers that need the platform, Linux's side: pictures written and read through the Linux
// image pipeline's codecs (src/platform/linux/ImageCodecs.h), where Windows uses WIC
// (tests/platform/win/PlatformTestUtil.h), and the UI thread's loop for questions (Ask.h). The sandbox
// worker isn't on Linux yet. Only TestUtil.h includes this, at its end, after the helpers these use
// (TempDir, ReadAll).
#include "FileIo.h"
#include "formats/Pixels.h"
#include "platform/linux/ImageCodecs.h"

#include <gtest/gtest.h>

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

    // A w x h PNG (WritePng's gradient) as bytes; the file it was written to is deleted.
    inline std::string PngBytes(const TempDir& dir, UINT w = 64, UINT h = 48)
    {
        const auto path = dir / L"made.png";
        EXPECT_TRUE(SUCCEEDED(WritePng(path, w, h)));
        auto bytes = ReadAll(path);
        std::filesystem::remove(std::filesystem::path(path));
        return bytes;
    }
}
