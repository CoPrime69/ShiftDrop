// The Win32 side of photo/MarkText.h: DirectWrite lays a mark's text out, and draws it on the target of the
// painter it is given (D2DPainter).
#include "platform/win/MarkText.h"
#include "platform/win/D2DPainter.h"

#include <wrl/client.h>

#include <algorithm>
#include <mutex>

namespace sd::photo
{
    using Microsoft::WRL::ComPtr;

    IDWriteFactory* WriteFactory()
    {
        static ComPtr<IDWriteFactory> factory;
        static std::once_flag once;
        std::call_once(once, [] {
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
        });
        return factory.Get();
    }

    namespace
    {
        ComPtr<IDWriteTextLayout> MakeLayout(const std::wstring& text, const wchar_t* family, int weight, bool italic, double fontSize, float maxWidth,
                                             float maxHeight, bool wrap, DWRITE_TEXT_ALIGNMENT align, bool middle)
        {
            ComPtr<IDWriteTextFormat> format;
            ComPtr<IDWriteTextLayout> layout;
            auto* dw = WriteFactory();
            if (!dw || FAILED(dw->CreateTextFormat(family, nullptr, static_cast<DWRITE_FONT_WEIGHT>(std::clamp(weight, 1, 999)),
                                                   italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                   float(std::max(1.0, fontSize)), L"", &format)))
                return layout;
            // Words longer than the box break where they must (DWRITE_WORD_WRAPPING_EMERGENCY_BREAK, Windows 8.1).
            if (!wrap || FAILED(format->SetWordWrapping(static_cast<DWRITE_WORD_WRAPPING>(2))))
                format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            format->SetTextAlignment(align);
            if (middle)
                format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dw->CreateTextLayout(text.c_str(), UINT32(text.size()), format.Get(), maxWidth, maxHeight, &layout);
            return layout;
        }

        DWRITE_TEXT_ALIGNMENT AlignOf(Align a)
        {
            return a == Align::Centre ? DWRITE_TEXT_ALIGNMENT_CENTER : a == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
        }

        TextLayoutInfo DescribeTextLayout(IDWriteTextLayout* layout, const std::wstring& text)
        {
            TextLayoutInfo info;
            if (!layout)
                return info;
            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);
            info.width = tm.widthIncludingTrailingWhitespace;
            info.height = tm.height;
            UINT32 count = 0;
            layout->GetLineMetrics(nullptr, 0, &count);
            std::vector<DWRITE_LINE_METRICS> lines(count);
            if (count && FAILED(layout->GetLineMetrics(lines.data(), count, &count)))
                lines.clear();
            const size_t n = text.size();
            info.caretX.assign(n + 1, 0.0);
            for (size_t pos = 0; pos <= n; ++pos)
            {
                FLOAT x = 0, y = 0;
                DWRITE_HIT_TEST_METRICS hit{};
                // The end of a text that doesn't end in a line break is the last character's trailing edge.
                const bool trailing = pos == n && n > 0 && text[n - 1] != L'\n';
                if (SUCCEEDED(layout->HitTestTextPosition(UINT32(trailing ? n - 1 : pos), trailing, &x, &y, &hit)))
                    info.caretX[pos] = x;
            }
            size_t start = 0;
            double top = 0;
            for (const auto& lm : lines)
            {
                TextLine line;
                line.start = std::min(start, n);
                line.end = std::min(start + lm.length - lm.newlineLength, n);
                line.top = top;
                line.height = lm.height;
                line.left = line.right = info.caretX[line.start];
                if (line.end > line.start)
                {
                    UINT32 rects = 0;
                    layout->HitTestTextRange(UINT32(line.start), UINT32(line.end - line.start), 0, 0, nullptr, 0, &rects);
                    std::vector<DWRITE_HIT_TEST_METRICS> hits(rects);
                    if (rects && SUCCEEDED(layout->HitTestTextRange(UINT32(line.start), UINT32(line.end - line.start), 0, 0, hits.data(), rects, &rects)))
                    {
                        line.left = hits[0].left;
                        line.right = hits[0].left + hits[0].width;
                        for (const auto& h : hits)
                        {
                            line.left = std::min<double>(line.left, h.left);
                            line.right = std::max<double>(line.right, h.left + h.width);
                        }
                    }
                }
                info.lines.push_back(line);
                start += lm.length;
                top += lm.height;
            }
            if (info.lines.empty())
                info.lines.push_back({ 0, 0, 0, tm.height, 0, 0 });
            return info;
        }

