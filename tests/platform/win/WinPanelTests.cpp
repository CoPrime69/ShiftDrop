// The drag picture over the wheel (DropTarget.h, DropDescription.h): what Explorer's drag helper is told,
// and the Settings that only Windows has. The panel's layout is in PanelTests.cpp.
#include "DropDescription.h"
#include "DropTarget.h"
#include "FileActions.h"
#include "Settings.h"
#include "TestUtil.h"

#include <shlobj.h>
#include <wrl/implements.h>

#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <optional>

using namespace sd;
using namespace sd::test;
using Microsoft::WRL::ComPtr;

namespace
{
    // ---- Drag picture over the wheel --------------------------------------------------------------

    // A drag's data object: formats held as HGLOBAL bytes, as Explorer's is.
    class FakeData final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDataObject>
    {
    public:
        void Put(CLIPFORMAT format, const void* bytes, size_t size)
        {
            m_formats[format].assign(static_cast<const BYTE*>(bytes), static_cast<const BYTE*>(bytes) + size);
        }
        bool Has(CLIPFORMAT format) const { return m_formats.contains(format); }
        const std::vector<BYTE>& Bytes(CLIPFORMAT format) { return m_formats[format]; }

        STDMETHODIMP GetData(FORMATETC* fmt, STGMEDIUM* medium) override
        {
            *medium = {};
            const auto it = m_formats.find(fmt->cfFormat);
            if (it == m_formats.end() || !(fmt->tymed & TYMED_HGLOBAL))
                return DV_E_FORMATETC;
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = GlobalAlloc(GMEM_MOVEABLE, std::max<size_t>(it->second.size(), 1));
            memcpy(GlobalLock(medium->hGlobal), it->second.data(), it->second.size());
            GlobalUnlock(medium->hGlobal);
            return S_OK;
        }
        STDMETHODIMP QueryGetData(FORMATETC* fmt) override { return m_formats.contains(fmt->cfFormat) ? S_OK : DV_E_FORMATETC; }
        STDMETHODIMP SetData(FORMATETC* fmt, STGMEDIUM* medium, BOOL release) override
        {
            if (medium->tymed != TYMED_HGLOBAL)
                return DV_E_TYMED;
            const void* bytes = GlobalLock(medium->hGlobal);
            Put(fmt->cfFormat, bytes, GlobalSize(medium->hGlobal));
            GlobalUnlock(medium->hGlobal);
            if (release)
                ReleaseStgMedium(medium);
            return S_OK;
        }
        STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
        STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override
        {
            out->ptd = nullptr;
            return E_NOTIMPL;
        }
        STDMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC**) override { return E_NOTIMPL; }
        STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
        STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
        STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

