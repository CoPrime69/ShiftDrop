// platform/AudioOutput.h in a build without PipeWire: the editor moves its playhead without sound.
#include "platform/AudioOutput.h"
#include "Log.h"

namespace sd::platform
{
    std::unique_ptr<AudioOutput> OpenAudioOutput(int)
    {
        log::Info(L"media editor: this build has no sound");
        return nullptr;
    }
}
