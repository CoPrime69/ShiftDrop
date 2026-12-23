#include "platform/linux/Tesseract.h"
#include "Log.h"
#include "Strings.h"
#include "Utf.h"
#include "ocr/Ocr.h"

#include <dlfcn.h>
#include <glib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <string>

namespace sd::ocr
{
    namespace
    {
        // ---- The library: Tesseract 5's C interface (tesseract/capi.h), as much of it as is used ---------

        struct Api;        // TessBaseAPI
        struct Iterator;   // TessResultIterator, which is a TessPageIterator too
        constexpr int kAutomaticPage = 3;                          // PSM_AUTO: a page of text in any layout
        constexpr int kLine = 2, kWord = 3;                        // RIL_TEXTLINE, RIL_WORD

        struct Library
        {
            Api* (*create)() = nullptr;
            void (*destroy)(Api*) = nullptr;
            int (*init)(Api*, const char* folder, const char* languages) = nullptr;
            int (*setVariable)(Api*, const char* name, const char* value) = nullptr;
            void (*setPageMode)(Api*, int mode) = nullptr;
            void (*setImage)(Api*, const unsigned char* pixels, int width, int height, int bytesPerPixel, int bytesPerLine) = nullptr;
            void (*setResolution)(Api*, int dpi) = nullptr;
            int (*recognize)(Api*, void* monitor) = nullptr;
            void (*clear)(Api*) = nullptr;
            Iterator* (*iterate)(Api*) = nullptr;
            void (*endIterate)(Iterator*) = nullptr;
            int (*next)(Iterator*, int level) = nullptr;
            char* (*text)(const Iterator*, int level) = nullptr;
            float (*confidence)(const Iterator*, int level) = nullptr;
            void (*deleteText)(const char*) = nullptr;
            int (*box)(const Iterator*, int level, int* left, int* top, int* right, int* bottom) = nullptr;
            int (*isLast)(const Iterator*, int level, int element) = nullptr;
            const char* (*version)() = nullptr;
        };

        // Kept once it is found: closing it would take its threads' code away.
        const Library* Load()
        {
            static std::mutex lock;
            static Library found;
            static bool loaded = false;
            std::lock_guard guard(lock);
            if (loaded)
                return &found;
            // Debian names it by its interface, Fedora by its version too.
            void* library = dlopen("libtesseract.so.5", RTLD_NOW | RTLD_LOCAL);
            for (int minor = 9; !library && minor >= 0; --minor)
                library = dlopen(std::format("libtesseract.so.5.{}", minor).c_str(), RTLD_NOW | RTLD_LOCAL);
            if (!library)
                return nullptr;
            Library l;
            bool all = true;
            const auto get = [&](auto& function, const char* name) {
                function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
                all = all && function;
            };
            get(l.create, "TessBaseAPICreate");
            get(l.destroy, "TessBaseAPIDelete");
            get(l.init, "TessBaseAPIInit3");
            get(l.setVariable, "TessBaseAPISetVariable");
            get(l.setPageMode, "TessBaseAPISetPageSegMode");
            get(l.setImage, "TessBaseAPISetImage");
            get(l.setResolution, "TessBaseAPISetSourceResolution");
            get(l.recognize, "TessBaseAPIRecognize");
            get(l.clear, "TessBaseAPIClear");
            get(l.iterate, "TessBaseAPIGetIterator");
            get(l.endIterate, "TessResultIteratorDelete");
            get(l.next, "TessResultIteratorNext");
            get(l.text, "TessResultIteratorGetUTF8Text");
            get(l.confidence, "TessResultIteratorConfidence");
            get(l.deleteText, "TessDeleteText");
            // A result iterator is a page iterator (its base class), so these take it as it is.
            get(l.box, "TessPageIteratorBoundingBox");
            get(l.isLast, "TessPageIteratorIsAtFinalElement");
            get(l.version, "TessVersion");
            if (!all)
            {
                dlclose(library);
                return nullptr;
            }
            found = l;
            loaded = true;
            log::Info(L"ocr: Tesseract {}", Widen(found.version()));
            return &found;
        }

        // ---- The languages: its data files, <code>.traineddata -------------------------------------------

