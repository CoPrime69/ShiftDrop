// Windows' side of FrameFiles.h: the WIC calls that were in formats/Frames.cpp, moved unchanged.
// Reading decodes each frame through WIC and reads a GIF frame's place, disposal and delay from its
// metadata; writing is a COM stream for a whole file, WIC's encoders for one picture, and WIC's TIFF
// encoder for the pages of one TIFF.
#include "platform/FrameFiles.h"
#include "ErrorText.h"
#include "ImagePipeline.h"
#include "Wic.h"

#include <shlwapi.h>
#include <wil/resource.h>

#include <format>

using Microsoft::WRL::ComPtr;

namespace sd::platform
{
    namespace
    {
        using formats::Image;

        HRESULT OpenDecoder(IWICImagingFactory* factory, const std::wstring& path, ComPtr<IWICBitmapDecoder>& decoder)
        {
            return factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        }

        // A small unsigned number from a metadata query ("/imgdesc/Left"), or `fallback`.
        uint32_t Number(IWICMetadataQueryReader* reader, const wchar_t* name, uint32_t fallback)
        {
            if (!reader)
                return fallback;
            PROPVARIANT value;
            PropVariantInit(&value);
            if (FAILED(reader->GetMetadataByName(name, &value)))
                return fallback;
            uint32_t n = fallback;
            switch (value.vt)
            {
            case VT_UI1: n = value.bVal; break;
            case VT_UI2: n = value.uiVal; break;
            case VT_UI4: n = value.ulVal; break;
            case VT_BOOL: n = value.boolVal ? 1 : 0; break;
            default: break;
            }
            PropVariantClear(&value);
            return n;
        }

        ComPtr<IWICMetadataQueryReader> Metadata(IWICBitmapDecoder* decoder)
        {
            ComPtr<IWICMetadataQueryReader> reader;
            decoder->GetMetadataQueryReader(&reader);
            return reader;
        }

        ComPtr<IWICMetadataQueryReader> Metadata(IWICBitmapFrameDecode* frame)
        {
            ComPtr<IWICMetadataQueryReader> reader;
            frame->GetMetadataQueryReader(&reader);
            return reader;
        }

