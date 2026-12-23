#include "platform/linux/app/WheelIcons.h"

#include <gtk/gtk.h>

#include <cmath>

namespace sd::linuxapp
{
    CairoPainter::DrawIcon ThemeIcons(GtkIconTheme* theme)
    {
        return [theme](cairo_t* cr, wchar_t icon, const D2D1_RECT_F& box, const D2D1_COLOR_F& colour) {
            if (const auto strokes = IconStrokes(icon); !strokes.empty())
            {
                const double unit = (box.right - box.left) / 16;
                cairo_save(cr);
                cairo_translate(cr, box.left, box.top);
                cairo_scale(cr, unit, unit);
                cairo_set_source_rgba(cr, colour.r, colour.g, colour.b, colour.a);
                cairo_set_line_width(cr, 1.5);
                cairo_new_path(cr);
                for (const auto& stroke : strokes)
                {
                    cairo_new_sub_path(cr);
                    for (int i = 0; i < stroke.points; ++i)
                        cairo_line_to(cr, stroke.at[static_cast<size_t>(i) * 2], stroke.at[static_cast<size_t>(i) * 2 + 1]);
                }
                cairo_stroke(cr);
                cairo_restore(cr);
                return;
            }
            const char* name = IconName(icon);
            // Symbolic icons are drawn for 16 px with room around them; a font's symbol fills its size more.
            const float size = box.right - box.left, shrink = 0.9f * size;
            GtkIconPaintable* paintable = gtk_icon_theme_lookup_icon(theme, name ? name : "emblem-system-symbolic", nullptr, static_cast<int>(std::ceil(shrink)), 2,
                                                                     GTK_TEXT_DIR_LTR, GTK_ICON_LOOKUP_FORCE_SYMBOLIC);
            GtkSnapshot* snapshot = gtk_snapshot_new();
            const GdkRGBA tone{ colour.r, colour.g, colour.b, colour.a };
            gtk_symbolic_paintable_snapshot_symbolic(GTK_SYMBOLIC_PAINTABLE(paintable), snapshot, shrink, shrink, &tone, 1);
            if (GskRenderNode* node = gtk_snapshot_free_to_node(snapshot))
            {
                cairo_save(cr);
                cairo_translate(cr, box.left + (size - shrink) / 2, box.top + (size - shrink) / 2);
                gsk_render_node_draw(node, cr);
                cairo_restore(cr);
                gsk_render_node_unref(node);
            }
            if (icon == 0xE77A)
            {
                cairo_save(cr);
                cairo_set_source_rgba(cr, colour.r, colour.g, colour.b, colour.a);
                cairo_set_line_width(cr, size / 12);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_move_to(cr, box.left + size * 0.2, box.top + size * 0.2);
                cairo_line_to(cr, box.right - size * 0.2, box.bottom - size * 0.2);
                cairo_stroke(cr);
                cairo_restore(cr);
            }
            g_object_unref(paintable);
        };
    }
}
