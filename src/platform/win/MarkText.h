#pragma once
#include "photo/MarkText.h"

#include <dwrite.h>

// The DirectWrite under photo/MarkText.h, for the painters of Windows' own drawing.
namespace sd::photo
{
    IDWriteFactory* WriteFactory();
}
