// EXIF orientation for the Linux image pipeline (ImageCodecs.h): read with the shared EXIF parser
// (metadata/Exif.h), applied with the shared turns and mirrors (formats/Pixels.h). The same eight
// cases as wic::ExifTransform on Windows.
#include "metadata/Exif.h"
#include "platform/linux/ImageCodecs.h"

namespace sd::formats
{
    int OrientationOfExif(std::span<const uint8_t> tiff)
    {
        metadata::ExifData exif;
        if (!exif.Parse(tiff))
            return 1;
        const auto* entry = exif.Find(metadata::Ifd::Primary, 0x0112);   // Orientation
        if (!entry || entry->count < 1)
            return 1;
        const auto value = exif.UInt(*entry);
        return value >= 1 && value <= 8 ? static_cast<int>(value) : 1;
    }

    void MakeUpright(Image& image, int orientation)
    {
        // Turns are anti-clockwise here: a quarter turn clockwise is three anti-clockwise. Mirror's
        // axis 1 swaps left and right, axis 0 top and bottom. A turn comes before a mirror, as in WIC.
        switch (orientation)
        {
        case 2: Mirror(image, 1); break;
        case 3: RotateAntiClockwise(image, 2); break;
        case 4: Mirror(image, 0); break;
        case 5: RotateAntiClockwise(image, 3); Mirror(image, 1); break;
        case 6: RotateAntiClockwise(image, 3); break;
        case 7: RotateAntiClockwise(image, 1); Mirror(image, 1); break;
        case 8: RotateAntiClockwise(image, 1); break;
        default: break;
        }
    }
}
