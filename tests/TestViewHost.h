#pragma once
// A window that isn't there, for the tests of a view (canvas/EditorView.h): it keeps what is posted to it until
// the test runs it, and takes the view with it when it closes, as the real ones do. `Host` is what the view
// takes a window for; the test's own adds what that asks besides.
#include "CountingPainter.h"
#include "canvas/EditorView.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sd::test
{
    template <class Host>
    class TestViewHost : public Host
    {
    public:
        Painter& ViewPainter() override { return m_painter; }
        const theme::EditorPalette& Colours() const override { return m_colours; }
        float Scale() const override { return 1.f; }
        void SetTitle(const std::wstring& title) override { this->title = title; }
        void Redraw() override {}
        typename Host::Poster Post() override
        {
            return [posted = m_posted](std::function<void()> run) {
                const std::scoped_lock lock(posted->lock);
                posted->waiting.push_back(std::move(run));
            };
        }
        void Close() override
        {
            m_view->Closing();
            m_view.reset();
        }
        void Capture(bool) override {}
        bool PickImage(std::wstring&) override { return false; }

        bool Open() const { return m_view != nullptr; }
        bool Says(const std::wstring& text)
        {
            m_painter.texts.clear();
            m_view->Paint(m_size);
            EXPECT_EQ(m_painter.depth, 0);
            return m_painter.Wrote(text);
        }
        // Does what was posted, until `done`.
        void RunUntil(const std::function<bool()>& done)
        {
            for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30); !done();)
            {
                ASSERT_LT(std::chrono::steady_clock::now(), until);
                std::vector<std::function<void()>> now;
                {
                    const std::scoped_lock lock(m_posted->lock);
                    now.swap(m_posted->waiting);
                }
                for (const auto& run : now)
                    if (m_view)
                        run();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }

        // ---- The mouse and the keyboard ----
        void Press(D2D1_POINT_2F at, canvas::Modifiers held = {}, int clicks = 1)
        {
            m_view->Move(at, held);
            m_view->Down(at, canvas::HostedView::Press::Main, clicks, held);
        }
        void Move(D2D1_POINT_2F at) { m_view->Move(at, {}); }
        void Release(D2D1_POINT_2F at)
        {
            if (m_view)
                m_view->Up(at, canvas::HostedView::Press::Main, {});
        }
        void MiddleUp(D2D1_POINT_2F at) { m_view->Up(at, canvas::HostedView::Press::Middle, {}); }
        void Click(D2D1_POINT_2F at, canvas::Modifiers held = {})
        {
            Press(at, held);
            Release(at);
        }
        void RightClick(D2D1_POINT_2F at)
        {
            m_view->RightDown(at, {});
            m_view->ContextMenu(at);
        }
        static constexpr canvas::Modifiers kCtrl{ false, true, false }, kShift{ true, false, false }, kAlt{ false, false, true };
        void Key(unsigned vk, canvas::Modifiers held = {})
        {
            if (held.alt)
                m_view->SysKey(vk, held);
            else
                m_view->Key(vk, held);
        }

        std::wstring title;

    protected:
        void Put(std::unique_ptr<canvas::HostedView> view, D2D1_SIZE_F size)
        {
            m_view = std::move(view);
            m_size = size;
            title = m_view->Title();
            m_view->Layout(size);
            m_view->Start();
        }
        std::unique_ptr<canvas::HostedView> m_view;

    private:
        struct Posted
        {
            std::mutex lock;
            std::vector<std::function<void()>> waiting;
        };
        std::shared_ptr<Posted> m_posted = std::make_shared<Posted>();
        CountingPainter m_painter;
        theme::EditorPalette m_colours{};
        D2D1_SIZE_F m_size{};
    };
}
