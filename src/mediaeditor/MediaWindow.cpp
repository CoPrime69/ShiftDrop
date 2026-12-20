// The video and audio editor's window on Windows (canvas/ViewWindow.h), with the shared view (MediaView.h) in
// it. Here are the timers, the clipboard and the dialogs.
#include "FileMove.h"
#include "Log.h"
#include "canvas/ViewWindow.h"
#include "mediaeditor/MediaView.h"

#include <algorithm>
#include <memory>

namespace sd::mediatools
{
    namespace
    {
        class MediaWindow final : public canvas::ViewWindow<MediaHost>
        {
        public:
            // An opaque target: text in ClearType like the rest of Windows, and frames shown without alpha.
            MediaWindow(EditorRequest request, EditorDone done) : ViewWindow(true), m_tool(request.tool), m_title(request.title)
            {
                auto view = std::make_unique<MediaView>(std::move(request), std::move(done), *this);
                m_media = view.get();
                m_view = std::move(view);
            }

            bool Open()
            {
                // Sized for the tool, within 94% x 92% of the work area of the monitor it opens on.
                const auto monitor = CursorMonitor();
                const float scale = static_cast<float>(monitor.dpi) / 96.f;
                const auto want = MediaViewSize(m_tool);
                const auto& work = monitor.work;
                const int w = static_cast<int>(std::min(want.width, static_cast<float>(work.right - work.left) * 0.94f / scale));
                const int h = static_cast<int>(std::min(want.height, static_cast<float>(work.bottom - work.top) * 0.92f / scale));
                if (!Create(m_view->Title(), w, h, kMediaMinWidth, kMediaMinHeight, false))
                    return false;
                m_view->Start();
                Layout(ClientDip());   // at the scale of the monitor it is on, known only now
                Present();
                return true;
            }

        private:
            // Posted, so no handler of this editor is still running when it goes.
            void RequestClose() override
            {
                Post()([this] { Close(); });
            }

            bool OnMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& result) override
            {
                if (msg != WM_TIMER)
                    return ViewWindow::OnMessage(msg, wParam, lParam, result);
                m_media->Tick(static_cast<int>(wParam));
                return true;
            }

            void StartTimer(int timer, unsigned ms) override
            {
                if (Hwnd())
                    SetTimer(Hwnd(), static_cast<UINT_PTR>(timer), ms, nullptr);
            }
            void StopTimer(int timer) override
            {
                if (Hwnd())
                    KillTimer(Hwnd(), static_cast<UINT_PTR>(timer));
            }
            void ShowCursor(canvas::CursorShape shape) override { SetCursor(LoadCursorW(nullptr, canvas::CursorId(shape))); }
            bool HasFocus() const override { return GetFocus() == Hwnd(); }
            bool PasteText(std::wstring& text) override
            {
                if (!OpenClipboard(Hwnd()))
                    return false;
                bool pasted = false;
                if (HANDLE data = GetClipboardData(CF_UNICODETEXT))
                    if (const auto* from = static_cast<const wchar_t*>(GlobalLock(data)))
                    {
                        text = from;
                        GlobalUnlock(data);
                        pasted = true;
                    }
                CloseClipboard();
                return pasted;
            }
            bool PickFiles(const std::wstring& title, const std::wstring& kind, const std::wstring& patterns, std::vector<std::wstring>& files) override
            {
                return sd::PickFiles(Hwnd(), title, kind, patterns, files);
            }
            void Tell(const std::wstring& text) override
            {
                MessageBoxW(Hwnd(), text.c_str(), m_title.c_str(), MB_ICONWARNING);
            }
            void Beep() override { MessageBeep(MB_OK); }
            void Hide() override { ShowWindow(Hwnd(), SW_HIDE); }

            MediaView* m_media = nullptr;   // m_view
            EditorTool m_tool;
            std::wstring m_title;
        };

        void OpenMediaWindow(HWND, EditorRequest request, EditorDone done)
        {
            const std::wstring title = request.title;
            auto window = std::make_unique<MediaWindow>(std::move(request), std::move(done));
            if (!window->Open())
            {
                log::Error(L"media editor: could not open the window for '{}'", title);
                return;
            }
            window.release();   // owns itself now: deleted when its window goes
        }
    }

    void InstallEditorWindow() { SetEditorOpener(&OpenMediaWindow); }
}
