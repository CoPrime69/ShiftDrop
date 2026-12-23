#pragma once
// Pictures of how the app's own windows look, recorded once and compared byte for byte ever after:
// the wheel (WinWheelDrawingTests.cpp), the top panel (WinPanelDrawingTests.cpp), the Float shelf
// (WinShelfDrawingTests.cpp), the picture editor (WinEditorDrawingTests.cpp), the photo tools'
// results (WinPhotoDrawingTests.cpp) and the windows' controls (WinKitDrawingTests.cpp).
//
// They hold the canvas's own bytes (premultiplied BGRA, kept as they are in a PNG), drawn by
// Direct2D's software rasterizer, so they don't depend on a graphics card. They do depend on Windows'
// fonts and its Direct2D: they are of CI's windows-2022, and on another PC the comparison is skipped,
// but never on CI (docs/BUILDING.md).
//
// SHIFTDROP_RECORD_PICTURES: a folder to write the pictures to instead of comparing them, for a change
// of look that is meant, or when CI's Windows changed.
// SHIFTDROP_DIFFERENT_PICTURES: a folder that gets each picture that came out different.
#include "TestUtil.h"
#include "Utf.h"
#include "Wic.h"

#include <windows.h>
#include <d2d1.h>
#include <wil/result_macros.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace sd::test
{
    struct Picture
    {
        UINT w = 0, h = 0;
        std::vector<BYTE> px;
    };

    // What `draw` draws on a transparent target of `size` pixels, made as Canvas::Begin makes its own but
    // always with the software rasterizer, on a WIC bitmap.
    inline HRESULT DrawPicture(ID2D1Factory* d2d, SIZE size, Picture& out, const std::function<void(ID2D1RenderTarget*)>& draw)
    {
        auto factory = wic::Factory();
        RETURN_HR_IF_NULL(E_FAIL, factory);
        out.w = static_cast<UINT>(size.cx);
        out.h = static_cast<UINT>(size.cy);
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        RETURN_IF_FAILED(factory->CreateBitmap(out.w, out.h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap));
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
        RETURN_IF_FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target));
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw();
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->Clear(D2D1::ColorF(0, 0.f));
        draw(target.Get());
        RETURN_IF_FAILED(target->EndDraw());
        out.px.resize(static_cast<size_t>(out.w) * out.h * 4);
        return bitmap->CopyPixels(nullptr, out.w * 4, static_cast<UINT>(out.px.size()), out.px.data());
    }

    inline HRESULT SavePicture(const Picture& picture, const std::wstring& path)
    {
        auto factory = wic::Factory();
        RETURN_HR_IF_NULL(E_FAIL, factory);
        Microsoft::WRL::ComPtr<IWICStream> stream;
        Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
        RETURN_IF_FAILED(factory->CreateStream(&stream));
        RETURN_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
        RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        RETURN_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
        RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
        RETURN_IF_FAILED(frame->Initialize(nullptr));
        RETURN_IF_FAILED(frame->SetSize(picture.w, picture.h));
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;   // the bytes as they are, not converted
        RETURN_IF_FAILED(frame->SetPixelFormat(&format));
        RETURN_HR_IF(E_FAIL, format != GUID_WICPixelFormat32bppBGRA);
        RETURN_IF_FAILED(frame->WritePixels(picture.h, picture.w * 4, static_cast<UINT>(picture.px.size()), const_cast<BYTE*>(picture.px.data())));
        RETURN_IF_FAILED(frame->Commit());
        return encoder->Commit();
    }

    inline std::wstring Variable(const wchar_t* name)
    {
        wchar_t value[MAX_PATH]{};
        return GetEnvironmentVariableW(name, value, MAX_PATH) ? std::wstring(value) : std::wstring();
    }

    inline constexpr char kOtherPc[] = "the recorded pictures are of Windows Server 2022, whose fonts differ from this PC's";

    // Can this machine's pictures be compared (or recorded)? On CI always; elsewhere on Windows Server
    // 2022, what the pictures are of: its build, whose Direct2D and fonts drew them.
    inline bool RecordedHere()
    {
        if (!Variable(L"SHIFTDROP_RECORD_PICTURES").empty() || !Variable(L"CI").empty())
            return true;
        wchar_t build[16]{};
        DWORD size = sizeof(build);
        return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &size) ==
                   ERROR_SUCCESS &&
               std::wstring_view(build) == L"20348";
    }

    // Draws one state and compares it with tests/platform/win/pictures/<set>/<name>.png, or records it.
    inline void CheckPicture(const std::wstring& set, const std::wstring& name, const std::function<HRESULT(Picture&)>& draw)
    {
        SCOPED_TRACE(Narrow(set + L"/" + name));
        Picture now;
        const HRESULT hr = draw(now);
        ASSERT_TRUE(SUCCEEDED(hr)) << std::hex << hr;
        const auto in = [&](const std::wstring& folder) {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(folder) / set, ec);
            return (std::filesystem::path(folder) / set / (name + L".png")).wstring();
        };
        if (const auto record = Variable(L"SHIFTDROP_RECORD_PICTURES"); !record.empty())
        {
            ASSERT_TRUE(SUCCEEDED(SavePicture(now, in(record))));
            return;
        }
        formats::Image then;
        ASSERT_TRUE(ReadPixels((std::filesystem::path(SHIFTDROP_PICTURES) / set / (name + L".png")).wstring(), then)) << "no recorded picture";
        ASSERT_EQ(then.width, now.w);
        ASSERT_EQ(then.height, now.h);
        size_t changed = 0;
        int most = 0;
        for (size_t i = 0; i < now.px.size(); i += 4)
        {
            int d = 0;
            for (size_t c = 0; c < 4; ++c)
                d = std::max(d, std::abs(int(now.px[i + c]) - int(then.bgra[i + c])));
            changed += d != 0;
            most = std::max(most, d);
        }
        EXPECT_EQ(changed, 0u) << "pixels differ, by at most " << most;
        if (const auto different = Variable(L"SHIFTDROP_DIFFERENT_PICTURES"); changed && !different.empty())
        {
            EXPECT_TRUE(SUCCEEDED(SavePicture(now, in(different))));
        }
    }
}
