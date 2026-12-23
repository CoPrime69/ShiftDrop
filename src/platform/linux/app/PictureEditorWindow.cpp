#include "platform/linux/app/PictureEditorWindow.h"
#include "canvas/SignatureView.h"
#include "mediaeditor/EditorApi.h"
#include "pdf/PageEditors.h"
#include "platform/linux/app/ViewWindow.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace sd::linuxapp
{
    namespace
    {
        using namespace sd::canvas;

        constexpr guint kBlinkMs = 530;
        constexpr guint kSettleMs = 250;   // changes closer together than this are one movement
        constexpr gint64 kSlowMs = 40;     // a preview that takes longer holds a slider up
        class SignaturePad final : public ViewWindow<ViewHost>
        {
        public:
            SignaturePad(bool fromPicture, std::function<void(std::shared_ptr<const Raster>, bool)> done)
            {
                m_view = MakeSignatureView(fromPicture, std::move(done), *this);
                SizeTo(kPadWidth, kPadHeight, kPadMinWidth, kPadMinHeight);
            }

        private:
            ~SignaturePad() override = default;
        };

        class PictureEditor final : public ViewWindow<EditorHost>
        {
        public:
            explicit PictureEditor(EditorRequest request)
            {
                auto view = MakeEditorView(std::move(request), *this);
                const bool small = view->ChecksFirst();
                m_view = std::move(view);
                SizeTo(small ? 440 : 1180, small ? 150 : 760, small ? 360 : 760, small ? 140 : 480);
            }

        private:
            ~PictureEditor() override = default;

            // ---- EditorHost -------------------------------------------------------------------------
            void Grow() override { SizeTo(1180, 760, 760, 480); }
            void Blink(bool on) override
            {
                if (on && !m_blink)
                    m_blink = g_timeout_add(kBlinkMs, [](gpointer area) -> gboolean {
                        gtk_widget_queue_draw(GTK_WIDGET(area));
                        return G_SOURCE_CONTINUE;
                    }, m_area);
                else if (!on && m_blink)
                    g_source_remove(std::exchange(m_blink, 0));
            }
            bool PickColour(uint32_t& rgb) override
            {
                GtkColorDialog* dialog = gtk_color_dialog_new();
                gtk_color_dialog_set_with_alpha(dialog, FALSE);
                const GdkRGBA now{ static_cast<float>(rgb >> 16 & 255) / 255.f, static_cast<float>(rgb >> 8 & 255) / 255.f, static_cast<float>(rgb & 255) / 255.f, 1.f };
                GdkRGBA* picked = nullptr;
                Ask([&](GCancellable* stop, GAsyncReadyCallback done, gpointer data) { gtk_color_dialog_choose_rgba(dialog, m_window, &now, stop, done, data); },
                    [&](GAsyncResult* result) { picked = gtk_color_dialog_choose_rgba_finish(dialog, result, nullptr); });
                g_object_unref(dialog);
                if (!picked)
                    return false;
                const auto byte = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)); };
                rgb = byte(picked->red) << 16 | byte(picked->green) << 8 | byte(picked->blue);
                gdk_rgba_free(picked);
                return true;
            }
            bool CopyText(const std::wstring& text) override
            {
                gdk_clipboard_set_text(gtk_widget_get_clipboard(m_area), Narrow(text).c_str());
                return true;
            }
            bool NewSignature(bool fromPicture, std::function<void(std::shared_ptr<const Raster>, bool)> done) override
            {
                auto* pad = new SignaturePad(fromPicture, std::move(done));
                m_padOpen = pad->IsOpen();
                m_pad = pad;
                pad->Open(m_window);
                return true;
            }
            // Drawn once for each of the tool's changes and kept, as on Windows.
            bool DrawPreview(IPreview& preview, double needed, const std::function<Placed(double perPixel)>& placed) override
            {
                constexpr double kMost = 4096;   // pixels along an edge, on screen
                const SizeD size = preview.Size();
                const double full = PreviewScale(needed, size, kMost);
                double scale = full;
                if (m_previewRevision != preview.Revision())
                {
                    // One change after another, as while a slider moves, and slow to draw (the CPU does it here):
                    // smaller until they stop.
                    const gint64 now = g_get_monotonic_time();
                    if (now - std::exchange(m_previewChanged, now) < kSettleMs * 1000 && m_previewTook > kSlowMs)
                    {
                        scale = full / 2;
                        Settle();
                    }
                }
                else if (m_settling)
                    scale = m_previewScale;   // drawn for another reason meanwhile
                if (!m_preview || m_previewRevision != preview.Revision() || m_previewScale != scale)
                {
                    theme::Pixels pixels;
                    pixels.w = std::max(1u, static_cast<unsigned>(std::ceil(size.w * scale)));
                    pixels.h = std::max(1u, static_cast<unsigned>(std::ceil(size.h * scale)));
                    pixels.px.resize(static_cast<size_t>(pixels.w) * pixels.h);
                    cairo_surface_t* surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(pixels.px.data()), CAIRO_FORMAT_ARGB32,
                                                                                   static_cast<int>(pixels.w), static_cast<int>(pixels.h), static_cast<int>(pixels.w) * 4);
                    cairo_t* cr = cairo_create(surface);
                    m_previewPainter.SetPixels(1.f);
                    m_previewPainter.Begin(cr);
                    const gint64 start = g_get_monotonic_time();
                    const bool drawn = preview.Render(m_previewPainter, scale, 1) && cairo_status(cr) == CAIRO_STATUS_SUCCESS;
                    if (scale == full)
                        m_previewTook = (g_get_monotonic_time() - start) / 1000;
                    cairo_destroy(cr);
                    cairo_surface_finish(surface);
                    cairo_surface_destroy(surface);
                    m_preview = drawn ? m_painter.MakePicture(std::move(pixels)) : nullptr;
                    m_previewRevision = preview.Revision();
                    m_previewScale = scale;
                }
                if (!m_preview)
                    return false;
                const auto at = placed(1.0 / scale);
                m_painter.DrawPicture(*m_preview, at.lies, at.sharp);
                return true;
            }

            // The preview is drawn at its full size again once nothing has changed for a moment.
            void Settle()
            {
                if (m_settling)
                    g_source_remove(m_settling);
                m_settling = g_timeout_add_once(kSettleMs, [](gpointer data) {
                    auto& self = *static_cast<PictureEditor*>(data);
                    self.m_settling = 0;
                    self.Redraw();
                }, this);
            }

            void Gone() override
            {
                Blink(false);
                if (m_settling)
                    g_source_remove(std::exchange(m_settling, 0));
                if (m_padOpen && *m_padOpen)
                    m_pad->Close();   // what it would hand over has nowhere to go
            }

            SignaturePad* m_pad = nullptr;   // while *m_padOpen
            std::shared_ptr<std::atomic<bool>> m_padOpen;
            CairoPainter m_previewPainter{ kDrawnFonts };   // a tool's own result
            std::shared_ptr<Painter::Picture> m_preview;
            uint64_t m_previewRevision = 0;
            double m_previewScale = 0;
            gint64 m_previewChanged = 0;   // when it last did, in microseconds
            gint64 m_previewTook = 0;      // to draw at its full size, in milliseconds
            guint m_settling = 0;
            guint m_blink = 0;
        };
    }

    void InstallEditors(GtkApplication* app, std::function<bool()> dark)
    {
        Windows().app = app;
        Windows().dark = std::move(dark);
        RegisterEditorWindow(+[](EditorRequest request) {
            if (!request.tool || request.files.empty())
                return false;
            (new PictureEditor(std::move(request)))->Open(nullptr);
            return true;
        });
        pdf::InstallEditors();               // their windows: PageWindows.cpp
        mediatools::InstallEditorWindow();   // its window: MediaWindow.cpp
    }

    void RefreshEditors()
    {
        for (auto* window : Windows().open)
            window->LoadColours();
    }

    void CloseEditors()
    {
        const auto open = Windows().open;   // one can close another
        for (auto* window : open)
            window->Close();
    }
}
