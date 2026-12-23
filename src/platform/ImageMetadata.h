#pragma once
#include <functional>
#include <string>

// What the system's own image readers find in a picture file's metadata, beyond what ShiftDrop parses
// itself (metadata/Container.h): on Windows, WIC's metadata query readers. Linux has none, so there
// a picture's metadata is what ShiftDrop's own parser finds.
namespace sd::platform
{
    // Calls `visit` for every metadata path the readers expose ("/app1/ifd/gps/{ushort=2}"), `block`
    // when it is a nested block rather than a value, with the value as text (at most 200 characters).
    // False when the file can't be read this way.
    using MetadataVisit = std::function<void(const std::wstring& path, bool block, const std::wstring& text)>;
    bool VisitImageMetadata(const std::wstring& path, const MetadataVisit& visit);
}
