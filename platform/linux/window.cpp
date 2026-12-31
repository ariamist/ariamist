#include "ui/shell.h"

#include <huxerui/linux/platform_registry.h>
#include <gtk/gtk.h>
#include <string>

namespace ariamist {
namespace {

void UpdateCorners(GdkDisplay* display, GParamSpec*, GtkWidget* widget) {
  const bool rounded = gtk_widget_has_css_class(widget, "ariamist-windowed") &&
                       gdk_display_is_rgba(display) && gdk_display_is_composited(display);
  if (rounded) gtk_widget_add_css_class(widget, "ariamist-rounded");
  else gtk_widget_remove_css_class(widget, "ariamist-rounded");
}

} // namespace

void SetWindowCorners(const huxerui::WindowHandle& window, bool rounded) {
  auto* native = huxerui::linux::GetPlatformWindow(window);
  if (!native) return;
  auto* widget = GTK_WIDGET(native);
  auto* display = gtk_widget_get_display(widget);
  constexpr auto style = "ariamist-window-corners";
  if (!g_object_get_data(G_OBJECT(display), style)) {
    auto* provider = gtk_css_provider_new();
    // Theme decorations (including Breeze's border and shadow) sit outside the child clip.
    const auto css = "window.ariamist-window { border: none; box-shadow: none; outline: none; border-radius: 0; }"
                     "window.ariamist-window.ariamist-rounded { background: transparent; border-radius: " +
                     std::to_string(kWindowCornerRadius) + "px; }";
    gtk_css_provider_load_from_string(provider, css.c_str());
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_set_data_full(G_OBJECT(display), style, provider, g_object_unref);
  }
  if (!gtk_widget_has_css_class(widget, "ariamist-window")) {
    gtk_widget_add_css_class(widget, "ariamist-window");
    gtk_widget_set_overflow(widget, GTK_OVERFLOW_HIDDEN);
    g_signal_connect_object(display, "notify::composited", G_CALLBACK(UpdateCorners), widget, G_CONNECT_DEFAULT);
    g_signal_connect_object(display, "notify::rgba", G_CALLBACK(UpdateCorners), widget, G_CONNECT_DEFAULT);
  }
  if (rounded) gtk_widget_add_css_class(widget, "ariamist-windowed");
  else gtk_widget_remove_css_class(widget, "ariamist-windowed");
  UpdateCorners(display, nullptr, widget);
}

} // namespace ariamist
