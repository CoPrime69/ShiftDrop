#pragma once
#include "MediaTestUtil.h"

#include <atomic>
#include <chrono>
#include <thread>

#include <wil/resource.h>

// Shared by the media and the sandbox tests: a conversion stopped half way, in the media sandbox or not.
namespace sd::test
{
    // Starts a long to-webm conversion (in the media sandbox when `sandboxed`), stops it once ffmpeg
    // reports progress, and checks that nothing is left: no output and no staging file.
    inline void ExpectCancelLeavesNothing(const std::shared_ptr<const FfmpegEngine>& engine, const TempDir& dir, bool sandboxed = false)
    {
        Recipes recipes(dir);
        // Long enough that it is still running when the stop comes.
        const auto source = dir / L"long.avi";
        std::stop_source never;
        ASSERT_TRUE(engine->Run({ L"-hide_banner", L"-nostdin", L"-f", L"lavfi", L"-i", L"testsrc=s=640x360:r=30:d=60", L"-c:v", L"mpeg4",
                                  L"-q:v", L"31", L"-y", L"-f", L"avi", source }, nullptr, never.get_token()).ok);
        sandbox::SetMediaSandbox(sandboxed);
        const auto restore = wil::scope_exit([] { sandbox::SetMediaSandbox(false); });
        const PipelineRunner runner(std::make_shared<const ImageCodecs>(), nullptr, engine);
        std::stop_source stop;
        std::atomic<bool> started{ false };
        std::jthread canceller([&](std::stop_token own) {   // `own` ends the wait if Run returns first
            while (!started && !own.stop_requested())
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            stop.request_stop();
        });
        const auto r = runner.Run(recipes.Get("to-webm"), 0, source, stop.get_token(), [&](double) { started = true; });
        EXPECT_FALSE(r.ok);
        EXPECT_TRUE(r.skipped) << Narrow(r.error);
        EXPECT_EQ(CountFiles(dir, L".sdpart"), 0u);
        EXPECT_EQ(CountFiles(dir, L".webm"), 0u);
    }
}
