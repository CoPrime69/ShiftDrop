#pragma once
#include "WheelDrawing.h"
#include "keyboard/KeyNav.h"

#include <functional>
#include <string>
#include <vector>

// A wheel open on some files, without a window: what is highlighted, which section and page it shows,
// and how far each of its animations is. The window tells it where the pointer is, which keys were
// pressed and how much time went by, and draws it. It behaves as Windows' wheel does in click mode
// (Overlay.h).
namespace sd::wheel
{
    class WheelModel
    {
    public:
        using Provider = std::function<WheelContent(const std::vector<std::wstring>& files, int ring)>;

        // `painter` measures the labels, and is what Draw draws with.
        WheelModel(Painter& painter, std::vector<WheelRing> rings, Provider provider);

        struct Look
        {
            theme::Palette palette{};
            Style style = Style::Solid;
            float scale = 1.f;      // pixels per DIP
            bool motion = true;     // false: no animations
        };
        // Opens on section `ring`, or when that has nothing for these files, on the first that has
        // (WheelRing::fallThrough).
        void Open(const Look& look, std::vector<std::wstring> files, int ring);

        static float SideAt(float scale);   // of the square it is drawn in, in pixels: room for two rings
        float Side() const { return 2.f * m_centre.x; }

        void PointerAt(D2D1_POINT_2F at);   // a still pointer doesn't take the highlight back from the keyboard
        void Scroll(int step);              // +1: the next section
        void Press(keynav::Key key);

        enum class Outcome
        {
            Stays,       // a page was turned, or a dimmed slice was picked: nothing happens
            Runs,        // Chosen() is to be run; the wheel is closing
            Cancelled,   // the centre, or outside: the wheel is closing
        };
        Outcome Click(D2D1_POINT_2F at);
        Outcome Enter();                    // on the highlighted slice
        void Cancel();
        const std::wstring& Chosen() const { return m_chosen; }
        const std::vector<std::wstring>& Files() const { return m_files; }

        // `ms` went by. False once nothing moves any more.
        bool Tick(float ms);
        bool Closing() const { return m_closing; }
        bool Closed() const { return m_closing && m_closeT >= 1.f; }
        float Opacity() const;              // of the whole wheel: it fades in and out
        void Draw();

        // For screen readers: the section with its page, and the highlighted slice with its detail.
        std::wstring Title() const;
        std::wstring Spoken() const;

        int Ring() const { return m_ring; }
        int Hot() const { return m_hot; }
        const std::vector<WheelSlice>& Shown() const { return m_shown; }
        const Layout& Slots() const { return m_layout; }

    private:
        WheelState State() const;
        void Arrange(int page);
        void SetHot(int slot);
        void Turn(int direction);           // after Arrange: from what was shown before it
        void SwitchTo(int ring, int direction);
        void NextPage();
        int NextRing(int step) const;
        bool HasActions(int ring) const;
        int SlotAt(D2D1_POINT_2F at) const;
        Outcome Pick(int slot);
        void BeginClose(bool ran);
        void Settle();                      // without motion: everything where it is going

        Painter& m_painter;
        std::vector<WheelRing> m_rings;
        Provider m_provider;
        WheelDrawing m_drawing;
        Look m_look;
        D2D1_POINT_2F m_centre{};

        std::vector<std::wstring> m_files;
        std::wstring m_chosen;
        int m_ring = 0;
        WheelContent m_content;
        Layout m_layout, m_prevLayout;
        std::vector<WheelSlice> m_shown, m_prevShown;
        std::vector<FittedLabel> m_fits, m_prevFits;
        int m_hot = kCentre, m_detail = -1, m_why = -1;
        bool m_keyHot = false;              // picked by key: the pointer takes over once it moves
        D2D1_POINT_2F m_pointer{}, m_keyAnchor{};
        std::vector<float> m_hotT;
        float m_whyT = 0.f, m_openT = 1.f, m_switchT = 1.f, m_closeT = 0.f;
        int m_switchDir = 1;
        bool m_closing = false, m_ran = false;
    };
}
