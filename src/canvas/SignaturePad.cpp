// The signature pad's window on Windows (ViewWindow.h), with the shared view (SignatureView.h) in it: over the
// picture editor, which waits while it is open.
#include "canvas/SignaturePad.h"
#include "Log.h"
#include "canvas/SignatureView.h"
#include "canvas/ViewWindow.h"

#include <commdlg.h>

#include <iterator>

namespace sd::canvas
{
    bool PickPictureFile(HWND owner, std::wstring& path)
    {
        wchar_t name[MAX_PATH * 4] = L"";
        OPENFILENAMEW ofn{ sizeof(ofn) };
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = L"Pictures\0*.png;*.jpg;*.jpeg;*.jpe;*.jfif;*.webp;*.bmp;*.gif;*.tif;*.tiff;*.heic;*.heif;*.avif;*.ico\0All files\0*.*\0";
        ofn.lpstrFile = name;
        ofn.nMaxFile = static_cast<DWORD>(std::size(name));
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (!GetOpenFileNameW(&ofn))
            return false;
        path = name;
        return true;
    }

    namespace
    {
        class SignaturePad final : public ViewWindow<ViewHost>
        {
        public:
            SignaturePad(HWND owner, bool fromPicture, std::function<void(std::shared_ptr<const Raster>, bool)> done) : m_owner(owner)
            {
                m_view = MakeSignatureView(fromPicture, std::move(done), *this);
            }

            bool Open()
            {
                if (!Create(m_view->Title(), kPadWidth, kPadHeight, kPadMinWidth, kPadMinHeight, false, m_owner))
                    return false;
                EnableWindow(m_owner, FALSE);
                Present();
                m_view->Start();
                return true;
            }

        private:
            void OnClosing() override
            {
                ViewWindow::OnClosing();
                if (m_owner)
                {
                    // Enabled before this window goes, so Windows gives the focus back to it.
                    EnableWindow(m_owner, TRUE);
                    SetForegroundWindow(m_owner);
                }
            }

            HWND m_owner = nullptr;
        };
    }

    bool OpenSignaturePad(HWND owner, bool fromPicture, std::function<void(std::shared_ptr<const Raster> ink, bool remember)> done)
    {
        auto* pad = new SignaturePad(owner, fromPicture, std::move(done));
        if (!pad->Open())
        {
            log::Error(L"signature: the pad could not be opened");
            delete pad;
            return false;
        }
        return true;   // the window deletes itself when it closes
    }
}
