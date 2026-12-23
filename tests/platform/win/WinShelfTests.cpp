// The Float shelf's cases that need Windows: the shell's drag data, the clipboard's picture, and paths as
// NTFS compares them. The rest are in tests/ShelfTests.cpp and tests/ShelfCoreTests.cpp.
#include "FileActions.h"
#include "TestUtil.h"
#include "Utf.h"
#include "PlatformTestUtil.h"
#include "shelf/Carry.h"
#include "shelf/ShelfStore.h"

#include <shellapi.h>
#include <shlobj.h>

using namespace sd;
using namespace sd::shelf;
using namespace sd::test;

namespace
{
    std::vector<std::wstring> FilesIn(HGLOBAL block)
    {
        std::vector<std::wstring> files;
        auto* locked = GlobalLock(block);
        const auto drop = static_cast<HDROP>(locked);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
            DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size() + 1));
            files.push_back(path);
        }
        GlobalUnlock(block);
        return files;
    }
}

TEST(WinShelf, DropFilesBlockListsEveryPath)
{
    const std::vector<std::wstring> files = { L"C:\\a b\\one.png", L"D:\\\u00fcber\\two.mp4" };
    const auto block = MakeDropFiles(files);
    ASSERT_TRUE(block);
    EXPECT_EQ(FilesIn(block.get()), files);
}

namespace
{
    std::vector<std::wstring> DraggedFiles(const std::vector<std::wstring>& files)
    {
        const auto data = MakeFilesDataObject(files);
        if (!data)
            return {};
        FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM medium{};
        if (data->GetData(&fmt, &medium) != S_OK)
            return {};
        auto got = FilesIn(medium.hGlobal);
        ReleaseStgMedium(&medium);
        return got;
    }

    void ExpectSamePaths(const std::vector<std::wstring>& got, const std::vector<std::wstring>& want)
    {
        ASSERT_EQ(got.size(), want.size());
        for (size_t i = 0; i < got.size(); ++i)
            EXPECT_TRUE(SamePath(got[i], want[i])) << Narrow(got[i]);
    }
}

TEST(WinShelf, DragDataCarriesTheFiles)
{
    TempDir dir;
    std::filesystem::create_directories(dir.path() / L"sub");
    const std::vector<std::wstring> together = { dir / L"one.txt", dir / L"two.txt" };
    const std::vector<std::wstring> apart = { dir / L"one.txt", dir / L"sub\\three.txt" };
    for (const auto& f : { together[0], together[1], apart[1] })
        WriteText(f, "x");

    ExpectSamePaths(DraggedFiles(together), together);
    // Files from two folders. Wine has no SHCreateDataObject and its desktop data object names such
    // files wrongly, so there only the count is checked; Windows (CI) checks the paths.
    Microsoft::WRL::ComPtr<IDataObject> probe;
    if (SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&probe)) == E_NOTIMPL)
        EXPECT_EQ(DraggedFiles(apart).size(), 2u);
    else
        ExpectSamePaths(DraggedFiles(apart), apart);
    // Nothing that exists: no data object.
    EXPECT_FALSE(MakeFilesDataObject({}));
    EXPECT_FALSE(MakeFilesDataObject({ dir / L"nope\\missing.txt" }));
}

