#pragma once
#include "accessibility.h"
#include <gio/gunixfdlist.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <thread>

namespace ariamist::desktop {

// Request screen and input in the SAME portal session. The pointer coordinates
// refer to the logical monitor selected by the user, not the PipeWire pixel grid.
class Portal {
  static constexpr auto kService = "org.freedesktop.portal.Desktop";
  static constexpr auto kPath = "/org/freedesktop/portal/desktop";
  static constexpr auto kRemote = "org.freedesktop.portal.RemoteDesktop";
  static constexpr auto kCast = "org.freedesktop.portal.ScreenCast";
  GDBusConnection* bus_ = nullptr;
  std::string session_;
  guint32 stream_ = 0;
  int width_ = 0, height_ = 0, fd_ = -1;
  GstElement* pipeline_ = nullptr;
  GstElement* frames_ = nullptr;

  static GVariant* Options(unsigned types = 0, bool create = false) {
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    auto token = [] { return g_variant_new_string(("ariamist" + std::to_string(g_random_int())).c_str()); };
    g_variant_builder_add(&options, "{sv}", "handle_token", token());
    if (create) g_variant_builder_add(&options, "{sv}", "session_handle_token", token());
    if (types) g_variant_builder_add(&options, "{sv}", "types", g_variant_new_uint32(types));
    return g_variant_builder_end(&options);
  }