        struct Known
        {
            const char* code;   // Tesseract's: ISO 639-2, and a script for some
            const wchar_t* tag;
            const wchar_t* name;
        };
        // By name. One that isn't here is listed by its code.
        constexpr Known kKnown[] = {
            { "afr", L"af", L"Afrikaans" }, { "sqi", L"sq", L"Albanian" }, { "amh", L"am", L"Amharic" }, { "ara", L"ar", L"Arabic" },
            { "hye", L"hy", L"Armenian" }, { "asm", L"as", L"Assamese" }, { "aze", L"az", L"Azerbaijani" }, { "eus", L"eu", L"Basque" },
            { "bel", L"be", L"Belarusian" }, { "ben", L"bn", L"Bangla" }, { "bos", L"bs", L"Bosnian" }, { "bul", L"bg", L"Bulgarian" },
            { "mya", L"my", L"Burmese" }, { "cat", L"ca", L"Catalan" }, { "chi_sim", L"zh-Hans", L"Chinese (Simplified)" },
            { "chi_tra", L"zh-Hant", L"Chinese (Traditional)" }, { "hrv", L"hr", L"Croatian" }, { "ces", L"cs", L"Czech" },
            { "dan", L"da", L"Danish" }, { "nld", L"nl", L"Dutch" }, { "eng", L"en", L"English" }, { "epo", L"eo", L"Esperanto" },
            { "est", L"et", L"Estonian" }, { "fil", L"fil", L"Filipino" }, { "fin", L"fi", L"Finnish" }, { "fra", L"fr", L"French" },
            { "glg", L"gl", L"Galician" }, { "kat", L"ka", L"Georgian" }, { "deu", L"de", L"German" }, { "ell", L"el", L"Greek" },
            { "guj", L"gu", L"Gujarati" }, { "heb", L"he", L"Hebrew" }, { "hin", L"hi", L"Hindi" }, { "hun", L"hu", L"Hungarian" },
            { "isl", L"is", L"Icelandic" }, { "ind", L"id", L"Indonesian" }, { "gle", L"ga", L"Irish" }, { "ita", L"it", L"Italian" },
            { "jpn", L"ja", L"Japanese" }, { "kan", L"kn", L"Kannada" }, { "kaz", L"kk", L"Kazakh" }, { "khm", L"km", L"Khmer" },
            { "kor", L"ko", L"Korean" }, { "lao", L"lo", L"Lao" }, { "lat", L"la", L"Latin" }, { "lav", L"lv", L"Latvian" },
            { "lit", L"lt", L"Lithuanian" }, { "mkd", L"mk", L"Macedonian" }, { "msa", L"ms", L"Malay" }, { "mal", L"ml", L"Malayalam" },
            { "mlt", L"mt", L"Maltese" }, { "mar", L"mr", L"Marathi" }, { "nep", L"ne", L"Nepali" }, { "nor", L"nb", L"Norwegian" },
            { "ori", L"or", L"Odia" }, { "fas", L"fa", L"Persian" }, { "pol", L"pl", L"Polish" }, { "por", L"pt", L"Portuguese" },
            { "pan", L"pa", L"Punjabi" }, { "ron", L"ro", L"Romanian" }, { "rus", L"ru", L"Russian" }, { "san", L"sa", L"Sanskrit" },
            { "srp", L"sr", L"Serbian" }, { "srp_latn", L"sr-Latn", L"Serbian (Latin)" }, { "sin", L"si", L"Sinhala" }, { "slk", L"sk", L"Slovak" },
            { "slv", L"sl", L"Slovenian" }, { "spa", L"es", L"Spanish" }, { "swa", L"sw", L"Swahili" }, { "swe", L"sv", L"Swedish" },
            { "tam", L"ta", L"Tamil" }, { "tel", L"te", L"Telugu" }, { "tha", L"th", L"Thai" }, { "tur", L"tr", L"Turkish" },
            { "ukr", L"uk", L"Ukrainian" }, { "urd", L"ur", L"Urdu" }, { "uzb", L"uz", L"Uzbek" }, { "vie", L"vi", L"Vietnamese" },
            { "cym", L"cy", L"Welsh" }, { "yid", L"yi", L"Yiddish" },
        };

        struct Data
        {
            std::string folder;
            std::vector<std::string> codes;   // sorted
        };

        Data InstalledData()
        {
            Data data;
            std::vector<std::string> folders;
            if (const char* own = std::getenv("TESSDATA_PREFIX"); own && *own)
                folders = { own, std::string(own) + "/tessdata" };
            // Fedora; Debian and Ubuntu; Arch; built by hand.
            for (const char* folder : { "/usr/share/tesseract/tessdata", "/usr/share/tesseract-ocr/5/tessdata", "/usr/share/tessdata", "/usr/local/share/tessdata" })
                folders.push_back(folder);
            for (const auto& folder : folders)
            {
                std::error_code ec;
                for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                {
                    const auto path = it->path();
                    const auto code = path.stem().string();
                    // Not languages: which way up a page is, formulas, and text set in columns, which goes with its own.
                    if (path.extension() == ".traineddata" && code != "osd" && code != "equ" && !code.ends_with("_vert"))
                        data.codes.push_back(code);
                }
                if (!data.codes.empty())
                {
                    data.folder = folder;
                    std::sort(data.codes.begin(), data.codes.end());
                    break;
                }
            }
            return data;
        }

