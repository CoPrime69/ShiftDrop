// What every system does the same with a canvas::Raster: its memory, and the format and quality an
// edited copy is written in. Decoding and encoding are each system's own: Raster.cpp (WIC) on
// Windows, platform/linux/Raster.cpp on Linux.
#include "canvas/Raster.h"
#include "OutputPath.h"

#include <new>

namespace sd::canvas
{
    bool Raster::Allocate(UINT w, UINT h)
    {
        const uint64_t bytes = uint64_t{ w } * h * 4;
        if (w == 0 || h == 0 || bytes > (uint64_t{ 1 } << 32))
            return false;
        try
        {
            px.assign(static_cast<size_t>(bytes), 0);
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        width = w;
        height = h;
        return true;
    }

    const ImageFormatInfo& EditedFormatFor(const std::wstring& ext)
    {
        if (const auto* kept = KeptFormatOf(ext))   // HEIC: HEIC with Windows' HEIF encoder, else JPEG
            return *kept;
        static const wchar_t* const kCamera[] = { L".heic", L".heif", L".hif", L".avif", L".jxr", L".wdp", L".hdp", L".jxl", L".dng",
                                                  L".cr2", L".cr3", L".nef", L".arw", L".orf", L".rw2", L".raf", L".srw", L".pef" };
        for (const wchar_t* c : kCamera)
            if (ext == c)
                return *FindImageFormat("jpg");
        return *FindImageFormat("png");
    }

    int EditedQuality(const ImageFormatInfo& format)
    {
        const std::string_view id(format.id);
        return id == "jpg" ? 92 : id == "webp" ? 90 : id == "avif" ? 80 : 100;
    }

    HRESULT SaveEdited(const Raster& image, const std::wstring& source, const std::wstring& target, std::wstring& error, const ImageFormatInfo** format)
    {
        const auto extension = LowerExtension(source);   // a name of its own: GCC would take the result for a reference into it
        const auto& edited = EditedFormatFor(extension);
        if (format)
            *format = &edited;
        return SaveRasterToFile(image, edited, EditedQuality(edited), target, error);
    }

    HRESULT EncodeEdited(const Raster& image, const std::wstring& source, std::vector<uint8_t>& bytes, std::wstring& error,
                         const ImageFormatInfo** format)
    {
        const auto extension = LowerExtension(source);   // a name of its own: GCC would take the result for a reference into it
        const auto& edited = EditedFormatFor(extension);
        if (format)
            *format = &edited;
        return EncodeRaster(image, edited, EditedQuality(edited), bytes, error);
    }
}
