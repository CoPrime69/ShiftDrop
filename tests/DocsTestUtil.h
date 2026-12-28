#pragma once
#include "docs/DocModel.h"

#include <format>
#include <string>
#include <vector>

// For the document tests (DocsTests.cpp, and platform/win/WinDocsTests.cpp for RTF through RichEdit).
namespace sd::test
{
    using namespace sd::docs;

    // A compact, comparable picture of a document: one line per block.
    inline std::string Inline(const Document& doc, const std::vector<Span>& spans)
    {
        std::string out;
        for (const auto& s : spans)
        {
            if (s.lineBreak)
            {
                out += "\\n";
                continue;
            }
            std::string t = s.image >= 0 ? std::format("![{}]({}x{})", s.text, doc.images[static_cast<size_t>(s.image)].width,
                                                       doc.images[static_cast<size_t>(s.image)].height)
                                         : s.text;
            if (s.code)
                t = "`" + t + "`";
            if (s.strike)
                t = "~~" + t + "~~";
            if (s.italic)
                t = "_" + t + "_";
            if (s.bold)
                t = "**" + t + "**";
            if (!s.link.empty())
                t = "[" + t + "](" + s.link + ")";
            out += t;
        }
        return out;
    }

    inline std::string Describe(const Document& doc)
    {
        std::string out;
        for (const auto& b : doc.blocks)
        {
            switch (b.kind)
            {
            case BlockKind::Heading: out += std::format("H{} ", b.level); break;
            case BlockKind::Paragraph: out += "P "; break;
            case BlockKind::ListItem: out += std::format("L{}{} ", b.level, b.ordered ? std::format("#{}", b.start) : std::string("*")); break;
            case BlockKind::Quote: out += "Q "; break;
            case BlockKind::Code: out += "C "; break;
            case BlockKind::Rule: out += "R"; break;
            case BlockKind::Table:
                out += b.headerRow ? "T+ " : "T ";
                for (const auto& row : b.rows)
                {
                    for (const auto& cell : row)
                        out += Inline(doc, cell.spans) + "|";
                    out += "/";
                }
                break;
            }
            out += b.kind == BlockKind::Code ? b.spans.empty() ? "" : b.spans[0].text : Inline(doc, b.spans);
            out += "\n";
        }
        return out;
    }
}
