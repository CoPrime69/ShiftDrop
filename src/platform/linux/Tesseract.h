#pragma once

// Linux's text recognition, in ocr/Ocr.h's hooks, where Windows puts Windows.Media.Ocr (ocr/WinOcr.cpp):
// Tesseract, when the user has installed it and its language data from their distribution. ShiftDrop has
// none of it and downloads none, and links nothing: the library is looked for while the app runs, and the
// slices that read text are on the wheel only when it is there.
namespace sd::ocr
{
    // Called once at startup by the app (and the tests).
    void InstallTesseract();
}
