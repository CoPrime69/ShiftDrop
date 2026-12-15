// formats/Frames.h on Linux, for now: a GIF or a TIFF is converted as its first frame, as one picture
// (agreed on #96 for PR 2a). Every frame comes later, built on formats/Frames.cpp itself.
#include "formats/Frames.h"

namespace sd::formats
{
    uint32_t FrameCount(const std::wstring&)
    {
        return 1;   // PipelineRunner then runs the plain image pipeline, which reads the first frame
    }

    ItemResult ConvertFrames(const Recipe&, const ImageFormatInfo&, HistoryStore*, int64_t, const std::wstring&, std::stop_token,
                             const std::function<void(double)>&)
    {
        // Not reached while FrameCount says 1.
        ItemResult result;
        result.error = L"converting every frame isn't on Linux yet";
        return result;
    }
}
