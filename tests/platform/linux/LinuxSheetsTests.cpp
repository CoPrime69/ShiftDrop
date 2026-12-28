// Spreadsheets and their PDFs on Linux, where they differ from Windows: the PDF is measured with Pango
// and written by cairo (platform/linux/PdfPrint.cpp), and .xls is read out of its compound file by libgsf
// (platform/linux/CompoundFile.cpp).
#include "../../Biff8Data.h"
#include "ImageRecipe.h"
#include "PipelineRunner.h"
#include "TestUtil.h"
#include "Utf.h"
#include "docs/Paper.h"
#include "docs/PdfPrint.h"
#include "platform/CodePages.h"
#include "platform/CompoundFile.h"
#include "platform/Region.h"
#include "platform/linux/ImageCodecs.h"
#include "sheets/SheetsModule.h"
#include "sheets/Workbook.h"

#include <gsf/gsf-outfile-msole.h>
#include <gsf/gsf-output-memory.h>

#include <qpdf/Pl_Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>

#include <gtest/gtest.h>

#include <clocale>
#include <cstdlib>
#include <memory>
#include <optional>
#include <random>

using namespace sd;
using namespace sd::test;

namespace
{
    // A PDF's pages, and the text-showing part of each one's drawing.
    struct ReadPdf
    {
        QPDF pdf;
        std::vector<QPDFPageObjectHelper> pages;
        explicit ReadPdf(const std::string& bytes)
        {
            pdf.processMemoryFile("test.pdf", bytes.data(), bytes.size());
            pages = QPDFPageDocumentHelper(pdf).getAllPages();
        }
        std::string Contents(size_t page)
        {
            Pl_Buffer buffer("contents");
            pages.at(page).pipeContents(&buffer);
            std::unique_ptr<Buffer> b(buffer.getBuffer());
            return std::string(reinterpret_cast<const char*>(b->getBuffer()), b->getSize());
        }
    };

    // Sets an environment variable for as long as it lives.
    class Env
    {
    public:
        Env(const char* name, const char* value) : m_name(name)
        {
            if (const char* old = std::getenv(name))
                m_old = old;
            setenv(name, value, 1);
        }
        ~Env()
        {
            if (m_old)
                setenv(m_name, m_old->c_str(), 1);
            else
                unsetenv(m_name);
        }
    private:
        const char* m_name;
        std::optional<std::string> m_old;
    };
}

namespace
{
    // A compound file holding one stream, like a real .xls.
    std::string Compound(const char* name, const std::string& stream)
    {
        GsfOutput* memory = gsf_output_memory_new();
        GsfOutfile* storage = gsf_outfile_msole_new(memory);
        GsfOutput* child = gsf_outfile_new_child(storage, name, FALSE);
        EXPECT_TRUE(gsf_output_write(child, stream.size(), reinterpret_cast<const guint8*>(stream.data())));
        EXPECT_TRUE(gsf_output_close(child));
        g_object_unref(child);
        EXPECT_TRUE(gsf_output_close(GSF_OUTPUT(storage)));
        g_object_unref(storage);
        const std::string file(reinterpret_cast<const char*>(gsf_output_memory_get_bytes(GSF_OUTPUT_MEMORY(memory))), static_cast<size_t>(gsf_output_size(memory)));
        g_object_unref(memory);
        return file;
    }
}

TEST(LinuxSheets, OldExcelWorkbooksAreRead)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    for (const char* name : { "Workbook", "Book" })   // Excel 97-2003's stream, and Excel 95's name for it
    {
        const auto xls = dir / (Widen(name) + L".xls");
        WriteText(xls, Compound(name, biff8::Biff8Stream()));
        std::wstring why;
        ASSERT_TRUE(runner.Accepts(recipes.Get("sheets-to-xlsx"), xls, &why)) << Narrow(why);
        const auto result = runner.Run(recipes.Get("sheets-to-xlsx"), 0, xls, {});
        ASSERT_TRUE(result.ok) << Narrow(result.error);
        sheets::Workbook book;
        std::string error;
        ASSERT_TRUE(sheets::ReadXlsx(ReadAll(result.output), book, error)) << error;
        EXPECT_EQ(book.sheets.at(0).rows.at(0).at(1).text, "Caf\xC3\xA9");
        EXPECT_EQ(book.sheets.at(0).rows.at(5).at(0).text, "Hello world");
    }
}

