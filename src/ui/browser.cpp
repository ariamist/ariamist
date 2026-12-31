#include <app_resources.h>
#include "ui/chat_targets.h"
#include "ui/design.h"
#include "ui/workspace.h"

#include <huxerui/webview.h>
#include <nlohmann/json.hpp>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

struct EmbeddedPage {
  WebViewController controller;
  std::uint64_t tab;
  std::string document;
  std::string url;
};

namespace {
using Target = BrowserControl::Target;
using Reply = std::optional<std::string>;

std::optional<Target> Inspect(bool open) {
  auto workspace = UseService<Workspace>();
  auto state = UseService<AgentAppState>();
  if (workspace->browser_scope.empty() || workspace->show_settings || workspace->show_cloud ||
      state->Preference("browser_control") != "on") return {};
  if (open) return Target{workspace->browser_scope, {}};
  auto page = workspace->browser_page.lock();
  auto pane = workspace->Pane(*state);
  if (!page || page->tab != pane->active.Get() || !page->controller.IsConnected() ||
      page->document.empty() || !chat::Website(page->url) ||
      (workspace->compact_browser ? workspace->compact_pane.Get() != CompactPane::Tools : !pane->shown)) return {};
  const auto end = page->url.find_first_of("/?#", page->url.find("://") + 3);
  return Target{page->document, page->url.substr(0, end)};
}

// Only fixed scripts run in the selected WebView. Never accept script or selectors from a model.
constexpr auto read_text = R"JS((() => {
  if (!document.body || !/^https?:$/.test(location.protocol)) return null;
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  const range = document.createRange();
  const lines = [];
  let size = 0;
  for (let i = 0; i < 12000 && size < 8000 && walker.nextNode(); ++i) {
    const node = walker.currentNode, parent = node.parentElement;
    if (!parent || parent.isContentEditable ||
        parent.closest('script,style,noscript,input,textarea,select,[role=textbox],[hidden],[aria-hidden=true]')) continue;
    const text = node.data.slice(0, 8000-size).trim();
    if (!text) continue;
    range.selectNodeContents(node);
    const rect = range.getBoundingClientRect();
    if (!rect.width || !rect.height || rect.bottom <= 0 || rect.top >= innerHeight ||
        rect.right <= 0 || rect.left >= innerWidth || getComputedStyle(parent).visibility !== 'visible') continue;
    lines.push(text);
    size += text.length + 1;
  }
  return lines.join('\n');
})())JS";

Task<Reply> Evaluate(WebViewController controller, std::string script) {
  auto start = [controller, script = std::move(script)](CallbackCompletion<Reply> done) {
    auto timeout = UseApplicationTaskScope().Launch([done]() -> Task<void> {
      co_await Delay(std::chrono::seconds(8));
      done.Complete(Reply{});
    });
    if (!controller.EvaluateJavaScript(script, [done, timeout](PlatformResult<std::string> response) {
      timeout.Cancel();
      auto text = std::get_if<std::string>(&response);
      if (text && text->size() <= 65536) {
        auto value = nlohmann::json::parse(*text, nullptr, false);
        if (value.is_string()) {
          done.Complete(value.get<std::string>());
          return;
        }
      }
      done.Complete(Reply{});
    })) {
      timeout.Cancel();
      done.Complete(Reply{});
    }
    return [timeout] { timeout.Cancel(); };
  };
  co_return co_await AwaitCallback<Reply>(std::move(start));
}

Task<Reply> Perform(std::string id, std::string action, std::string url, std::stop_token stop) {
  auto target = Inspect(action == "open");
  if (!target || target->id != id || stop.stop_requested()) co_return Reply{};
  auto workspace = UseService<Workspace>();
  if (action == "open") {
    if (!chat::Website(url)) co_return Reply{};
    auto pane = workspace->Pane(*UseService<AgentAppState>());
    const auto tab = workspace->next_right_tab_id++;
    pane->tabs.Update([&](auto& tabs) { tabs.push_back({tab, RightTabKind::Browser, url}); });
    pane->active = tab;
    if (workspace->compact_browser) workspace->compact_pane = CompactPane::Tools;
    else pane->shown = true;
    co_return Reply{"Navigation requested in a new tab."};
  }
  auto controller = workspace->browser_page.lock()->controller;
  if (action == "read" || action == "scroll_down" || action == "scroll_up") {
    auto result = co_await Evaluate(controller, action == "read" ? read_text :
        action == "scroll_down" ? "(window.scrollBy(0,innerHeight*0.8),'Scrolled down')" :
                                  "(window.scrollBy(0,-innerHeight*0.8),'Scrolled up')");
    auto current = Inspect(false);
    if (!current || current->id != id || stop.stop_requested()) co_return Reply{};
    co_return result;
  }
  const bool sent = (action == "back" && controller.GoBack()) ||
                    (action == "forward" && controller.GoForward()) ||
                    (action == "reload" && controller.Reload());
  co_return sent ? Reply{"Navigation requested."} : Reply{};
}
} // namespace

