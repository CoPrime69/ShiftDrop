// Every field of a file for the inspector, the same on every system: the file's own fields, then a
// picture's or the media engine's. What each system reads them with is MetadataReader.cpp (Windows:
// the file system, WIC and the property system) and platform/linux/MetadataReader.cpp.
#include "inspect/MetadataReader.h"
#include "Media.h"
#include "OutputPath.h"

namespace sd::inspect
{
    ProbeReport Probe(const FfmpegEngine& ffmpeg, const std::wstring& path, std::stop_token stop, MediaInfo* info)
    {
        std::vector<std::string> log;
        // Exits with 1 by design: no output was named. The log is what we want.
        ffmpeg.Run(ProbeArgs(path), nullptr, stop, &log);
        if (info)
            *info = ParseMediaInfo(log);
        return ParseProbeReport(log);
    }

    FileMetadata ReadMetadata(const std::wstring& path, const FfmpegEngine* ffmpeg, std::stop_token stop)
    {
        FileMetadata m;
        m.path = path;
        m.fields = FileFields(path, &m.error);
        if (!m.error.empty())
            return m;
        const auto append = [&m](std::vector<Field> more) { m.fields.insert(m.fields.end(), more.begin(), more.end()); };
        const auto ext = LowerExtension(path);
        const bool media = MediaKindOfExtension(ext) != MediaKind::None;
        if (!media && !stop.stop_requested())
            append(ImageFields(path));
        if (!stop.stop_requested())
            append(PropertyFields(path));
        if (media && !stop.stop_requested())
        {
            if (ffmpeg && ffmpeg->Available())
                append(ProbeFields(Probe(*ffmpeg, path, stop)));
            else
                m.fields.push_back(Field{ L"Media", L"Tracks", L"Not available: the media engine (engines\\ffmpeg.exe) is missing" });
        }
        return m;
    }
}