TEST(LinuxSheets, WhatIsNoWorkbookSaysSo)
{
    sheets::Workbook book;
    std::string error;
    for (const std::string& file : { std::string(), std::string("PK\x03\x04 nothing"), std::string("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) })
    {
        EXPECT_FALSE(sheets::ReadXls(file, book, error));
        EXPECT_EQ(error, "not an Excel 97-2003 workbook");
    }
    EXPECT_FALSE(sheets::ReadXls(Compound("WordDocument", "a letter"), book, error));
    EXPECT_EQ(error, "not an Excel workbook (no Workbook stream)");
}

TEST(LinuxSheets, ADamagedWorkbookNeverReadsPastItsEnd)
{
    // Every cut, and bytes changed at random (the same ones each time): read or refused, and never a crash
    // or a stream longer than the file.
    const std::string whole = Compound("Workbook", biff8::Biff8Stream());
    std::string out;
    for (size_t size = 0; size < whole.size(); size += 61)
    {
        if (platform::ReadCompoundStream(whole.substr(0, size), { L"Workbook", L"Book" }, out) == platform::CompoundRead::Ok)
        {
            EXPECT_LE(out.size(), size);
        }
    }
    std::mt19937 random(7);
    for (int i = 0; i < 3000; ++i)
    {
        std::string file = whole;
        for (int n = 0; n < 4; ++n)
            file[random() % (n % 2 ? file.size() : 512)] = static_cast<char>(random());   // half of them in the header
        sheets::Workbook book;
        std::string error;
        sheets::ReadXls(file, book, error);
        if (platform::ReadCompoundStream(file, { L"Workbook", L"Book" }, out) == platform::CompoundRead::Ok)
        {
            EXPECT_LE(out.size(), file.size());
        }
    }
}

TEST(LinuxSheets, ASpreadsheetBecomesAPdfWithItsTextAndFonts)
{
    TempDir dir;
    Recipes recipes(dir);
    PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr);
    const auto csv = dir / L"prices.csv";
    WriteText(csv, "Item,Größe,Price\nCafé,naïve,3.25\nTea,small,1.50\n");
    const auto result = runner.Run(recipes.Get("sheets-to-pdf"), 0, csv, {});
    ASSERT_TRUE(result.ok) << Narrow(result.error);
    EXPECT_EQ(result.output, dir / L"prices (converted).pdf");
    const auto bytes = ReadAll(result.output);
    ASSERT_TRUE(bytes.starts_with("%PDF-"));

    ReadPdf pdf(bytes);
    ASSERT_EQ(pdf.pages.size(), 1u);
    // On the user's paper, upright: three columns fit.
    const auto paper = docs::DefaultPaper();
    const auto box = pdf.pages[0].getMediaBox().getArrayAsRectangle();
    EXPECT_NEAR(box.urx - box.llx, paper.widthPt, 0.5);
    EXPECT_NEAR(box.ury - box.lly, paper.heightPt, 0.5);
    // Text set in fonts that are in the file, as Microsoft Print to PDF does.
    const auto contents = pdf.Contents(0);
    EXPECT_NE(contents.find(" Tf"), std::string::npos);
    EXPECT_TRUE(contents.find("Tj") != std::string::npos || contents.find("TJ") != std::string::npos);
    EXPECT_NE(bytes.find("/FontFile"), std::string::npos);
    EXPECT_EQ(pdf.pdf.getTrailer().getKey("/Info").getKey("/Title").getUTF8Value(), "prices");
}

TEST(LinuxSheets, PicturesArePrintedFlattenedOntoWhite)
{
    // A half-transparent red square, as a document's picture comes: encoded bytes.
    formats::Image square;
    square.width = square.height = 40;
    square.bgra.assign(40 * 40 * 4, 0);
    for (size_t i = 0; i < square.bgra.size(); i += 4)
    {
        square.bgra[i + 2] = 255;
        square.bgra[i + 3] = 128;
    }
    std::vector<uint8_t> png;
    std::wstring error;
    ASSERT_TRUE(SUCCEEDED(formats::EncodePng(square, 96, 96, png, error))) << Narrow(error);
    docs::Document doc;
    doc.images.push_back(docs::Image{ "red.png", "image/png", std::string(png.begin(), png.end()), 40, 40 });
    docs::Page page;
    page.items.push_back(docs::PageItem{ .kind = docs::ItemKind::Image, .x = 100, .y = 100, .w = 72, .h = 72, .image = 0 });
    page.items.push_back(docs::PageItem{ .kind = docs::ItemKind::Image, .x = 0, .y = 0, .w = 10, .h = 10, .image = 5 });   // none such: skipped

    std::string pdf;
    ASSERT_TRUE(docs::PrintPagesToPdf({ page }, doc, docs::PageSetup{}, false, false, L"Pictures", {}, {}, pdf, error)) << Narrow(error);
    ReadPdf read(pdf);
    ASSERT_EQ(read.pages.size(), 1u);
    const auto images = read.pages[0].getImages();
    ASSERT_EQ(images.size(), 1u);
    auto image = images.begin()->second;
    EXPECT_EQ(image.getDict().getKey("/Width").getIntValue(), 40);   // under 200 DPI for an inch: kept as it is
    EXPECT_FALSE(image.getDict().hasKey("/SMask"));                  // opaque: flattened onto white
    const auto data = image.getStreamData(qpdf_dl_all);
    ASSERT_GE(data->getSize(), 3u);
    const auto* rgb = data->getBuffer();
    EXPECT_NEAR(rgb[0], 255, 1);
    EXPECT_NEAR(rgb[1], 127, 2);   // red at half over white: pink
    EXPECT_NEAR(rgb[2], 127, 2);
}

TEST(LinuxSheets, TextIsMeasuredInPoints)
{
    std::wstring error;
    const auto measure = docs::MakeDirectWriteMeasure(error);
    ASSERT_TRUE(measure) << Narrow(error);
    const docs::FontStyle body{ .size = 10 }, big{ .size = 20 }, bold{ .size = 10, .bold = true }, mono{ .size = 10, .mono = true };
    EXPECT_EQ(measure->Width(L"", body), 0.f);
    const float hello = measure->Width(L"Hello world", body);
    EXPECT_GT(hello, 30.f);
    EXPECT_LT(hello, 80.f);
    EXPECT_NEAR(measure->Width(L"Hello world", big), 2 * hello, hello * 0.04f);
    EXPECT_GE(measure->Width(L"Hello world", bold), hello);
    EXPECT_LT(measure->Width(L"iiii", body), measure->Width(L"WWWW", body));
    EXPECT_FLOAT_EQ(measure->Width(L"iiii", mono), measure->Width(L"WWWW", mono));
    EXPECT_GT(measure->Width(L"a ", body), measure->Width(L"a", body));   // trailing spaces count
    const auto m = measure->Metrics(body);
    EXPECT_GT(m.ascent, 6.f);
    EXPECT_LT(m.ascent, 13.f);
    EXPECT_GT(m.descent, 1.f);
    EXPECT_GE(m.lineGap, 0.f);
}

TEST(LinuxSheets, PaperAndOldTextFromTheRegion)
{
    {
        Env all("LC_ALL", "C");
        EXPECT_FALSE(platform::UsesLetterPaper());   // the C locale's paper is A4
    }
    if (const locale_t us = newlocale(LC_PAPER_MASK, "en_US.UTF-8", static_cast<locale_t>(nullptr)))
    {
        freelocale(us);
        Env all("LC_ALL", "en_US.UTF-8");
        EXPECT_TRUE(platform::UsesLetterPaper());
    }
    // Windows-1252's 0x80 block, with the five it leaves out kept as they are.
    EXPECT_EQ(platform::FromAnsiCodePage("\x80\x81\x99\x9F"), std::wstring(L"€\u0081™Ÿ"));
}