    private:
        std::map<CLIPFORMAT, std::vector<BYTE>> m_formats;
    };

    CLIPFORMAT Format(const wchar_t* name) { return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(name)); }

    ComPtr<FakeData> FileDrag(const std::vector<std::wstring>& files)
    {
        auto data = Microsoft::WRL::Make<FakeData>();
        auto drop = MakeDropFiles(files);
        data->Put(CF_HDROP, GlobalLock(drop.get()), GlobalSize(drop.get()));
        GlobalUnlock(drop.get());
        return data;
    }

    // A picture dragged out of a browser: a name and contents, no path.
    ComPtr<FakeData> BrowserDrag(const std::wstring& name)
    {
        auto data = Microsoft::WRL::Make<FakeData>();
        FILEGROUPDESCRIPTORW group{};
        group.cItems = 1;
        group.fgd[0].dwFlags = FD_FILESIZE;
        group.fgd[0].nFileSizeLow = 4;
        wcsncpy_s(group.fgd[0].cFileName, MAX_PATH, name.c_str(), _TRUNCATE);
        data->Put(Format(CFSTR_FILEDESCRIPTORW), &group, sizeof(group));
        return data;
    }

    // What the drop target tells the shell's drag-image helper.
    class FakeHelper final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDropTargetHelper>
    {
    public:
        STDMETHODIMP DragEnter(HWND target, IDataObject* data, POINT* pt, DWORD effect) override
        {
            calls += L"enter ";
            hwnd = target;
            seen = data;
            last = *pt;
            lastEffect = effect;
            return S_OK;
        }
        STDMETHODIMP DragLeave() override
        {
            calls += L"leave ";
            return S_OK;
        }
        STDMETHODIMP DragOver(POINT* pt, DWORD effect) override
        {
            calls += L"over ";
            last = *pt;
            lastEffect = effect;
            return S_OK;
        }
        STDMETHODIMP Drop(IDataObject* data, POINT* pt, DWORD effect) override
        {
            calls += L"drop ";
            seen = data;
            last = *pt;
            lastEffect = effect;
            return S_OK;
        }
        STDMETHODIMP Show(BOOL) override { return S_OK; }

        std::wstring calls;
        HWND hwnd = nullptr;
        IDataObject* seen = nullptr;
        POINT last{};
        DWORD lastEffect = 0;
    };

    // The wheel's side: takes any files, answers COPY.
    struct FakeWheel final : IDropSink
    {
        bool OnDragEnter(const std::vector<std::wstring>& f, POINT) override
        {
            entered = f;
            return !f.empty();
        }
        DWORD OnDragOver(POINT, DWORD allowed) override { return SafeEffect(allowed); }
        void OnDragLeave() override { ++left; }
        void OnDrop(const std::vector<std::wstring>& f, POINT) override { dropped = f; }
        void OnDragPicture(const RECT* r) override
        {
            pictures += 1;
            picture = r ? std::optional<RECT>(*r) : std::nullopt;
        }

        std::vector<std::wstring> entered, dropped;
        int left = 0;
        int pictures = 0;
        std::optional<RECT> picture;
    };

    // "DragImageBits" as the drag-source helper stores it: an SHDRAGIMAGE (size, the cursor's spot,
    // the bitmap handle, the colour key), then the pixels.
    void PutDragImage(FakeData& data, LONG w, LONG h, LONG x, LONG y)
    {
        struct
        {
            SIZE size;
            POINT offset;
            UINT64 bitmap;
            COLORREF key;
        } image{ { w, h }, { x, y }, 0, 0 };
        data.Put(Format(L"DragImageBits"), &image, sizeof(image));
    }

    bool SameRect(const std::optional<RECT>& r, LONG l, LONG t, LONG right, LONG b)
    {
        return r && r->left == l && r->top == t && r->right == right && r->bottom == b;
    }

    // The badge the data object carries (CFSTR_DROPDESCRIPTION), or -1 for none.
    int Badge(FakeData& data, std::wstring* message = nullptr)
    {
        const auto format = Format(CFSTR_DROPDESCRIPTION);
        if (!data.Has(format) || data.Bytes(format).size() < sizeof(DROPDESCRIPTION))
            return -1;
        DROPDESCRIPTION d{};
        memcpy(&d, data.Bytes(format).data(), sizeof(d));
        if (message)
            *message = d.szMessage;
        return d.type;
    }

    const HWND kWheel = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(0x1234));   // only passed on to the helper
}

