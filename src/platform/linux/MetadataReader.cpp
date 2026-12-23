// The Linux side of inspect/MetadataReader.h, where Windows asks the file system, WIC and the property
// system (inspect/MetadataReader.cpp): the file's facts from statx, its type as the desktop names it
// (GIO), and a picture's size and resolution from the image pipeline's decoders, with every EXIF, GPS,
// XMP, IPTC and PNG text field from ShiftDrop's own parser (metadata/Metadata.h), under the same groups
// and EXIF names as on Windows.
#include "inspect/MetadataReader.h"
#include "FormatText.h"
#include "OutputPath.h"
#include "Strings.h"
#include "Utf.h"
#include "metadata/Metadata.h"
#include "platform/linux/ImageCodecs.h"

#include <fcntl.h>
#include <gio/gio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>
#include <filesystem>
#include <format>

namespace sd::inspect
{
    namespace
    {
        void Add(std::vector<Field>& out, const std::wstring& group, const std::wstring& name, const std::wstring& value)
        {
            if (!value.empty())
                out.push_back(Field{ group, name, value });
        }

        // Local time, as Windows' inspector shows it.
        std::wstring TimeText(const statx_timestamp& t)
        {
            const std::time_t seconds = static_cast<std::time_t>(t.tv_sec);
            std::tm local{};
            if (!localtime_r(&seconds, &local))
                return {};
            return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                               local.tm_min, local.tm_sec);
        }

        // "exif.gps.2" -> EXIF GPS, GPSLatitude; "png.text.Comment" -> PNG text, Comment.
        void AddMetadataField(std::vector<Field>& out, const metadata::Field& f)
        {
            const std::string_view key(f.key);
            const auto tagOf = [&](std::string_view rest) -> int {
                unsigned tag = 0;
                for (const char c : rest)
                {
                    if (c < '0' || c > '9')
                        return -1;
                    tag = tag * 10 + static_cast<unsigned>(c - '0');
                }
                return rest.empty() ? -1 : static_cast<int>(tag);
            };
            if (key.starts_with("exif.gps."))
            {
                const int tag = tagOf(key.substr(9));
                Add(out, L"EXIF GPS", tag >= 0 ? ExifTagName(static_cast<unsigned>(tag), true) : f.name, f.value);
            }
            else if (key.starts_with("exif."))
            {
                const auto dot = key.find('.', 5);
                const int tag = dot == std::string_view::npos ? -1 : tagOf(key.substr(dot + 1));
                Add(out, L"EXIF", tag >= 0 ? ExifTagName(static_cast<unsigned>(tag), false) : f.name, f.value);
            }
            else if (key == "xmp")
                Add(out, L"XMP", f.name, f.value);
            else if (key.starts_with("iptc."))
                Add(out, L"IPTC", f.name, f.value);
            else if (key.starts_with("png.text."))
                Add(out, L"PNG text", Widen(key.substr(9)), f.value);
            else
                Add(out, L"Other properties", f.name, f.value);
        }
    }

    std::vector<Field> FileFields(const std::wstring& path, std::wstring* error)
    {
        std::vector<Field> f;
        struct statx st{};
        if (statx(AT_FDCWD, Narrow(path).c_str(), 0, STATX_BASIC_STATS | STATX_BTIME, &st) != 0)
        {
            if (error)
                *error = std::format(L"Could not read the file (error {})", errno);
            return f;
        }
        const std::filesystem::path p(path);
        const bool folder = S_ISDIR(st.stx_mode);
        Add(f, L"File", L"Name", p.filename().wstring());
        Add(f, L"File", L"Folder", p.parent_path().wstring());
        if (!folder)
            Add(f, L"File", L"Size", ExactSizeText(st.stx_size));
        if (st.stx_mask & STATX_BTIME)   // where the file system keeps it
            Add(f, L"File", L"Created", TimeText(st.stx_btime));
        Add(f, L"File", L"Modified", TimeText(st.stx_mtime));
        Add(f, L"File", L"Accessed", TimeText(st.stx_atime));
        std::vector<std::wstring> attrs;
        if (folder)
            attrs.push_back(L"Folder");
        if (access(Narrow(path).c_str(), W_OK) != 0)
            attrs.push_back(L"Read-only");
        if (p.filename().wstring().starts_with(L"."))
            attrs.push_back(L"Hidden");
        std::wstring joined;
        for (const auto& a : attrs)
            joined += (joined.empty() ? L"" : L", ") + a;
        Add(f, L"File", L"Attributes", joined.empty() ? L"Normal" : joined);
        return f;
    }

    std::vector<Field> PropertyFields(const std::wstring& path)
    {
        // Linux has no property system: the file's type, as the desktop names it ("JPEG image").
        std::vector<Field> f;
        GFile* file = g_file_new_for_path(Narrow(path).c_str());
        if (GFileInfo* info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE, G_FILE_QUERY_INFO_NONE, nullptr, nullptr))
        {
            if (const char* type = g_file_info_get_content_type(info))
            {
                gchar* description = g_content_type_get_description(type);
                Add(f, L"File", L"Type", Widen(description ? description : type));
                g_free(description);
            }
            g_object_unref(info);
        }
        g_object_unref(file);
        return f;
    }

    std::vector<Field> ImageFields(const std::wstring& path)
    {
        std::vector<Field> f;
        formats::Decoded decoded;
        std::wstring error;
        if (FAILED(formats::DecodeFile(path, decoded, error)) || decoded.image.Empty())
            return f;
        const auto ext = LowerExtension(path);
        for (const auto& reader : formats::ImageReaders())
            if (HasExtToken(reader.extensions, ext))
            {
                Add(f, L"Image", L"Decoder", reader.name);
                break;
            }
        const uint32_t w = decoded.width ? decoded.width : decoded.image.width, h = decoded.height ? decoded.height : decoded.image.height;
        Add(f, L"Image", L"Dimensions", std::format(L"{} × {} pixels", w, h));
        if (decoded.dpiX > 0)
            Add(f, L"Image", L"Resolution",
                decoded.dpiX == decoded.dpiY ? std::format(L"{:g} DPI", decoded.dpiX) : std::format(L"{:g} × {:g} DPI", decoded.dpiX, decoded.dpiY));
        for (const auto& field : metadata::ReadMetadata(path).fields)
            AddMetadataField(f, field);
        return f;
    }
}
