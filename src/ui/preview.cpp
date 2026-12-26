#include <app_resources.h>
#include "ui/design.h"
#include "ui/preview.h"

#include <huxerui/webview.h>
#include <algorithm>
#include <variant>

namespace ariamist {
using namespace huxerui;

#if ARIAMIST_DESKTOP
View DocumentPreview(std::shared_ptr<const FileContent> file);
#endif

namespace {

// Only this viewer runs script. Workspace bytes enter as data, never as JavaScript or file URLs.
constexpr auto viewer = R"JS((() => {
  const policy = document.createElement('meta');
  policy.httpEquiv = 'Content-Security-Policy';
  policy.content = "default-src 'none'; style-src 'unsafe-inline'; img-src blob: data:; media-src blob:; frame-src about:; base-uri 'none'; form-action 'none'";
  document.head.append(policy);
  const body = document.body;
  body.style.cssText = 'margin:0;overflow:hidden;display:grid;place-items:center;height:100vh;color-scheme:light dark;font:14px system-ui';
  const blocks = [];
  window.appendData = s => {
    const raw = atob(s), bytes = new Uint8Array(raw.length);
    for (let i=0; i<raw.length; ++i) bytes[i] = raw.charCodeAt(i);
    blocks.push(bytes);
  };
  window.present = (mime, message) => {
    const data = new Blob(blocks, {type:mime});
    blocks.length = 0;
    if (mime === 'text/html') {
      const frame = document.createElement('iframe');
      frame.setAttribute('sandbox','');
      frame.style.cssText = 'width:100%;height:100%;border:0;background:white';
      data.text().then(text => {
        const tpl = document.createElement('template');
        tpl.innerHTML = text;
        tpl.content.querySelectorAll('script,base,meta,link,iframe,frame,object,embed').forEach(n=>n.remove());
        frame.srcdoc = '<!doctype html><meta charset="utf-8"><meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'; img-src data:; base-uri \'none\'; form-action \'none\'">' + tpl.innerHTML;
        body.replaceChildren(frame);
      });
      return;
    }
    const image = mime.startsWith('image/');
    const el = document.createElement(image ? 'img' : mime.startsWith('audio/') ? 'audio' : 'video');
    el.onerror = () => body.replaceChildren(document.createTextNode(message));
    if (image) {
      let scale = 1, x = 0, y = 0, fit = true;
      el.draggable = false;
      el.style.cssText = 'position:absolute;cursor:grab;user-select:none;touch-action:none;';
      const draw = () => {
        if (!el.naturalWidth) return;
        if (fit) scale = Math.min(innerWidth/el.naturalWidth,innerHeight/el.naturalHeight);
        el.style.width = el.naturalWidth*scale+'px';
        el.style.height = el.naturalHeight*scale+'px';
        el.style.left = ((innerWidth-el.naturalWidth*scale)/2+x)+'px';
        el.style.top = ((innerHeight-el.naturalHeight*scale)/2+y)+'px';
      };
      window.zoom = (factor, px=innerWidth/2, py=innerHeight/2) => {
        fit = factor === 0;
        if (fit || factor === 1) { x = y = 0; scale = 1; }
        else {
          const fitted = Math.min(innerWidth/el.naturalWidth,innerHeight/el.naturalHeight);
          const next = Math.min(Math.max(32,fitted*4), Math.max(Math.min(0.005,fitted), scale*factor));
          x += (px-innerWidth/2-x)*(1-next/scale);
          y += (py-innerHeight/2-y)*(1-next/scale);
          scale = next;
        }
        draw();
      };
      el.onload = draw;
      window.onresize = draw;
      window.onwheel = e => { e.preventDefault(); zoom(e.deltaY<0 ? 1.15 : 1/1.15,e.clientX,e.clientY); };
      el.ondblclick = () => zoom(fit ? 1 : 0);
      el.onpointerdown = e => { el.setPointerCapture(e.pointerId); el.style.cursor = 'grabbing'; };
      el.onpointermove = e => {
        if (!el.hasPointerCapture(e.pointerId)) return;
        fit = false; x += e.movementX; y += e.movementY; draw();
      };
      el.onlostpointercapture = () => el.style.cursor = 'grab';
    } else {
      el.controls = true;
      el.preload = 'metadata';
      el.style.cssText = 'width:100%;max-height:100vh;min-width:0';
    }
    body.replaceChildren(el);
    el.src = URL.createObjectURL(data);
  };
})())JS";