TEST(WinShelf, ClipboardPictureIsFlattenedOnWhite)
{
    TempDir dir;
    const auto png = dir / L"pic.png";
    ASSERT_EQ(WritePng(png, 8, 4), S_OK);   // left half transparent
    EXPECT_TRUE(IsClipboardImage(png));
    EXPECT_TRUE(IsClipboardImage(L"C:\\x.JPEG"));
    EXPECT_FALSE(IsClipboardImage(L"C:\\x.mp4"));
    ClipboardImage image;
    std::wstring error;
    ASSERT_EQ(MakeClipboardImage(png, image, error), S_OK) << Narrow(error);
    EXPECT_EQ(image.width, 8u);
    EXPECT_EQ(image.height, 4u);
    ASSERT_GT(image.png.size(), 8u);
    EXPECT_EQ(image.png[1], 'P');   // \x89PNG
    ASSERT_EQ(image.dib.size(), sizeof(BITMAPINFOHEADER) + 8u * 4u * 4u);
    BITMAPINFOHEADER header{};
    memcpy(&header, image.dib.data(), sizeof(header));
    EXPECT_EQ(header.biWidth, 8);
    EXPECT_EQ(header.biHeight, 4);   // bottom-up
    EXPECT_EQ(header.biBitCount, 32);
    const uint8_t* px = image.dib.data() + sizeof(header);
    // A transparent pixel (left half) is white; an opaque one keeps its colour (red channel 128).
    EXPECT_EQ(px[0], 255);
    EXPECT_EQ(px[1], 255);
    EXPECT_EQ(px[2], 255);
    EXPECT_EQ(px[3], 255);
    EXPECT_EQ(px[7 * 4 + 2], 128);

    EXPECT_TRUE(FAILED(MakeClipboardImage(dir / L"missing.png", image, error)));
}

TEST(WinShelf, FloatIsAFileActionOnTheAltWheel)
{
    TempDir dir;
    Recipes recipes(dir);
    const auto& f = recipes.Get("float");
    EXPECT_EQ(f.ring, "files");
    EXPECT_TRUE(f.IsFileAction());
    EXPECT_EQ(f.icon, 0xE718);
    EXPECT_NE(recipes.registry.Find("file.float"), nullptr);
}

TEST(WinShelf, InstantActionReachesTheShelf)
{
    std::vector<std::wstring> got;
    SetInstantFileAction("file.float", [&](const std::vector<std::wstring>& files, HWND) {
        got = files;
        return FileActionResult{ true, L"on the shelf" };
    });
    const auto r = RunInstantFileAction("file.float", { L"C:\\a.png" }, nullptr);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.message, L"on the shelf");
    EXPECT_EQ(got.size(), 1u);
    SetInstantFileAction("file.float", nullptr);   // the shelf is gone: the slice says so
    EXPECT_FALSE(RunInstantFileAction("file.float", { L"C:\\a.png" }, nullptr).ok);
}

TEST(WinShelf, PathsIgnoreCaseAndTakeEitherSlash)
{
    EXPECT_TRUE(SamePath(L"C:\\Dir\\File.TXT", L"c:/dir/file.txt"));
    EXPECT_FALSE(SamePath(L"C:\\dir\\file.txt", L"C:\\dir\\file.txt2"));

    std::vector<std::wstring> items = { L"C:\\a.png", L"C:\\b.png" };
    // c is new; B.PNG (other case) and c:/a.png (other slash) are already there and move up.
    EXPECT_EQ(AddToTop(items, { L"C:\\c.png", L"C:\\B.PNG", L"c:/a.png", L"C:\\c.png" }), 1u);
    EXPECT_EQ(items, (std::vector<std::wstring>{ L"C:\\c.png", L"C:\\B.PNG", L"c:/a.png" }));

    std::vector<std::wstring> pinned = { L"C:\\b.png", L"C:\\a.png" };
    EXPECT_TRUE(SetPinned(pinned, L"c:/A.PNG", true));   // the same file: still once, where it was
    EXPECT_EQ(pinned, (std::vector<std::wstring>{ L"C:\\b.png", L"C:\\a.png" }));
    EXPECT_TRUE(IsPinned(pinned, L"c:\\a.png"));
    EXPECT_FALSE(SetPinned(pinned, L"C:\\A.png", false));
    EXPECT_EQ(pinned, (std::vector<std::wstring>{ L"C:\\b.png" }));

    EXPECT_EQ(RecentList({ L"C:\\1.png", L"c:\\1.PNG", L"C:\\2.png" }, {}, 5), (std::vector<std::wstring>{ L"C:\\1.png", L"C:\\2.png" }));
    EXPECT_FALSE(OpenFiles({}));   // nothing to open: no shell call
}