TEST(DragPicture, HelperFollowsTheWheelWithNoCopyBadge)
{
    FakeWheel wheel;
    auto helper = Microsoft::WRL::Make<FakeHelper>();
    auto target = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, helper);
    auto data = FileDrag({ L"C:\\photos\\holiday.jpg" });

    DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
    ASSERT_EQ(target->DragEnter(data.Get(), 0, POINTL{ 300, 200 }, &effect), S_OK);
    EXPECT_EQ(effect, static_cast<DWORD>(DROPEFFECT_COPY));
    EXPECT_EQ(helper->hwnd, kWheel);   // the picture is drawn over the wheel's window
    EXPECT_EQ(helper->seen, data.Get());
    EXPECT_EQ(helper->last.x, 300);
    EXPECT_EQ(helper->lastEffect, static_cast<DWORD>(DROPEFFECT_COPY));
    std::wstring message = L"x";
    EXPECT_EQ(Badge(*data.Get(), &message), DROPIMAGE_NOIMAGE);   // picture yes, "+ Copy" no
    EXPECT_EQ(message, L"");

    effect = DROPEFFECT_COPY;
    target->DragOver(0, POINTL{ 320, 210 }, &effect);
    EXPECT_EQ(helper->last.x, 320);
    EXPECT_EQ(helper->last.y, 210);
    EXPECT_EQ(Badge(*data.Get()), DROPIMAGE_NOIMAGE);

    // Off the wheel: the helper lets go and other windows get their usual badge back.
    target->DragLeave();
    EXPECT_EQ(helper->calls, L"enter over leave ");
    EXPECT_EQ(Badge(*data.Get()), DROPIMAGE_INVALID);
    EXPECT_EQ(wheel.left, 1);
}

TEST(DragPicture, DropIsHandedToTheHelperToo)
{
    FakeWheel wheel;
    auto helper = Microsoft::WRL::Make<FakeHelper>();
    auto target = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, helper);
    auto data = FileDrag({ L"C:\\a.png", L"C:\\b.png" });
    DWORD effect = DROPEFFECT_COPY;
    target->DragEnter(data.Get(), 0, POINTL{ 10, 10 }, &effect);
    effect = DROPEFFECT_COPY;
    target->Drop(data.Get(), 0, POINTL{ 40, 50 }, &effect);
    EXPECT_EQ(helper->calls, L"enter drop ");
    EXPECT_EQ(helper->last.y, 50);
    EXPECT_EQ(wheel.dropped, (std::vector<std::wstring>{ L"C:\\a.png", L"C:\\b.png" }));
}

TEST(DragPicture, BrowserDragsGetTheirPictureToo)
{
    // A picture dragged off a web page has no path; the helper still gets the drag, so the
    // browser's own picture of it shows over the wheel.
    FakeWheel wheel;
    auto helper = Microsoft::WRL::Make<FakeHelper>();
    auto target = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, helper);
    auto data = BrowserDrag(L"cat.webp");
    DWORD effect = DROPEFFECT_COPY;
    target->DragEnter(data.Get(), 0, POINTL{ 5, 5 }, &effect);
    ASSERT_EQ(wheel.entered.size(), 1u);
    EXPECT_EQ(helper->seen, data.Get());
    EXPECT_EQ(helper->hwnd, kWheel);
    EXPECT_EQ(Badge(*data.Get()), DROPIMAGE_NOIMAGE);
    target->DragLeave();
    EXPECT_EQ(Badge(*data.Get()), DROPIMAGE_INVALID);
}

TEST(DragPicture, NoHelperStillWorks)
{
    FakeWheel wheel;
    auto target = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, nullptr);
    auto data = FileDrag({ L"C:\\a.png" });
    DWORD effect = DROPEFFECT_COPY;
    EXPECT_EQ(target->DragEnter(data.Get(), 0, POINTL{ 1, 1 }, &effect), S_OK);
    EXPECT_EQ(effect, static_cast<DWORD>(DROPEFFECT_COPY));
    target->DragLeave();
    EXPECT_EQ(Badge(*data.Get()), DROPIMAGE_INVALID);
}

TEST(DragPicture, ReadsTheDragWindow)
{
    const auto format = Format(L"DragWindow");
    auto data = Microsoft::WRL::Make<FakeData>();
    EXPECT_EQ(DragImageWindow(data.Get()), nullptr);   // no picture
    const DWORD desktop = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(GetDesktopWindow()));
    data->Put(format, &desktop, sizeof(desktop));
    EXPECT_EQ(DragImageWindow(data.Get()), GetDesktopWindow());
    const DWORD gone = 0x7FFFFFF0;   // not a window
    data->Put(format, &gone, sizeof(gone));
    EXPECT_EQ(DragImageWindow(data.Get()), nullptr);
    data->Put(format, "x", 1);   // too short
    EXPECT_EQ(DragImageWindow(data.Get()), nullptr);
    EXPECT_EQ(DragImageWindow(nullptr), nullptr);
}