        HRESULT WriteBytes(const std::wstring& path, const uint8_t* data, size_t size, DWORD create)
        {
            ComPtr<IStream> stream;
            RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_WRITE | STGM_SHARE_DENY_WRITE | create, FILE_ATTRIBUTE_NORMAL, TRUE,
                                                    nullptr, &stream));
            ULONG written = 0;
            RETURN_IF_FAILED(stream->Write(data, static_cast<ULONG>(size), &written));
            return written == size ? stream->Commit(STGC_DEFAULT) : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }

        // A multi-page TIFF through WIC, one page at a time.
        class TiffPages
        {
        public:
            HRESULT Open(IWICImagingFactory* factory, const std::wstring& path)
            {
                m_factory = factory;
                RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_WRITE | STGM_SHARE_DENY_WRITE | STGM_CREATE, FILE_ATTRIBUTE_NORMAL,
                                                        TRUE, nullptr, &m_stream));
                RETURN_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatTiff, nullptr, &m_encoder));
                return m_encoder->Initialize(m_stream.Get(), WICBitmapEncoderNoCache);
            }

            HRESULT Add(const Image& page)
            {
                ComPtr<IWICBitmapFrameEncode> frame;
                ComPtr<IPropertyBag2> options;
                RETURN_IF_FAILED(m_encoder->CreateNewFrame(&frame, &options));
                RETURN_IF_FAILED(frame->Initialize(options.Get()));
                RETURN_IF_FAILED(frame->SetSize(page.width, page.height));
                WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
                RETURN_IF_FAILED(frame->SetPixelFormat(&format));
                ComPtr<IWICBitmapSource> pixels;
                RETURN_IF_FAILED(formats::ToWicBitmap(m_factory, page, pixels));
                if (format != GUID_WICPixelFormat32bppBGRA)
                {
                    ComPtr<IWICFormatConverter> fit;
                    RETURN_IF_FAILED(m_factory->CreateFormatConverter(&fit));
                    RETURN_IF_FAILED(fit->Initialize(pixels.Get(), format, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut));
                    pixels = fit;
                }
                RETURN_IF_FAILED(frame->WriteSource(pixels.Get(), nullptr));
                return frame->Commit();
            }

            HRESULT Finish()
            {
                RETURN_IF_FAILED(m_encoder->Commit());
                return m_stream->Commit(STGC_DEFAULT);
            }

        private:
            IWICImagingFactory* m_factory = nullptr;
            ComPtr<IStream> m_stream;
            ComPtr<IWICBitmapEncoder> m_encoder;
        };
    }

    uint32_t CountStoredFrames(const std::wstring& path)
    {
        auto factory = wic::Factory();
        ComPtr<IWICBitmapDecoder> decoder;
        UINT count = 0;
        if (!factory || FAILED(OpenDecoder(factory.Get(), path, decoder)) || FAILED(decoder->GetFrameCount(&count)))
            return 0;
        return count;
    }

    HRESULT ReadStoredFrames(const std::wstring& path, std::stop_token stop, const StoredFrameFn& each, std::wstring& error)
    {
        auto factory = wic::Factory();
        if (!factory)
        {
            error = L"WIC unavailable";
            return REGDB_E_CLASSNOTREG;
        }
        ComPtr<IWICBitmapDecoder> decoder;
        UINT count = 0;
        HRESULT hr = OpenDecoder(factory.Get(), path, decoder);
        if (SUCCEEDED(hr))
            hr = decoder->GetFrameCount(&count);
        if (FAILED(hr) || count == 0)
        {
            error = std::format(L"decode: {}", HResultText(FAILED(hr) ? hr : WINCODEC_ERR_BADIMAGE));
            return FAILED(hr) ? hr : WINCODEC_ERR_BADIMAGE;
        }
        GUID container{};
        decoder->GetContainerFormat(&container);
        StoredFrames file;
        file.gif = container == GUID_ContainerFormatGif;
        file.count = count;
        if (file.gif)
        {
            const auto screen = Metadata(decoder.Get());
            file.screenWidth = Number(screen.Get(), L"/logscrdesc/Width", 0);
            file.screenHeight = Number(screen.Get(), L"/logscrdesc/Height", 0);
        }
        for (UINT i = 0; i < count; ++i)
        {
            if (stop.stop_requested())
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            ComPtr<IWICBitmapFrameDecode> frame;
            StoredFrame stored;
            Image& picture = stored.picture;
            hr = decoder->GetFrame(i, &frame);
            if (SUCCEEDED(hr))
                hr = wic::CopyBgra(factory.Get(), frame.Get(), picture.width, picture.height, picture.bgra);
            if (FAILED(hr))
            {
                error = std::format(L"frame {}: {}", i + 1, HResultText(hr));
                return hr;
            }
            if (file.gif)
            {
                const auto meta = Metadata(frame.Get());
                stored.left = Number(meta.Get(), L"/imgdesc/Left", 0);
                stored.top = Number(meta.Get(), L"/imgdesc/Top", 0);
                stored.disposal = Number(meta.Get(), L"/grctlext/Disposal", 0);
                stored.delay = Number(meta.Get(), L"/grctlext/Delay", 0);
            }
            if (!each(file, stored, i))
                return S_OK;
        }
        return S_OK;
    }

    HRESULT WriteWholeFile(const std::wstring& path, std::span<const uint8_t> bytes, std::wstring&)
    {
        return WriteBytes(path, bytes.data(), bytes.size(), STGM_CREATE);
    }

    struct FramePictureWriter::State
    {
        ComPtr<IWICImagingFactory> factory = wic::Factory();
    };

    FramePictureWriter::FramePictureWriter() : m(std::make_unique<State>()) {}
    FramePictureWriter::~FramePictureWriter() = default;

    std::wstring FramePictureWriter::Missing() const
    {
        return m->factory ? std::wstring() : std::wstring(L"WIC unavailable");
    }

    HRESULT FramePictureWriter::WriteNew(const Image& frame, const ImageFormatInfo& format, int quality, const std::wstring& path, std::wstring& why)
    {
        ComPtr<IWICBitmapSource> pixels;
        ComPtr<IStream> file;
        HRESULT h = formats::ToWicBitmap(m->factory.Get(), frame, pixels);
        if (SUCCEEDED(h))   // a new file in our own new staging folder: never replaces anything
            h = SHCreateStreamOnFileEx(path.c_str(), STGM_WRITE | STGM_SHARE_DENY_WRITE | STGM_FAILIFTHERE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr,
                                       &file);
        if (SUCCEEDED(h))
            h = EncodePicture(pixels.Get(), format, quality, file.Get(), why);
        return h;
    }

    struct TiffPagesWriter::State
    {
        IWICImagingFactory* factory = nullptr;
        TiffPages tiff;
    };

    TiffPagesWriter::TiffPagesWriter(FramePictureWriter& pictures) : m(std::make_unique<State>())
    {
        m->factory = pictures.m->factory.Get();
    }
    TiffPagesWriter::~TiffPagesWriter() = default;

    HRESULT TiffPagesWriter::Open(const std::wstring& path, std::wstring&)
    {
        return m->tiff.Open(m->factory, path);
    }

    HRESULT TiffPagesWriter::Add(const Image& page, std::wstring&)
    {
        return m->tiff.Add(page);
    }

    HRESULT TiffPagesWriter::Finish(std::wstring&)
    {
        return m->tiff.Finish();
    }
}