        std::wstring TagOf(const std::string& code)
        {
            const auto* known = std::find_if(std::begin(kKnown), std::end(kKnown), [&](const Known& k) { return code == k.code; });
            return known != std::end(kKnown) ? known->tag : Widen(code);
        }

        std::vector<Language> InstalledLanguages()
        {
            std::vector<Language> out;
            if (!Load())
                return out;
            const auto data = InstalledData();
            const auto has = [&](const char* code) { return std::binary_search(data.codes.begin(), data.codes.end(), code); };
            for (const auto& k : kKnown)
                if (has(k.code))
                    out.push_back({ k.tag, k.name });
            for (const auto& code : data.codes)
                if (std::none_of(std::begin(kKnown), std::end(kKnown), [&](const Known& k) { return code == k.code; }))
                    out.push_back({ Widen(code), Widen(code) });
            return out;
        }

        // What to read with: the language chosen, or the user's own and English, in that order, as far as they
        // are installed; else the first that is.
        std::vector<std::string> Reading(const Data& data)
        {
            std::vector<std::string> codes;
            const auto add = [&](std::wstring_view tag) {
                for (const auto& code : data.codes)
                    if (EqualsNoCase(TagOf(code), tag) && std::find(codes.begin(), codes.end(), code) == codes.end())
                        codes.push_back(code);
            };
            if (const auto chosen = LanguageChoice(); !chosen.empty())
                add(chosen);
            if (codes.empty())
            {
                for (const char* const* name = g_get_language_names(); *name && codes.empty(); ++name)
                {
                    const std::string_view locale = *name;   // "pt_BR.UTF-8", then "pt_BR", then "pt"
                    if (locale.starts_with("zh"))
                        add(locale.starts_with("zh_TW") || locale.starts_with("zh_HK") || locale.starts_with("zh_MO") ? L"zh-Hant" : L"zh-Hans");
                    else
                        add(Widen(locale.substr(0, locale.find_first_of("_.@"))));
                }
                add(L"en");
            }
            if (codes.empty() && !data.codes.empty())
                codes.push_back(data.codes.front());
            return codes;
        }

        bool Offered()
        {
            // Asked for every slice of every wheel. One installed or taken away while the app runs is noticed.
            static std::mutex lock;
            static bool offered = false;
            static std::chrono::steady_clock::time_point asked;
            std::lock_guard guard(lock);
            const auto now = std::chrono::steady_clock::now();
            if (asked == std::chrono::steady_clock::time_point() || now - asked > std::chrono::seconds(10))
            {
                offered = Load() && !InstalledData().codes.empty();
                asked = now;
            }
            return offered;
        }

        bool IsAvailable(std::wstring* why)
        {
            if (Offered())
                return true;
            if (why)
                *why = L"Tesseract or its language data isn\u2019t installed";
            return false;
        }

        // ---- Reading ------------------------------------------------------------------------------------

        // Tesseract with its languages read, which takes a moment, so the last one is kept for the next picture.
        struct Reader
        {
            const Library* library;
            Api* api;
            std::string languages;
            Reader(const Library* l, std::string with) : library(l), api(l->create()), languages(std::move(with)) {}
            ~Reader() { library->destroy(api); }
            Reader(const Reader&) = delete;
            Reader& operator=(const Reader&) = delete;
        };
        std::mutex g_keptLock;
        std::unique_ptr<Reader> g_kept;

        std::unique_ptr<Reader> TakeReader(const Library* library, const std::string& folder, const std::string& languages)
        {
            {
                std::lock_guard guard(g_keptLock);
                if (g_kept && g_kept->languages == languages)
                    return std::move(g_kept);
            }
            auto reader = std::make_unique<Reader>(library, languages);
            if (!reader->api || library->init(reader->api, folder.c_str(), languages.c_str()) != 0)
                return nullptr;
            library->setVariable(reader->api, "debug_file", "/dev/null");   // or it talks to the terminal
            library->setPageMode(reader->api, kAutomaticPage);
            return reader;
        }

        struct Grey
        {
            int width = 0, height = 0;
            std::vector<uint8_t> px;
        };

