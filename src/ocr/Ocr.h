#pragma once
#include "pdf/Bitmap.h"

#include <string>
#include <string_view>
#include <vector>

// Text recognition through what the system has: Windows' built-in OCR, Windows.Media.Ocr, or Tesseract
// where the user has installed it on Linux. Nothing is bundled or downloaded, and it uses the OCR
// languages the user has installed. The WinRT code lives in WinOcr.cpp (built only by MSVC), Tesseract's in
// platform/linux/Tesseract.cpp; everything here is plain C++ so the logic around it is unit-tested anywhere.
namespace sd::ocr
{
    struct Word
    {
        std::wstring text;
        double x = 0, y = 0, w = 0, h = 0;   // pixels of the recognised bitmap, top-left origin
    };

    struct Line
    {
        std::wstring text;          // the line as the recogniser joined it (spaces where the language uses them)
        std::vector<Word> words;
    };

    struct Result
    {
        std::vector<Line> lines;
        uint32_t width = 0, height = 0;   // the bitmap the boxes refer to
        std::wstring language;            // BCP-47 tag of the recogniser that ran, "en-US"
    };

    // An OCR language that is installed.
    struct Language
    {
        std::wstring tag;    // BCP-47, "en-US"
        std::wstring name;   // as the system names it, "English (United States)"
    };

    // Installed at startup by WinOcr.cpp or Tesseract.cpp; all null where neither is compiled in (MinGW tests).
    struct Hooks
    {
        // Is OCR usable on this PC? `why` explains a "no" (no OCR language installed...). Cheap, may be
        // called on the UI thread.
        bool (*available)(std::wstring* why) = nullptr;
        // Recognises text in `image` (any size; scaled internally to what the recogniser takes,
        // boxes are given back in `image`'s pixels). Blocks: call it on a worker thread (MTA).
        bool (*recognize)(const pdf::Bitmap& image, Result& out, std::wstring& error) = nullptr;
        // The installed OCR languages, in the system's order. Cheap, may be called on the UI thread.
        std::vector<Language> (*languages)() = nullptr;
        // Are the slices that read text on the wheel at all? Null: always, dimmed with `available`'s reason
        // when they can't be used, as Windows has OCR and only its languages can be missing.
        bool (*offered)() = nullptr;
        // What the messages call it when it isn't compiled in.
        const wchar_t* name = L"Windows OCR";
    };
    Hooks& Platform();

    // Convenience wrappers that say why when OCR is not compiled in.
    std::vector<Language> Languages();
    bool Available(std::wstring* why);

    // Which language Recognize reads: a tag from Languages(), or empty for automatic (the user's own
    // languages first). Set from the tray menu; read on worker threads.
    void SetLanguage(const std::wstring& tag);
    std::wstring LanguageChoice();

    // The languages to choose from, for the tray menu and Settings: "Automatic", which is choice 0, then these.
    struct LanguageList
    {
        std::vector<Language> languages;
        std::vector<std::wstring> names;   // as they are shown
        int chosen = 0;
    };
    LanguageList ListLanguages(size_t most);
    // Sets choice `i` of that list and keeps it in settings.ini ([Ocr] Language).
    void ChooseLanguage(const LanguageList& list, size_t i);
    // Sets the one kept there, at startup.
    void LoadLanguageChoice();
    bool Recognize(const pdf::Bitmap& image, Result& out, std::wstring& error);

    // Words in a piece of text: runs of non-space characters that hold a letter or a digit.
    size_t CountWords(std::wstring_view text);
    // The top panel's line after Copy text: "Copied 214 words", "Copied 1 word from 3 files",
    // "No text found".
    std::wstring CopiedMessage(size_t words, size_t files);
}