BrowserControl EmbeddedBrowser() {
  return {.inspect = Inspect, .perform = Perform};
}

[[huxerui::composable]]
View BrowserPanel(std::uint64_t id, std::string initial) {
  auto controller = UseWebViewController();
  const auto& theme = UseTheme();
  auto address = UseState(TextEditingValue::FromText(initial));
  auto current = UseState(initial);
  auto navigation = UseState(WebViewNavigationState{.url = initial});
  auto failed = UseState(std::string{});

  auto workspace = UseService<Workspace>();
  auto pane = workspace->Pane(*UseService<AgentAppState>());
  auto page = UseState(std::make_shared<EmbeddedPage>(controller, id)).Get();
  Lifecycle([workspace, page, selected = pane->active.Get() == id] {
    if (selected) workspace->browser_page = page;
    return [workspace, page] {
      if (workspace->browser_page.lock() == page) workspace->browser_page.reset();
    };
  }, pane->active.Get() == id);

  auto navigate = [address, current, controller] {
    auto text = address.Get().text;
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty()) return;
    if (!text.contains("://") && !text.starts_with("about:")) {
      const bool local = text.starts_with("localhost") || text.starts_with("127.0.0.1");
      text = std::string(local ? "http://" : "https://") + text;
    }
    address = TextEditingValue::FromText(text);
    if (current.Get() == text) {
      controller.LoadUrl(text);
    } else {
      current = text;
    }
  };

  View failure;
  if (!failed.Get().empty()) {
    failure = StatusBanner(BannerTone::Error, StringVariant(failed.Get()))
        .With(Padding(EdgeInsets::Symmetric(8.0F, 0.0F)), CrossAlign(CrossAxisAlignment::Stretch));
  }
  return Column {
    Row {
      ActionIcon(app::images::ic_arrow_left, app::strings::browser_back, [controller] { controller.GoBack(); },
                 false, navigation.Get().can_go_back, "browser-back", 24.0F),
      ActionIcon(app::images::ic_chevron_right, app::strings::browser_forward, [controller] { controller.GoForward(); },
                 false, navigation.Get().can_go_forward, "browser-forward", 24.0F),
      ActionIcon(app::images::ic_refresh, app::strings::browser_reload, [controller] { controller.Reload(); },
                 false, true, "browser-reload", 24.0F),
      TextField(address).Variant(TextFieldVariant::Outlined).Placeholder(app::strings::browser_address)
          .OnChanged([address](const TextEditingValue& value) { address = value; })
          .OnSubmitted(navigate)
          .With(Grow()).Key("browser-address"),
      }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Center),
             Padding(EdgeInsets::Symmetric(8.0F, 6.0F))),
      std::move(failure),
      Divider(),
    WebView({
        .url = current.Get(),
        .java_script_enabled = true,
        .theme_brightness = theme.brightness,
    }, controller)
        .On<WebViewEvents::LoadStarted>([failed, page](const WebViewNavigationState&) {
          page->document.clear();
          failed = std::string{};
        })
        .On<WebViewEvents::LoadFinished>([page](const WebViewNavigationState& state) {
          page->url = state.url;
          page->document = kit::NewCommandId().value;
        })
        .On<WebViewEvents::NavigationChanged>([address, navigation, page](const WebViewNavigationState& state) {
          if (page->url != state.url && !page->document.empty()) page->document = kit::NewCommandId().value;
          page->url = state.url;
          navigation = state;
          if (!state.url.empty()) {
            address = TextEditingValue::FromText(state.url);
          }
        })
        .On<WebViewEvents::LoadFailed>([failed, page](const WebViewLoadError& error) {
          page->document.clear();
          failed = error.message;
        })
        // Inserting or clearing the error banner must not remount the native view and retry the URL.
        .With(Grow(1.0F), ClipChildren()).Key("browser-webview"),
  }.With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface));
}

} // namespace ariamist
