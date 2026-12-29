#include "ui/shell.h"

#include <huxerui/linux/platform_registry.h>
#include <gtk/gtk.h>
#include <string>

namespace ariamist {

void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded) {
  auto* native = huxerui::linux::GetPlatformWindow(window);
  if (!native) return;
  auto* widget = GTK_WIDGET(native);
  auto* display = gtk_widget_get_display(widget);
  if (!gdk_display_is_rgba(display) || !gdk_display_is_composited(display)) return;

  constexpr auto style = "ariamist-window-corners";
  if (!g_object_get_data(G_OBJECT(display), style)) {
    auto* provider = gtk_css_provider_new();
    // GTK paints the theme's window shadow outside the clipped content (e.g. Breeze).
    const auto css = "window.ariamist-rounded { background: transparent; box-shadow: none; border-radius: " +
                     std::to_string(kWindowCornerRadius) + "px; }";
    gtk_css_provider_load_from_string(provider, css.c_str());
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_set_data_full(G_OBJECT(display), style, provider, g_object_unref);
  }
  gtk_widget_set_overflow(widget, GTK_OVERFLOW_HIDDEN);
  if (rounded) gtk_widget_add_css_class(widget, "ariamist-rounded");
  else gtk_widget_remove_css_class(widget, "ariamist-rounded");
}

} // namespace ariamist
