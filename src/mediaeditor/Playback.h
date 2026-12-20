#pragma once
#include "Ffmpeg.h"
#include "mediaeditor/MediaTools.h"
#include "mediaeditor/Timeline.h"
#include "platform/AudioOutput.h"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>

// Listening in the editor: ffmpeg decodes the part to play (through the tool's filter, so Bleep and
// Channels can be heard before they are applied) in short chunks on a worker thread, and the
// PC's sound (AudioOutput.h) plays them back to back. Without a sound device (or for a silent video) a clock moves the playhead
// instead, so playback still works as a preview.
namespace sd::mediatools
{
    class Playback
    {
    public:
        static constexpr int kRate = 48000;   // stereo s16 at this rate, whatever the source

        // The filter for one chunk [start, end) of the source: an -af chain, or a -filter_complex graph
        // ([0:a] in, [out] out) when `complex` is set. Called on the worker thread.
        struct Filter
        {
            std::wstring graph;
            bool complex = false;
        };
        using FilterFn = std::function<Filter(TimeRange chunk)>;

        Playback(std::shared_ptr<const FfmpegEngine> ffmpeg, const TempFolder* temp);
        ~Playback();
        Playback(const Playback&) = delete;
        Playback& operator=(const Playback&) = delete;

        // Plays `range` of `path` (stops what was playing). `rate` is how fast the source moves per
        // second heard (2 for a 2x speed preview). `withSound` false = the clock only.
        void Play(const std::wstring& path, TimeRange range, FilterFn filter, double rate, bool withSound);
        void Stop();
        bool Playing() const { return m_playing; }
        // The source time being heard now (moves while playing; stays put after Stop).
        int64_t PositionUs() const;
        // True once the range has been played through (the caller then stops).
        bool AtEnd() const;
        bool HasDevice() const { return m_output != nullptr; }

    private:
        struct Request
        {
            std::wstring path;
            TimeRange range;
            FilterFn filter;
            double rate = 1;
            uint64_t generation = 0;
        };
        void Worker(std::stop_token stop);
        void Submit(std::vector<int16_t> pcm, uint64_t generation);
        uint64_t PlayedFrames() const;   // since the current Play

        std::shared_ptr<const FfmpegEngine> m_ffmpeg;
        const TempFolder* m_temp;

        std::unique_ptr<platform::AudioOutput> m_output;   // null without a sound device

        mutable std::mutex m_lock;
        std::condition_variable_any m_wake;
        Request m_request;                    // the newest Play
        std::stop_source m_cancel;            // stops the chunk being decoded for an old request
        uint64_t m_generation = 0;
        uint64_t m_submittedFrames = 0;
        uint64_t m_baseFrames = 0;            // the output's Played() when this Play started
        bool m_started = false;               // the output is running
        bool m_decodedAll = false;            // the worker has submitted the whole range

        bool m_playing = false;
        bool m_withSound = false;
        TimeRange m_range;
        double m_rate = 1;
        int64_t m_stoppedAt = 0;
        std::chrono::steady_clock::time_point m_clockStart;

        std::jthread m_thread;   // last: joined first
    };
}