        // The picture in grey, at `scale` times its size (each pixel from the four around it).
        Grey ToGrey(const pdf::Bitmap& in, double scale)
        {
            Grey whole{ static_cast<int>(in.width), static_cast<int>(in.height), std::vector<uint8_t>(static_cast<size_t>(in.width) * in.height) };
            for (size_t i = 0; i < whole.px.size(); ++i)
            {
                const uint8_t* p = &in.bgra[i * 4];
                whole.px[i] = static_cast<uint8_t>((p[0] * 29 + p[1] * 150 + p[2] * 77 + 128) >> 8);
            }
            if (scale == 1.0)
                return whole;
            Grey out;
            out.width = std::max(1, static_cast<int>(std::lround(in.width * scale)));
            out.height = std::max(1, static_cast<int>(std::lround(in.height * scale)));
            out.px.resize(static_cast<size_t>(out.width) * out.height);
            const double stepX = static_cast<double>(whole.width) / out.width, stepY = static_cast<double>(whole.height) / out.height;
            for (int y = 0; y < out.height; ++y)
            {
                const double v = std::clamp((y + 0.5) * stepY - 0.5, 0.0, whole.height - 1.0);
                const int top = static_cast<int>(v), bottom = std::min(top + 1, whole.height - 1);
                const double fy = v - top;
                const uint8_t* a = &whole.px[static_cast<size_t>(top) * whole.width];
                const uint8_t* b = &whole.px[static_cast<size_t>(bottom) * whole.width];
                for (int x = 0; x < out.width; ++x)
                {
                    const double u = std::clamp((x + 0.5) * stepX - 0.5, 0.0, whole.width - 1.0);
                    const int left = static_cast<int>(u), right = std::min(left + 1, whole.width - 1);
                    const double fx = u - left;
                    out.px[static_cast<size_t>(y) * out.width + x] =
                        static_cast<uint8_t>((a[left] * (1 - fx) + a[right] * fx) * (1 - fy) + (b[left] * (1 - fx) + b[right] * fx) * fy + 0.5);
                }
            }
            return out;
        }

        // Tesseract reads print scanned at about 300 dots an inch best. A screenshot's letters are a third of
        // that, so a small picture is read larger; one larger than it takes at all is read smaller.
        double ScaleFor(uint32_t width, uint32_t height)
        {
            constexpr double kLargest = 32000, kEnough = 2400;
            const double longest = std::max(width, height);
            if (longest > kLargest)
                return kLargest / longest;
            return std::clamp(kEnough / longest, 1.0, 3.0);
        }

        // Written without spaces between words.
        bool IsUnspaced(wchar_t c)
        {
            return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF) ||
                   (c >= 0x0E00 && c <= 0x0EFF);   // and Thai and Lao
        }

        bool RecognizeBitmap(const pdf::Bitmap& image, Result& out, std::wstring& error)
        {
            const auto* library = Load();
            const auto data = library ? InstalledData() : Data{};
            const auto codes = Reading(data);
            if (codes.empty())
            {
                error = L"Tesseract or its language data isn\u2019t installed";
                return false;
            }
            std::string languages;
            for (const auto& code : codes)
                languages += (languages.empty() ? "" : "+") + code;
            auto reader = TakeReader(library, data.folder, languages);
            if (!reader)
            {
                error = std::format(L"Tesseract could not read its language data ({})", Widen(languages));
                return false;
            }
            const double scale = ScaleFor(image.width, image.height);
            const Grey grey = ToGrey(image, scale);
            library->setImage(reader->api, grey.px.data(), grey.width, grey.height, 1, grey.width);
            library->setResolution(reader->api, 300);
            if (library->recognize(reader->api, nullptr) != 0)
            {
                error = L"Tesseract could not read the picture";
                return false;
            }

            out = {};
            out.width = image.width;
            out.height = image.height;
            out.language = TagOf(codes.front());
            const double back = static_cast<double>(image.width) / grey.width, backY = static_cast<double>(image.height) / grey.height;
            Line line;
            const auto endLine = [&] {
                if (!line.words.empty())
                    out.lines.push_back(std::move(line));
                line = {};
            };
            if (Iterator* it = library->iterate(reader->api))
            {
                do
                {
                    int left = 0, top = 0, right = 0, bottom = 0;
                    char* text = library->text(it, kWord);
                    const std::wstring word = text ? Widen(text) : std::wstring();
                    library->deleteText(text);
                    // What it isn't sure of at all is a picture's edges and grain, not words.
                    if (!word.empty() && word.find_first_not_of(L" \n") != std::wstring::npos && library->confidence(it, kWord) >= 40 &&
                        library->box(it, kWord, &left, &top, &right, &bottom))
                    {
                        if (!line.text.empty() && !(IsUnspaced(line.text.back()) && IsUnspaced(word.front())))
                            line.text += L' ';
                        line.text += word;
                        line.words.push_back(Word{ word, left * back, top * backY, (right - left) * back, (bottom - top) * backY });
                    }
                    if (library->isLast(it, kLine, kWord))
                        endLine();
                } while (library->next(it, kWord));
                library->endIterate(it);
            }
            endLine();
            library->clear(reader->api);   // the picture; the languages stay
            std::lock_guard guard(g_keptLock);
            g_kept = std::move(reader);
            return true;
        }
    }

    void InstallTesseract()
    {
        Platform().name = L"Tesseract";
        Platform().offered = &Offered;
        Platform().available = &IsAvailable;
        Platform().recognize = &RecognizeBitmap;
        Platform().languages = &InstalledLanguages;
    }
}