        struct DirectWriteText final : LaidOutText
        {
            std::wstring text;
            ComPtr<IDWriteTextLayout> layout;

            SizeD Size() const override
            {
                DWRITE_TEXT_METRICS tm{};
                layout->GetMetrics(&tm);
                return { tm.widthIncludingTrailingWhitespace, tm.height };
            }
            void SetWidth(float width) override { layout->SetMaxWidth(width); }
            TextLayoutInfo Describe() const override { return DescribeTextLayout(layout.Get(), text); }
            void Draw(Painter& painter, PointD at, const D2D1_COLOR_F& ink, bool clipped) const override
            {
                auto* target = static_cast<D2DPainter&>(painter).Target();
                ComPtr<ID2D1SolidColorBrush> brush;
                target->CreateSolidColorBrush(ink, &brush);
                if (brush)
                    target->DrawTextLayout(D2D1::Point2F(float(at.x), float(at.y)), layout.Get(), brush.Get(),
                                           clipped ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
        };
    }

    std::unique_ptr<LaidOutText> LayOutText(const std::wstring& text, const TextStyle& s)
    {
        auto out = std::make_unique<DirectWriteText>();
        out->text = text;
        out->layout = MakeLayout(text, s.family, s.weight, s.italic, s.size, s.width, s.height, s.wrap, AlignOf(s.align), s.middle);
        if (!out->layout)
            return nullptr;
        if (s.underline)
            out->layout->SetUnderline(TRUE, { 0, UINT32(text.size()) });
        return out;
    }

    // DirectWrite's own fallback goes unnamed.
    std::wstring FontInUse(const std::wstring& family) { return family; }

    IDWriteTextLayout* LayoutOf(const LaidOutText& text) { return static_cast<const DirectWriteText&>(text).layout.Get(); }

    const std::vector<std::wstring>& SystemFontFamilies()
    {
        static std::vector<std::wstring> families;
        static std::once_flag once;
        std::call_once(once, [] {
            ComPtr<IDWriteFontCollection> collection;
            auto* dw = WriteFactory();
            if (!dw || FAILED(dw->GetSystemFontCollection(&collection, FALSE)))
                return;
            wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"";
            GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
            for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i)
            {
                ComPtr<IDWriteFontFamily> family;
                ComPtr<IDWriteLocalizedStrings> names;
                if (FAILED(collection->GetFontFamily(i, &family)) || FAILED(family->GetFamilyNames(&names)))
                    continue;
                // The family's name as DirectWrite finds it again: English where it has one.
                UINT32 index = 0;
                BOOL exists = FALSE;
                names->FindLocaleName(L"en-us", &index, &exists);
                if (!exists)
                    names->FindLocaleName(locale, &index, &exists);
                if (!exists)
                    index = 0;
                UINT32 length = 0;
                if (FAILED(names->GetStringLength(index, &length)))
                    continue;
                std::wstring name(length + 1, L'\0');
                if (FAILED(names->GetString(index, name.data(), length + 1)))
                    continue;
                name.resize(length);
                if (!name.empty() && name[0] != L'@')   // vertical CJK variants
                    families.push_back(std::move(name));
            }
            std::sort(families.begin(), families.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
            families.erase(std::unique(families.begin(), families.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }),
                           families.end());
        });
        return families;
    }
}
