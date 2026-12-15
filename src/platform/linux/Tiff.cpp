// TIFF for the Linux image pipeline (ImageCodecs.h), through libtiff, in memory. Reads a page in any of
// libtiff's layouts (TIFFReadRGBAImage), with its orientation tag and resolution: the first for the
// image pipeline, every one for a multi-page TIFF's pages; writes 8-bit RGB or RGBA, LZW-compressed,
// with the resolution, as one picture or as many pages.
#include "platform/linux/ImageCodecs.h"
#include "Utf.h"

#include <tiffio.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <utility>

namespace sd::formats
{
    namespace
    {
        constexpr uint64_t kMaxPixels = 1ull << 28;

        // A file in memory, for libtiff's client I/O: read from `data`, or written to `bytes`.
        struct Memory
        {
            std::span<const uint8_t> data;
            std::vector<uint8_t>* bytes = nullptr;
            uint64_t at = 0;

            uint64_t Size() const { return bytes ? bytes->size() : data.size(); }
        };

        tmsize_t Read(thandle_t h, void* buffer, tmsize_t size)
        {
            auto& m = *static_cast<Memory*>(h);
            if (size < 0 || m.at >= m.Size())
                return 0;
            const auto n = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(size), m.Size() - m.at));
            std::memcpy(buffer, (m.bytes ? m.bytes->data() : m.data.data()) + m.at, n);
            m.at += n;
            return static_cast<tmsize_t>(n);
        }

        tmsize_t Write(thandle_t h, void* buffer, tmsize_t size)
        {
            auto& m = *static_cast<Memory*>(h);
            if (!m.bytes || size < 0)
                return -1;
            const auto n = static_cast<size_t>(size);
            if (m.at + n > m.bytes->size())
            {
                // Out of memory is a write that failed: an exception can't go through libtiff's C code.
                try
                {
                    m.bytes->resize(static_cast<size_t>(m.at + n));
                }
                catch (const std::exception&)
                {
                    return -1;
                }
            }
            std::memcpy(m.bytes->data() + m.at, buffer, n);
            m.at += n;
            return size;
        }

        toff_t Seek(thandle_t h, toff_t offset, int whence)
        {
            auto& m = *static_cast<Memory*>(h);
            const uint64_t base = whence == SEEK_CUR ? m.at : whence == SEEK_END ? m.Size() : 0;
            m.at = base + offset;
            return m.at;
        }

        int Close(thandle_t) { return 0; }
        toff_t Size(thandle_t h) { return static_cast<Memory*>(h)->Size(); }
        int Map(thandle_t, void**, toff_t*) { return 0; }
        void Unmap(thandle_t, void*, toff_t) {}

        // libtiff's messages go into `error` rather than to stderr; warnings are dropped.
        int OnError(TIFF*, void* user, const char*, const char* format, va_list args)
        {
            char text[512];
            std::vsnprintf(text, sizeof(text), format, args);
            *static_cast<std::wstring*>(user) = L"TIFF: " + Widen(text);
            return 1;
        }
        int OnWarning(TIFF*, void*, const char*, const char*, va_list) { return 1; }

        TIFF* Open(Memory& memory, const char* mode, std::wstring& error)
        {
            TIFFOpenOptions* options = TIFFOpenOptionsAlloc();
            if (!options)
                return nullptr;
            TIFFOpenOptionsSetErrorHandlerExtR(options, OnError, &error);
            TIFFOpenOptionsSetWarningHandlerExtR(options, OnWarning, nullptr);
            TIFFOpenOptionsSetMaxSingleMemAlloc(options, static_cast<tmsize_t>(kMaxPixels * 4));
            TIFF* tiff = TIFFClientOpenExt("picture", mode, &memory, Read, Write, Seek, Close, Size, Map, Unmap, options);
            TIFFOpenOptionsFree(options);
            return tiff;
        }

        // Closes the file however its reader returns, an exception included.
        struct Closer
        {
            TIFF* tiff;
            ~Closer() { TIFFClose(tiff); }
        };

        // 8-bit RGB or RGBA in strips (what cameras, scanners and EncodeTiff write), read row by row as
        // the file stores them: colours behind a partly transparent pixel come back exact, as WIC gives
        // them. False, with nothing read, for any other layout.
        bool ReadRows(TIFF* tiff, Image& image)
        {
            uint16_t bits = 0, samples = 0, photometric = 0, planar = 0, extraCount = 0;
            uint16_t* extra = nullptr;
            TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_EXTRASAMPLES, &extraCount, &extra);
            if (!TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &photometric) || photometric != PHOTOMETRIC_RGB || bits != 8 ||
                planar != PLANARCONFIG_CONTIG || TIFFIsTiled(tiff) || (samples != 3 && samples != 4) ||
                TIFFScanlineSize64(tiff) != uint64_t{ image.width } * samples)
                return false;
            const bool alpha = samples == 4;
            const bool premultiplied = alpha && extraCount == 1 && extra && extra[0] == EXTRASAMPLE_ASSOCALPHA;
            std::vector<uint8_t> row(static_cast<size_t>(image.width) * samples);
            for (uint32_t y = 0; y < image.height; ++y)
            {
                if (TIFFReadScanline(tiff, row.data(), y, 0) != 1)
                    return false;
                uint8_t* o = image.Row(y);
                for (uint32_t x = 0; x < image.width; ++x, o += 4)
                {
                    const uint8_t* p = &row[static_cast<size_t>(x) * samples];
                    o[0] = p[2];
                    o[1] = p[1];
                    o[2] = p[0];
                    o[3] = alpha ? p[3] : 255;
                    if (premultiplied)
                        UnpremultiplyPixel(o);
                }
            }
            return true;
        }

        // Any other layout libtiff reads (tiles, palettes, 16 bits, CMYK, YCbCr...), through its RGBA
        // reader, straight into the picture (a pixel is four bytes in both), in the file's own
        // orientation so libtiff flips nothing: it is turned upright later, like any EXIF orientation.
        bool ReadAnyLayout(TIFF* tiff, Image& image, uint16_t orientation)
        {
            auto* raster = reinterpret_cast<uint32_t*>(image.bgra.data());
            if (!TIFFReadRGBAImageOriented(tiff, image.width, image.height, raster, orientation >= 1 && orientation <= 8 ? orientation : ORIENTATION_TOPLEFT, 0))
                return false;
            for (size_t i = 0; i < image.bgra.size(); i += 4)
            {
                uint32_t p;
                std::memcpy(&p, &image.bgra[i], 4);   // ABGR: red in the low byte
                uint8_t* o = &image.bgra[i];
                o[0] = static_cast<uint8_t>(TIFFGetB(p));
                o[1] = static_cast<uint8_t>(TIFFGetG(p));
                o[2] = static_cast<uint8_t>(TIFFGetR(p));
                o[3] = static_cast<uint8_t>(TIFFGetA(p));
                if (o[3] != 0 && o[3] != 255)   // this reader gives associated (premultiplied) alpha
                    UnpremultiplyPixel(o);
            }
            return true;
        }

        double Dpi(float resolution, uint16_t unit) { return SaneDpi(std::round(unit == RESUNIT_CENTIMETER ? resolution * 2.54 : resolution)); }
    }

    namespace
    {
        // The page `tiff` is on, as DecodeTiff gives the first. `fileSize` bounds what a page may claim.
        HRESULT ReadPage(TIFF* tiff, size_t fileSize, Decoded& out, std::wstring& error)
        {
            uint32_t w = 0, h = 0;
            uint16_t orientation = ORIENTATION_TOPLEFT, unit = RESUNIT_INCH;
            float xres = 0, yres = 0;
            TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &w);
            TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &h);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);
            TIFFGetFieldDefaulted(tiff, TIFFTAG_RESOLUTIONUNIT, &unit);
            if (w == 0 || h == 0 || static_cast<uint64_t>(w) * h > kMaxPixels || !PlausibleSize(static_cast<uint64_t>(w) * h, fileSize))
            {
                error = L"TIFF: unsupported size";
                return kBadImage;
            }
            if (unit != RESUNIT_NONE && TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xres) && TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &yres))
            {
                out.dpiX = Dpi(xres, unit);
                out.dpiY = Dpi(yres, unit);
            }
            out.orientation = orientation >= 1 && orientation <= 8 ? orientation : 1;
            Image& image = out.image;
            image.width = w;
            image.height = h;
            image.bgra.resize(static_cast<size_t>(w) * h * 4);
            if (!ReadRows(tiff, image) && !ReadAnyLayout(tiff, image, orientation))
            {
                if (error.empty())
                    error = L"TIFF: this kind of TIFF can't be read";
                return kBadImage;
            }
            return S_OK;
        }

        // One page, 8-bit RGB (RGBA when it isn't all opaque), LZW with the horizontal predictor, written
        // as the next directory of `tiff`.
        bool WritePage(TIFF* tiff, const Image& image, double dpiX, double dpiY)
        {
            const bool alpha = !image.Opaque();
            const uint16_t channels = alpha ? 4 : 3;
            TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, image.width);
            TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, image.height);
            TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
            TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, channels);
            TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
            TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
            TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
            TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
            TIFFSetField(tiff, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
            if (alpha)
            {
                const uint16_t extra[] = { EXTRASAMPLE_UNASSALPHA };
                TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, extra);
            }
            if (SaneDpi(dpiX) > 0 && SaneDpi(dpiY) > 0)
            {
                TIFFSetField(tiff, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
                TIFFSetField(tiff, TIFFTAG_XRESOLUTION, static_cast<float>(dpiX));
                TIFFSetField(tiff, TIFFTAG_YRESOLUTION, static_cast<float>(dpiY));
            }
            TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tiff, 0));
            std::vector<uint8_t> row(static_cast<size_t>(image.width) * channels);
            bool ok = true;
            for (uint32_t y = 0; ok && y < image.height; ++y)
            {
                const uint8_t* p = image.Row(y);
                for (uint32_t x = 0; x < image.width; ++x, p += 4)
                {
                    uint8_t* o = &row[static_cast<size_t>(x) * channels];
                    o[0] = p[2];
                    o[1] = p[1];
                    o[2] = p[0];
                    if (alpha)
                        o[3] = p[3];
                }
                ok = TIFFWriteScanline(tiff, row.data(), y, 0) == 1;
            }
            return TIFFWriteDirectory(tiff) == 1 && ok;
        }
    }

    HRESULT DecodeTiff(std::span<const uint8_t> bytes, Decoded& out, std::wstring& error)
    {
        Memory memory{ bytes };
        TIFF* tiff = Open(memory, "rm", error);
        if (!tiff)
        {
            if (error.empty())
                error = L"TIFF: not a TIFF file";
            return kBadImage;
        }
        const Closer closer{ tiff };
        return ReadPage(tiff, bytes.size(), out, error);
    }

    HRESULT ReadTiffPages(std::span<const uint8_t> bytes, const TiffPageFn& each, std::wstring& error)
    {
        Memory memory{ bytes };
        TIFF* tiff = Open(memory, "rm", error);
        if (!tiff)
        {
            if (error.empty())
                error = L"TIFF: not a TIFF file";
            return kBadImage;
        }
        const Closer closer{ tiff };
        const uint32_t count = TIFFNumberOfDirectories(tiff);
        for (uint32_t i = 0; i < count; ++i)
        {
            if (i > 0 && !TIFFReadDirectory(tiff))
            {
                if (error.empty())
                    error = L"TIFF: the page can't be read";
                return kBadImage;
            }
            Decoded page;
            if (const HRESULT hr = ReadPage(tiff, bytes.size(), page, error); FAILED(hr))
                return hr;
            if (!each(page, i, count))
                break;
        }
        return S_OK;
    }

    uint32_t CountTiffPages(std::span<const uint8_t> bytes)
    {
        Memory memory{ bytes };
        std::wstring error;
        TIFF* tiff = Open(memory, "rm", error);
        if (!tiff)
            return 0;
        const Closer closer{ tiff };
        return TIFFNumberOfDirectories(tiff);
    }

    struct TiffPagesEncoder::State
    {
        std::vector<uint8_t> bytes;
        Memory memory{ {}, &bytes };
        std::wstring error;
        TIFF* tiff = nullptr;
        uint32_t pages = 0;

        HRESULT Failed(const wchar_t* otherwise, std::wstring& why) const
        {
            why = error.empty() ? std::wstring(otherwise) : error;
            return E_FAIL;
        }
    };

    TiffPagesEncoder::TiffPagesEncoder() : m(std::make_unique<State>())
    {
        m->tiff = Open(m->memory, "w", m->error);
    }

    TiffPagesEncoder::~TiffPagesEncoder()
    {
        if (m->tiff)
            TIFFClose(m->tiff);
    }

    HRESULT TiffPagesEncoder::Add(const Image& page, std::wstring& error)
    {
        if (page.Empty())
            return m->Failed(L"TIFF: empty picture", error);
        if (!m->tiff || !WritePage(m->tiff, page, 0, 0))
            return m->Failed(L"TIFF: encoding failed", error);
        ++m->pages;
        return S_OK;
    }

    HRESULT TiffPagesEncoder::Finish(std::vector<uint8_t>& out, std::wstring& error)
    {
        if (!m->tiff || m->pages == 0)
            return m->Failed(L"TIFF: no pages", error);
        TIFFClose(std::exchange(m->tiff, nullptr));
        if (!m->error.empty())   // closing writes what is left
            return m->Failed(L"", error);
        out = std::move(m->bytes);
        return S_OK;
    }

    HRESULT EncodeTiff(const Image& image, double dpiX, double dpiY, std::vector<uint8_t>& out, std::wstring& error)
    {
        if (image.Empty())
        {
            error = L"TIFF: empty picture";
            return E_UNEXPECTED;
        }
        out.clear();
        Memory memory{ {}, &out };
        TIFF* tiff = Open(memory, "w", error);
        if (!tiff)
            return E_FAIL;
        const bool ok = WritePage(tiff, image, dpiX, dpiY);
        TIFFClose(tiff);
        if (!ok)
        {
            if (error.empty())
                error = L"TIFF: encoding failed";
            return E_FAIL;
        }
        return S_OK;
    }
}
