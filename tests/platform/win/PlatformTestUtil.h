#pragma once
// The test helpers that need Windows: pictures written and read through WIC, the sandbox worker, and
// the UI thread's message loop for questions (Ask.h).
// Only TestUtil.h includes this, at its end, after the helpers these use (TempDir, ReadAll). Another
// platform has its own PlatformTestUtil.h.
#include "Wic.h"
#include "formats/Avif.h"
#include "formats/Pixels.h"
#include "pdf/Bitmap.h"
#include "sandbox/Sandbox.h"

#include <windows.h>
#include <wincodec.h>
#include <wil/resource.h>
#include <wil/result_macros.h>
#include <wrl/client.h>

#include <gtest/gtest.h>
#include <webp/decode.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>

namespace sd::test
{
    // A window a test's own question window can hand Ask (Presenter's `shown`): a message-only window of
    // the test's, never shown and never in front, so placing it touches no real window. Made once,
    // on the first caller's thread.
    inline HWND TestQuestionWindow()
    {
        static const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        return window;
    }

    // Runs the UI thread's message loop until `done` (or `ms` pass): what the app's UI thread does while
    // a worker waits on it (Ask.h).
    inline void PumpUiUntil(const std::atomic<bool>& done, int ms = 15000)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!done && std::chrono::steady_clock::now() < until)
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        }
    }

    // Writes a width x height 32bpp PNG with a gradient and a transparent left half. `noise` adds
    // per-pixel noise (opaque), so lossy encodes come out large, like a real photo.
    inline HRESULT WritePng(const std::wstring& path, UINT width, UINT height, bool noise = false)
    {
        using Microsoft::WRL::ComPtr;
        const auto factory = wic::Factory();
        HRESULT hr = factory ? S_OK : REGDB_E_CLASSNOTREG;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
        if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
        if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
        if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
        std::string pixels(static_cast<size_t>(width) * height * 4, '\0');
        for (UINT y = 0; y < height; ++y)
            for (UINT x = 0; x < width; ++x)
            {
                auto* p = reinterpret_cast<BYTE*>(&pixels[(static_cast<size_t>(y) * width + x) * 4]);
                p[0] = static_cast<BYTE>(x * 255 / width);
                p[1] = static_cast<BYTE>(y * 255 / height);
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
                    p[0] = static_cast<BYTE>(p[0] / 2 + (n >> 24) / 2);
                    p[1] = static_cast<BYTE>(p[1] / 2 + ((n >> 16) & 0xFF) / 2);
                    p[2] = static_cast<BYTE>((n >> 8) & 0xFF);
                    p[3] = 255;
                }
            }
        if (SUCCEEDED(hr)) hr = frame->WritePixels(height, width * 4, static_cast<UINT>(pixels.size()), reinterpret_cast<BYTE*>(pixels.data()));
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
        return hr;
    }

    // Size of an image: WebP through libwebp and AVIF through libavif (not every Windows has their
    // WIC decoders), the rest as WIC decodes it.
    inline bool ImageSize(const std::wstring& path, UINT& width, UINT& height)
    {
        using Microsoft::WRL::ComPtr;
        if (std::filesystem::path(path).extension() == L".avif")
        {
            const auto bytes = ReadAll(path);
            uint32_t w = 0, h = 0;
            if (!formats::ReadAvifSize(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), w, h))
                return false;
            width = w;
            height = h;
            return true;
        }
        if (std::filesystem::path(path).extension() == L".webp")
        {
            const auto bytes = ReadAll(path);
            int w = 0, h = 0;
            if (!WebPGetInfo(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &w, &h))
                return false;
            width = static_cast<UINT>(w);
            height = static_cast<UINT>(h);
            return true;
        }
        const auto factory = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        return factory &&
               SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&width, &height));
    }

    // Archives are read by the sandboxed worker; in the tests the worker is this exe (TestMain.cpp
    // hands "--sd-worker" runs to sandbox::WorkerMain).
    inline void UseTestWorker()
    {
        sandbox::SetWorkerPath(ThisExe());
    }

    // A TIFF with a page per picture, as a scanner writes one (Frames' tests), through WIC.
    inline HRESULT WriteTiffPages(const std::wstring& path, const std::vector<formats::Image>& pages)
    {
        auto factory = wic::Factory();
        Microsoft::WRL::ComPtr<IWICStream> stream;
        Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        RETURN_IF_FAILED(factory->CreateStream(&stream));
        RETURN_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
        RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatTiff, nullptr, &encoder));
        RETURN_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
        for (const auto& page : pages)
        {
            Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
            RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
            RETURN_IF_FAILED(frame->Initialize(nullptr));
            RETURN_IF_FAILED(frame->SetSize(page.width, page.height));
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            RETURN_IF_FAILED(frame->SetPixelFormat(&format));
            Microsoft::WRL::ComPtr<IWICBitmapSource> pixels;
            RETURN_IF_FAILED(formats::ToWicBitmap(factory.Get(), page, pixels));
            RETURN_IF_FAILED(frame->WriteSource(pixels.Get(), nullptr));
            RETURN_IF_FAILED(frame->Commit());
        }
        return encoder->Commit();
    }

    // Any picture the app reads, as straight BGRA: WebP through libwebp and AVIF through libavif (as the
    // app reads them, whatever codecs Windows has), the rest as WIC decodes it.
    inline bool ReadPixels(const std::wstring& path, formats::Image& out)
    {
        using Microsoft::WRL::ComPtr;
        const auto extension = std::filesystem::path(path).extension();
        if (extension == L".webp" || extension == L".avif")
        {
            const auto bytes = ReadAll(path);
            const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
            if (extension == L".avif")
            {
                std::wstring error;
                return SUCCEEDED(formats::DecodeAvif(data, bytes.size(), out, error));
            }
            int w = 0, h = 0;
            uint8_t* pixels = WebPDecodeBGRA(data, bytes.size(), &w, &h);
            if (!pixels)
                return false;
            out.width = static_cast<uint32_t>(w);
            out.height = static_cast<uint32_t>(h);
            out.bgra.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
            WebPFree(pixels);
            return true;
        }
        const auto factory = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        return factory &&
               SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(wic::CopyBgra(factory.Get(), frame.Get(), out.width, out.height, out.bgra));
    }

    // Does the picture at `path` have an alpha channel (a pixel format with transparency)? WebP's own
    // flag, an AVIF with a pixel that isn't opaque, and the rest as WIC reads the format.
    inline bool HasAlpha(const std::wstring& path)
    {
        using Microsoft::WRL::ComPtr;
        const auto extension = std::filesystem::path(path).extension();
        if (extension == L".webp")
        {
            const auto bytes = ReadAll(path);
            WebPBitstreamFeatures features{};
            return WebPGetFeatures(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &features) == VP8_STATUS_OK && features.has_alpha;
        }
        if (extension == L".avif")
        {
            formats::Image image;
            return ReadPixels(path, image) && !image.Opaque();
        }
        const auto factory = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICComponentInfo> info;
        ComPtr<IWICPixelFormatInfo2> format;
        WICPixelFormatGUID guid{};
        BOOL transparency = FALSE;
        return factory &&
               SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetPixelFormat(&guid)) &&
               SUCCEEDED(factory->CreateComponentInfo(guid, &info)) && SUCCEEDED(info.As(&format)) &&
               SUCCEEDED(format->SupportsTransparency(&transparency)) && transparency;
    }

    // Bits per pixel of the picture's format as WIC reads it (24 for 24bppBGR); 0 if it can't be read.
    inline unsigned BitsPerPixel(const std::wstring& path)
    {
        using Microsoft::WRL::ComPtr;
        const auto factory = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICComponentInfo> info;
        ComPtr<IWICPixelFormatInfo> format;
        WICPixelFormatGUID guid{};
        UINT bits = 0;
        return factory &&
                       SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
                       SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetPixelFormat(&guid)) &&
                       SUCCEEDED(factory->CreateComponentInfo(guid, &info)) && SUCCEEDED(info.As(&format)) && SUCCEEDED(format->GetBitsPerPixel(&bits))
                   ? bits
                   : 0;
    }

    // Keeps the file at `path` from being read while it lives: open with no sharing.
    class ReadLock
    {
    public:
        explicit ReadLock(const std::wstring& path)
            : m_file(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr))
        {
        }
        bool Held() const { return static_cast<bool>(m_file); }
        static bool Possible() { return true; }

    private:
        wil::unique_hfile m_file;
    };

    // A w x h PNG (WritePng's gradient) as bytes; the file it was written to is deleted.
    inline std::string PngBytes(const TempDir& dir, UINT w = 64, UINT h = 48)
    {
        const auto path = dir / L"made.png";
        EXPECT_HRESULT_SUCCEEDED(WritePng(path, w, h));
        auto bytes = ReadAll(path);
        DeleteFileW(path.c_str());
        return bytes;
    }

    // The clipboard's text.
    inline std::wstring ReadClipboard()
    {
        std::wstring text;
        if (!OpenClipboard(nullptr))
            return text;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h)))
            {
                text = p;
                GlobalUnlock(h);
            }
        CloseClipboard();
        return text;
    }

    // A white bitmap with black text drawn by GDI, for the real recogniser.
    inline pdf::Bitmap TextBitmap(const wchar_t* text, int width, int height, int fontPx)
    {
        pdf::Bitmap b;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dc || !dib || !bits)
            return b;
        HGDIOBJ oldBitmap = SelectObject(dc, dib);
        RECT r{ 0, 0, width, height };
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        HFONT font = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
        HGDIOBJ oldFont = SelectObject(dc, font);
        SetTextColor(dc, RGB(0, 0, 0));
        SetBkMode(dc, TRANSPARENT);
        TextOutW(dc, fontPx, fontPx, text, static_cast<int>(wcslen(text)));
        GdiFlush();
        b.width = static_cast<uint32_t>(width);
        b.height = static_cast<uint32_t>(height);
        b.bgra.assign(static_cast<const uint8_t*>(bits), static_cast<const uint8_t*>(bits) + static_cast<size_t>(width) * height * 4);
        for (size_t i = 3; i < b.bgra.size(); i += 4)
            b.bgra[i] = 255;
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBitmap);
        DeleteObject(font);
        DeleteObject(dib);
        DeleteDC(dc);
        return b;
    }
}
