// The Linux side of platform/RichText.h, and docs/Rtf.h's readers until Linux has an RTF reader: RTF
// and RTFD documents are dimmed on the wheel with the reason. Windows reads them with RichEdit.
#include "docs/Rtf.h"
#include "platform/RichText.h"

namespace sd
{
    namespace platform
    {
        bool CanReadRichText(std::wstring* why)
        {
            if (why)
                *why = L"RTF documents can't be read on Linux yet";
            return false;
        }
    }

    namespace docs
    {
        bool ReadRtf(std::string_view, const std::wstring&, Document&, std::wstring& error)
        {
            platform::CanReadRichText(&error);
            return false;
        }

        bool ReadRtfd(const std::wstring&, Document&, std::wstring& error)
        {
            platform::CanReadRichText(&error);
            return false;
        }
    }
}
