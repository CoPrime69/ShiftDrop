// The Linux side of platform/ImageMetadata.h. Linux has no system metadata readers, but for AVIF, which
// ShiftDrop's own parser (metadata/Container.h) doesn't read, libavif says what the file carries: its
// EXIF (and in it any GPS) and its XMP, under the paths Windows' readers give them. Other formats it
// can't read: nothing is visited, and the caller treats the file as unread (metadata/Metadata.h).
#include "platform/ImageMetadata.h"
#include "FileIo.h"
#include "metadata/Exif.h"

#include <avif/avif.h>

#include <algorithm>
#include <format>
#include <vector>

namespace sd::platform
{
    namespace
    {
        // An AVIF by what its bytes say (its "ftyp" brand), not its name: the check of a clean copy reads
        // our own staging file, whose name says nothing.
        bool IsAvif(const std::vector<uint8_t>& b)
        {
            const auto brand = [&](const char* name) { return b.size() >= 12 && std::equal(name, name + 8, b.begin() + 4); };
            return brand("ftypavif") || brand("ftypavis");
        }

        bool VisitAvif(const std::vector<uint8_t>& bytes, const MetadataVisit& visit)
        {
            avifDecoder* decoder = avifDecoderCreate();
            if (!decoder)
                return false;
            bool read = avifDecoderSetIOMemory(decoder, bytes.data(), bytes.size()) == AVIF_RESULT_OK && avifDecoderParse(decoder) == AVIF_RESULT_OK;
            if (read)
            {
                const avifImage* image = decoder->image;
                if (image->exif.size > 0)
                {
                    visit(L"/exif", false, std::format(L"({} bytes)", image->exif.size));
                    metadata::ExifData exif;
                    // libavif hands over the TIFF structure, after any offset to it.
                    bool gps = false;
                    if (exif.Parse({ image->exif.data, image->exif.size }))
                        for (const auto& directory : exif.Directories())
                            gps |= directory.ifd == metadata::Ifd::Gps && !directory.entries.empty();
                    if (gps)
                        visit(L"/exif/gps", false, L"(GPS)");
                }
                if (image->xmp.size > 0)
                    visit(L"/xmp", false, std::format(L"({} bytes)", image->xmp.size));
            }
            avifDecoderDestroy(decoder);
            return read;
        }
    }

    bool VisitImageMetadata(const std::wstring& path, const MetadataVisit& visit)
    {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(path, bytes) || !IsAvif(bytes))
            return false;
        return VisitAvif(bytes, visit);
    }
}