TEST(DragPicture, ReadsWhereThePictureIs)
{
    auto data = Microsoft::WRL::Make<FakeData>();
    EXPECT_FALSE(DragImageRect(data.Get(), POINT{ 500, 400 }));   // no picture
    // A 96 x 80 picture held 40 px from its left and 30 from its top: around the cursor.
    PutDragImage(*data.Get(), 96, 80, 40, 30);
    EXPECT_TRUE(SameRect(DragImageRect(data.Get(), POINT{ 500, 400 }), -40, -30, 56, 50));
    // Sizes no picture has, or a cursor off the picture, are not trusted.
    PutDragImage(*data.Get(), 0, 80, 0, 0);
    EXPECT_FALSE(DragImageRect(data.Get(), POINT{}));
    PutDragImage(*data.Get(), 96, 80000, 10, 10);
    EXPECT_FALSE(DragImageRect(data.Get(), POINT{}));
    PutDragImage(*data.Get(), 96, 80, 200, 10);
    EXPECT_FALSE(DragImageRect(data.Get(), POINT{}));
    data->Put(Format(L"DragImageBits"), "abc", 3);   // too short
    EXPECT_FALSE(DragImageRect(data.Get(), POINT{}));
    EXPECT_FALSE(DragImageRect(nullptr, POINT{}));
}

TEST(DragPicture, TheWheelLearnsWhereThePictureIs)
{
    FakeWheel wheel;
    auto helper = Microsoft::WRL::Make<FakeHelper>();
    auto target = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, helper);
    auto data = FileDrag({ L"C:\\photos\\holiday.jpg" });
    PutDragImage(*data.Get(), 100, 100, 50, 60);
    DWORD effect = DROPEFFECT_COPY;
    target->DragEnter(data.Get(), 0, POINTL{ 300, 200 }, &effect);
    EXPECT_EQ(wheel.pictures, 1);
    EXPECT_TRUE(SameRect(wheel.picture, -50, -60, 50, 40));
    target->DragLeave();

    // No picture (or no helper to show one): the wheel is told so.
    auto plain = FileDrag({ L"C:\\a.png" });
    target->DragEnter(plain.Get(), 0, POINTL{ 1, 1 }, &effect);
    EXPECT_EQ(wheel.pictures, 2);
    EXPECT_FALSE(wheel.picture);
    target->DragLeave();
    auto bare = Microsoft::WRL::Make<DropTarget>(kWheel, &wheel, nullptr);
    bare->DragEnter(data.Get(), 0, POINTL{ 1, 1 }, &effect);
    EXPECT_FALSE(wheel.picture);
    bare->DragLeave();
}

TEST(DragPicture, OurWindowsGoBelowThePicture)
{
    // The picture's window exists first; the wheel opens later, topmost, above it.
    const auto make = [] {
        return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -200, -200, 10, 10, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    };
    const HWND picture = make();
    ASSERT_NE(picture, nullptr);
    ShowWindow(picture, SW_SHOWNOACTIVATE);
    const HWND wheel = make();
    ASSERT_NE(wheel, nullptr);
    ShowWindow(wheel, SW_SHOWNOACTIVATE);
    SetWindowPos(wheel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    EXPECT_EQ(KeepDragImageOnTop(picture), 1);
    EXPECT_EQ(GetWindow(picture, GW_HWNDNEXT), wheel);   // just below the picture
    EXPECT_NE(GetWindowLongPtrW(wheel, GWL_EXSTYLE) & WS_EX_TOPMOST, 0);   // and still topmost
    EXPECT_EQ(KeepDragImageOnTop(picture), 0);   // nothing left to move
    EXPECT_EQ(KeepDragImageOnTop(nullptr), 0);

    DestroyWindow(wheel);
    DestroyWindow(picture);
}