// Keep individual bridge calls well below WebView2's inline document size limit.
std::string EncodeChunk(std::string_view data) {
  constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string result;
  result.reserve((data.size() + 2) / 3 * 4);
  unsigned bits = 0, count = 0;
  for (unsigned char byte : data) {
    bits = (bits << 8) | byte;
    count += 8;
    while (count >= 6) {
      count -= 6;
      result += digits[(bits >> count) & 63];
    }
  }
  if (count) result += digits[(bits << (6 - count)) & 63];
  while (result.size() % 4) result += '=';
  return result;
}

struct Transfer : std::enable_shared_from_this<Transfer> {
  WebViewController controller;
  std::shared_ptr<const FileContent> file;
  std::string message;
  std::function<void()> fail;
  std::size_t offset = 0;

  void Send(std::string script, bool done = false) {
    if (!controller.EvaluateJavaScript(std::move(script),
        [weak = weak_from_this(), done](PlatformResult<std::string> result) {
          auto self = weak.lock();
          if (!self) return;
          if (std::holds_alternative<PlatformError>(result)) self->fail();
          else if (!done) self->Next();
        })) fail();
  }

  void Next() {
    auto data = std::string_view(file->bytes).substr(offset, 192 * 1024);
    if (data.empty()) {
      Send("present('" + std::string(file->format.mime) + "',new TextDecoder().decode(Uint8Array.from(atob('" +
           EncodeChunk(message) + "'),c=>c.charCodeAt(0))))", true);
    } else {
      offset += data.size();
      Send("appendData('" + EncodeChunk(data) + "')");
    }
  }
};

[[huxerui::composable]]
View InlinePreview(std::shared_ptr<const FileContent> file) {
  auto controller = UseWebViewController();
  auto transfer = UseState(std::shared_ptr<Transfer>{});
  auto failed = UseState(false);
  auto message = UseString(app::strings::files_unsupported);
  if (failed.Get()) return StatusBanner(BannerTone::Error, message);
  View controls;
  if (file->format.kind == PreviewKind::Image || file->format.kind == PreviewKind::Svg) {
    auto zoom = [controller](const char* factor) {
      controller.EvaluateJavaScript(std::string("window.zoom?.(") + factor + ")", [](auto) {});
    };
    controls = Row {
      CompactPillButton("−", [zoom] { zoom("0.8"); }),
      CompactPillButton(app::strings::files_fit, [zoom] { zoom("0"); }),
      CompactPillButton("1:1", [zoom] { zoom("1"); }).With(Tooltip(app::strings::files_original)),
      CompactPillButton("+", [zoom] { zoom("1.25"); }),
    }.With(Spacing(4.0F), MainAlign(MainAxisAlignment::Center));
  }
  return Column {
    std::move(controls),
    WebView({.url = "about:blank", .java_script_enabled = true, .theme_brightness = UseTheme().brightness}, controller)
        .On<WebViewEvents::NavigationRequested>([](const WebViewNavigationRequest& request) {
          return request.url == "about:blank" || request.url == "about:srcdoc";
        })
        .On<WebViewEvents::LoadFailed>([failed](const WebViewLoadError&) { failed = true; })
        .On<WebViewEvents::LoadFinished>([transfer, controller, file, failed, message](const WebViewNavigationState&) {
          if (transfer.Get()) return;
          auto job = std::make_shared<Transfer>();
          job->controller = controller;
          job->file = file;
          job->message = message;
          job->fail = [failed] { failed = true; };
          transfer = job;
          job->Send(viewer);
        })
        .With(Grow(), ClipChildren()).Key("files-web-preview"),
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch), Grow());
}

} // namespace

View PreviewPane(std::shared_ptr<const FileContent> content) {
#if ARIAMIST_DESKTOP
  if (content->format.kind == PreviewKind::Pdf || content->format.kind == PreviewKind::Office)
    return DocumentPreview(std::move(content));
#endif
  return InlinePreview(std::move(content));
}

} // namespace ariamist