  Reply Request(const char* interface, const char* method, GVariant* args, std::stop_token stop) {
    struct Response {
      std::string path;
      Reply data{nullptr, g_variant_unref};
    } result;
    auto* context = g_main_context_new();
    g_main_context_push_thread_default(context);
    guint id = g_dbus_connection_signal_subscribe(bus_, kService, "org.freedesktop.portal.Request", "Response",
        nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
        [](GDBusConnection*, const char*, const char* path, const char*, const char*, GVariant* data, gpointer p) {
          auto& r = *static_cast<Response*>(p);
          if (r.path == path) r.data.reset(g_variant_ref(data));
        }, &result, nullptr);
    auto request = Call(bus_, kService, kPath, interface, method, args, "(o)", 5000);
    if (request) {
      const char* path;
      g_variant_get(request.get(), "(&o)", &path);
      result.path = path;
      for (int i = 0; i < 9000 && !result.data && !stop.stop_requested(); ++i) {
        g_main_context_iteration(context, false);
        if (!result.data) std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (!result.data) Call(bus_, kService, path, "org.freedesktop.portal.Request", "Close", nullptr, "()");
    }
    g_dbus_connection_signal_unsubscribe(bus_, id);
    g_main_context_pop_thread_default(context);
    g_main_context_unref(context);
    guint32 status = 1;
    if (result.data) g_variant_get_child(result.data.get(), 0, "u", &status);
    return {status ? nullptr : g_variant_get_child_value(result.data.get(), 1), g_variant_unref};
  }

  bool OpenStream() {
    GUnixFDList* list = nullptr;
    Reply reply{g_dbus_connection_call_with_unix_fd_list_sync(bus_, kService, kPath, kCast,
        "OpenPipeWireRemote", g_variant_new("(oa{sv})", session_.c_str(), nullptr), G_VARIANT_TYPE("(h)"),
        G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &list, nullptr, nullptr), g_variant_unref};
    if (!reply || !list) return false;
    int index;
    g_variant_get(reply.get(), "(h)", &index);
    fd_ = g_unix_fd_list_get(list, index, nullptr);
    g_object_unref(list);
    if (fd_ < 0 || !gst_init_check(nullptr, nullptr, nullptr)) return false;
    std::string spec = "pipewiresrc fd=" + std::to_string(fd_) + " path=" + std::to_string(stream_) +
        " ! videoconvert ! video/x-raw,format=RGBA ! appsink name=frames max-buffers=1 drop=true sync=false";
    GError* error = nullptr;
    pipeline_ = gst_parse_launch(spec.c_str(), &error);
    if (error || !pipeline_) {
      g_clear_error(&error);
      return false;
    }
    frames_ = gst_bin_get_by_name(GST_BIN(pipeline_), "frames");
    return frames_ && gst_element_set_state(pipeline_, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  }

  bool Notify(const char* method, GVariant* args) {
    return bool(Call(bus_, kService, kPath, kRemote, method, args, "()"));
  }

  bool Stroke(const char* method, int code) {
    auto send = [&](unsigned state) {
      return Notify(method, g_variant_new("(oa{sv}iu)", session_.c_str(), nullptr, code, state));
    };
    bool down = send(1);
    return send(0) && down;
  }

public:
  ~Portal() {
    if (!session_.empty()) Call(bus_, kService, session_.c_str(), "org.freedesktop.portal.Session", "Close", nullptr, "()");
    if (pipeline_) gst_element_set_state(pipeline_, GST_STATE_NULL);
    g_clear_object(&frames_);
    g_clear_object(&pipeline_);
    if (fd_ >= 0) close(fd_);
    g_clear_object(&bus_);
  }

  bool Start(GDBusConnection* bus, std::stop_token stop) {
    bus_ = G_DBUS_CONNECTION(g_object_ref(bus));
    auto create = Request(kRemote, "CreateSession", g_variant_new("(@a{sv})", Options(0, true)), stop);
    const char* handle = nullptr;
    if (!create || !g_variant_lookup(create.get(), "session_handle", "&s", &handle) ||
        !g_variant_is_object_path(handle)) return false;
    session_ = handle;
    if (stop.stop_requested() ||
        !Request(kRemote, "SelectDevices", g_variant_new("(o@a{sv})", handle, Options(3)), stop) ||
        stop.stop_requested() ||
        !Request(kCast, "SelectSources", g_variant_new("(o@a{sv})", handle, Options(1)), stop) ||
        stop.stop_requested()) return false;
    auto started = Request(kRemote, "Start", g_variant_new("(os@a{sv})", handle, "", Options()), stop);
    guint32 devices = 0;
    if (!started || !g_variant_lookup(started.get(), "devices", "u", &devices) || (devices & 3) != 3) return false;
    Reply streams{g_variant_lookup_value(started.get(), "streams", G_VARIANT_TYPE("a(ua{sv})")), g_variant_unref};
    if (!streams || g_variant_n_children(streams.get()) != 1) return false;
    GVariant* props;
    g_variant_get_child(streams.get(), 0, "(u@a{sv})", &stream_, &props);
    g_variant_lookup(props, "size", "(ii)", &width_, &height_);
    g_variant_unref(props);
    return width_ > 0 && height_ > 0 && !stop.stop_requested() && OpenStream() && Capture(stop).HasValue();
  }

  huxerui::Bitmap Capture(std::stop_token stop) {
    GstSample* sample = nullptr;
    for (int i = 0; i < 50 && !sample && !stop.stop_requested(); ++i) {
      if (gst_app_sink_is_eos(GST_APP_SINK(frames_))) return {};
      sample = gst_app_sink_try_pull_sample(GST_APP_SINK(frames_), GST_SECOND / 10);
      if (!sample) g_object_get(frames_, "last-sample", &sample, nullptr);
    }
    if (!sample) return {};
    GstVideoInfo info{};
    GstVideoFrame frame{};
    huxerui::Bitmap result;
    if (gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) &&
        gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ)) {
      int stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
      if (info.width > 0 && info.height > 0 && info.width <= 16384 && info.height <= 16384 &&
          stride >= info.width * 4) {
        auto* data = static_cast<const std::byte*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
        result = huxerui::Bitmap::CopyPixels(info.width, info.height,
            {data, size_t(stride) * (info.height - 1) + info.width * 4}, stride, huxerui::Bitmap::PixelFormat::Rgba8888);
      }
      gst_video_frame_unmap(&frame);
    }
    gst_sample_unref(sample);
    return result;
  }

  bool Key(unsigned sym) { return Stroke("NotifyKeyboardKeysym", sym); }

  bool Pointer(const ComputerAction& cmd, std::stop_token stop) {
    if (!Notify("NotifyPointerMotionAbsolute", g_variant_new("(oa{sv}udd)", session_.c_str(), nullptr, stream_,
        (cmd.x + 0.5) * width_ / cmd.width, (cmd.y + 0.5) * height_ / cmd.height)) || stop.stop_requested()) return false;
    if (cmd.action == "scroll")
      return Notify("NotifyPointerAxisDiscrete", g_variant_new("(oa{sv}ui)", session_.c_str(), nullptr, 0U, cmd.steps));
    if (!Stroke("NotifyPointerButton", cmd.action == "right_click" ? 273 : 272)) return false;
    return cmd.action != "double_click" || (!stop.stop_requested() && Stroke("NotifyPointerButton", 272));
  }
};
} // namespace ariamist::desktop
