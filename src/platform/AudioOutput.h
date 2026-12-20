#pragma once
#include <cstdint>
#include <memory>
#include <vector>

// The PC's sound, for listening in the video and audio editor (mediaeditor/Playback.h): stereo 16-bit sound
// in pieces that are played back to back. One thread at a time.
namespace sd::platform
{
    class AudioOutput
    {
    public:
        virtual ~AudioOutput() = default;
        virtual bool Submit(std::vector<int16_t> pcm) = 0;   // to be played after what is waiting
        virtual void Start() = 0;
        virtual void Stop() = 0;                             // what is waiting is dropped
        virtual uint64_t Played() const = 0;                 // frames, since it was opened
    };
    // At `rate` frames a second. Null, with the reason in the log, when this PC has no sound to play with.
    std::unique_ptr<AudioOutput> OpenAudioOutput(int rate);
}
