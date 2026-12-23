#pragma once
#include <propidl.h>

#include <string>

// Windows only: the inspector's values as the property system and WIC hand them over.
namespace sd::inspect
{
    // A metadata value as text. WIC stores EXIF rationals in 64-bit integers: numerator in the low
    // 32 bits, denominator in the high 32 bits.
    std::wstring ValueText(const PROPVARIANT& value);
}
