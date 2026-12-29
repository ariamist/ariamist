#include <app_resources.h>
#include "ui/chat_targets.h"
#include "ui/design.h"
#include "ui/workspace.h"
#include "workspace/preview.h"

#include <huxerui/markdown.h>
#include <huxerui/transfer.h>
#include <algorithm>
#include <cstring>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
import ariamist.storage;
#else
#include "agent/runtime.h"
#include "storage/profile.h"
#endif

namespace ariamist {
namespace {
using namespace huxerui;
namespace kit = huxerui::agentkit;

void Copy(ApplicationHandle app, TaskScope tasks, TransferItem item) {
  if (auto clipboard = app.Clipboard()) {
    if (item.text && clipboard->SupportsSynchronousText() && clipboard->WriteText(*item.text)) return;
    tasks.Launch([write = clipboard->WriteItemAsync(std::move(item))]() mutable -> Task<void> {
      co_await std::move(write);
    });
  }
}

[[huxerui::composable]]
View ImageDialog(DialogContext dialog, ImageAsset image) {
  const auto size = UseWindow().ClientSize();
  const auto app = UseApplication();
  const auto tasks = UseTaskScope();
  return Column {
    Image(image).Fit(ImageFit::Contain).With(Grow()).Key("chat-image-full"),
    Row {
      Text(std::to_string(image.PixelWidth()) + " × " + std::to_string(image.PixelHeight()), TextRole::Label),
      Spacer(),
      SecondaryButton(app::strings::chat_copy_image, [=] { Copy(app, tasks, {.image = image}); }),
      SecondaryButton(app::strings::close, [dialog] { dialog.Dismiss(); }),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
  }.With(Frame{.width = std::clamp(size.width - 48, 200.0F, 1200.0F),
               .height = std::clamp(size.height - 72, 140.0F, 960.0F)},
         Padding(12.0F), Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

void ShowImage(DialogHandle dialogs, ImageAsset image) {
  dialogs.Show([image](DialogContext dialog) { return ImageDialog(dialog, image); });
}

struct Target {
  std::string path;
  bool web = false;
};

struct Actions {
  std::shared_ptr<AgentAppState> state;
  std::shared_ptr<Workspace> workspace;
  ApplicationHandle app;
  TaskScope tasks;
  MenuHandle menu;
  DialogHandle dialogs;
  Color color;
  std::string session;
  std::string root;
  bool compact;

  std::optional<Target> Resolve(std::string_view value, bool explicit_link) const {
    if (chat::Website(value)) return Target{std::string(value), true};
    if (root.empty() || (!explicit_link && !value.contains('.') && value != "Makefile" &&
                         value != "Dockerfile" && value != "LICENSE")) return {};
    auto path = chat::Relative(value, root, explicit_link);
    if (!path || !WorkspaceAccess::ValidPath(*path)) return {};
    return Target{std::move(*path)};
  }

  bool Granted() const {
    const auto folder = state->Folder();
    return folder && folder->granted && folder->session.value == session && folder->path == root;
  }

  std::string Absolute(const Target& target) const {
    if (target.web) return target.path;
    return root + (root.ends_with('/') || root.ends_with('\\') ? "" : "/") + target.path;
  }

  void Open(const Target& target) const {
    if (!target.web && !Granted()) {
      dialogs.Show(app::strings::files_tab, app::strings::files_need_grant, app::strings::close);
      return;
    }
    if (state->active->value != session) return;
    auto pane = workspace->Pane(*state);
    auto tabs = pane->tabs.Get();
    const auto id = workspace->next_right_tab_id++;
    tabs.push_back({id, target.web ? RightTabKind::Browser : RightTabKind::Files,
                    target.path, target.web ? "" : session, target.web ? "" : root});
    pane->tabs = std::move(tabs);
    pane->active = id;
    if (compact) workspace->compact_pane = CompactPane::Tools;
    else pane->shown = true;
  }

  void External(Target target) const {
    tasks.Launch([self = *this, target = std::move(target)]() -> Task<void> {
      bool opened = false;
      if (target.web) {
        opened = co_await self.app.OpenUriAsync(Uri(target.path));
      } else if (self.Granted() && chat::ExternalDocument(target.path)) {
        auto checked = co_await self.state->ReadFileAsync(target.path);
        if (checked.Succeeded() && self.Granted())
          opened = co_await self.app.OpenFileAsync(File(self.Absolute(target)));
      }
      if (!opened) self.dialogs.Show(app::strings::chat_external, app::strings::chat_open_failed, app::strings::close);
    });
  }

  void Menu(Point point, Target target, ImageAsset image = {}) const {
    const auto support = app.ExternalOpenSupport();
    std::vector<MenuEntry> entries;
    entries.emplace_back(MenuItem(app::images::ic_eye, app::strings::chat_internal, [self = *this, target] { self.Open(target); }));
    if (target.web ? support.can_open_uri : support.can_open_file && chat::ExternalDocument(target.path))
      entries.emplace_back(MenuItem(app::images::ic_external, app::strings::chat_external,
                                    [self = *this, target] { self.External(target); }));
    entries.emplace_back(MenuItem(app::images::ic_copy, target.web ? app::strings::chat_copy_url : app::strings::chat_copy_path,
        [self = *this, target] { Copy(self.app, self.tasks, {.text = self.Absolute(target)}); }));
    if (image.HasValue()) entries.emplace_back(MenuItem(app::images::ic_image, app::strings::chat_copy_image,
        [self = *this, image] { Copy(self.app, self.tasks, {.image = image}); }));
    menu.ShowAt(point, std::move(entries));
  }
};

[[huxerui::composable]]
View Thumbnail(ImageAsset image, std::string name) {
  const auto dialogs = UseDialog();
  const auto menu = UseMenu();
  const auto app = UseApplication();
  const auto tasks = UseTaskScope();
  return Image(image).Fit(ImageFit::ScaleDown)
      .With(Frame{.max_width = 400.0F, .max_height = 220.0F},
            Semantics{.role = SemanticRole::Image, .label = name})
      .OnClick([dialogs, image] { ShowImage(dialogs, image); })
      .On<ViewEvents::ContextMenuRequested>([=](Point point) {
        menu.ShowAt(point, {
          MenuItem(app::images::ic_eye, app::strings::chat_internal, [dialogs, image] { ShowImage(dialogs, image); }),
          MenuItem(app::images::ic_image, app::strings::chat_copy_image, [=] { Copy(app, tasks, {.image = image}); }),
        });
      }).Key("chat-image-thumbnail");
}

[[huxerui::composable]]
View AttachmentImage(std::shared_ptr<kit::Conversation> chat, kit::ArtifactRef ref, std::string name) {
  const auto host = UseService<AgentAppState>();
  const auto session = host->active.Get();
  const auto tasks = UseTaskScope();
  const auto asset = UseState(ImageAsset{});
  const auto failed = UseState(false);
  Lifecycle([=] {
    asset = ImageAsset{};
    failed = false;
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto allowed = co_await chat->PreviewArtifactAsync(ref);
      if (host->active.Get() != session) co_return;
      auto store = host->Images();
      if (allowed.Succeeded() && store) {
        if (auto image = store->Preview(session, ref)) {
          asset = *image;
          co_return;
        }
      }
      failed = true;
    });
    return [worker] { worker.Cancel(); };
  }, session.value, ref.id.value, ref.version);
  if (asset.Get().HasValue()) return Thumbnail(asset.Get(), name);
  if (failed.Get()) return Text(name, TextRole::Label);
  return ProgressCircle().With(Frame{.width = 16.0F, .height = 16.0F});
}

[[huxerui::composable]]
View MarkdownPicture(std::shared_ptr<Actions> actions, Target target, std::string alt) {
  auto asset = UseState(ImageAsset{});
  const auto tasks = UseTaskScope();
  Lifecycle([=] {
    asset = ImageAsset{};
    auto job = tasks.Launch([=]() -> Task<void> {
      if (target.web || !actions->Granted() || FileFormat(target.path).kind != PreviewKind::Image) co_return;
      auto read = co_await actions->state->ReadFileAsync(target.path);
      if (!read.Succeeded() || !actions->Granted()) co_return;
      const auto& data = read.Value();
      Bytes bytes(data.size());
      std::memcpy(bytes.data(), data.data(), data.size());
      try {
        auto image = ImageAsset::FromEncoded(std::move(bytes));
        if (std::uint64_t(image.PixelWidth()) * image.PixelHeight() <= 16000000) asset = image;
      } catch (const std::invalid_argument&) {
        // Other supported formats can still be opened in the file browser.
      }
    });
    return [job] { job.Cancel(); };
  }, actions->session, actions->root, target.path);
  const auto image = asset.Get();
  View body = image.HasValue() ? View(Image(image).Fit(ImageFit::ScaleDown)
      .With(Frame{.max_height = 240.0F}, Semantics{.role = SemanticRole::Image, .label = alt}))
      : View(Row {
          Icon(app::images::ic_image, 16.0F, actions->color),
          Text(alt.empty() ? target.path : alt, TextRole::Label).With(Foreground(actions->color), Grow()),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center), Padding(6.0F)));
  return std::move(body).OnClick([=] { actions->Open(target); })
      .On<ViewEvents::ContextMenuRequested>([=](Point p) { actions->Menu(p, target, image); })
      .Key("chat-markdown-picture");
}

struct Link {
  TextRange range;
  Target target;
};

struct Links {
  std::vector<Link> items;
  std::vector<std::pair<Rect, std::size_t>> fragments;
};

// Reuse the mounted Text's actual line breaks, bidi shaping and UTF-16 ranges.
struct LinkGeometry {
  struct Extension final : NodeExtension {
    Extension(ViewNode&, const LinkGeometry& spec) : links(spec.links) {}
    void Update(ViewNode&, const LinkGeometry& spec) { links = spec.links; }
    PaintInvalidation PrepareGeometry(ViewNode& node, TextMeasurer&) override {
      links->fragments.clear();
      if (const auto geometry = node.TextGeometry()) {
        for (std::size_t i = 0; i < links->items.size(); ++i)
          for (const auto rect : geometry->RangeRects(links->items[i].range))
            links->fragments.emplace_back(node.LocalToWindowBounds(rect), i);
      }
      return PaintInvalidation::None;
    }
    std::shared_ptr<Links> links;
  };
  std::shared_ptr<Links> links;
};

struct Inlines {
  std::vector<std::string> destinations;
  std::vector<std::pair<std::string, std::string>> images;
  bool special = false;

  void Collect(const markdown::MarkdownNode& node) {
    using enum markdown::NodeKind;
    if (node.kind == Link) {
      if (!markdown::PlainText(node).empty()) destinations.push_back(node.destination);
    } else if (node.kind == Image) {
      if (images.size() < 8) images.emplace_back(node.destination, markdown::PlainText(node));
    } else if (node.kind == WikiLink || node.kind == FootnoteReference || node.kind == Spoiler) {
      special = true;
    }
    for (const auto& child : node.children) Collect(child);
  }
};

void FindBare(const Actions& actions, std::string_view text, TextOffset offset, std::vector<Link>& found) {
  auto separator = [](std::string_view s) -> std::size_t {
    if (std::string_view(" \t\r\n<>\"'()\x60[]{}*,;|").contains(s.front())) return 1;
    if (static_cast<unsigned char>(s.front()) < 0x80) return 0;
    for (std::string_view mark : {"，","。","：","；","！","？","、","（","）","“","”","【","】"})
      if (s.starts_with(mark)) return mark.size();
    return 0;
  };
  auto advance = [&](std::size_t n) {
    for (unsigned char c : text.substr(0, n))
      if ((c & 0xc0) != 0x80) offset += c >= 0xf0 ? 2 : 1;
    text.remove_prefix(n);
  };
  while (!text.empty() && found.size() < 128) {
    if (auto n = separator(text)) {
      advance(n);
      continue;
    }
    std::size_t n = 1;
    while (n < text.size() && !separator(text.substr(n))) ++n;
    auto token = text.substr(0, n);
    while (!token.empty() && std::string_view(".!?:").contains(token.back())) token.remove_suffix(1);
    auto begin = offset;
    advance(n);
    auto end = offset - static_cast<TextOffset>(n - token.size());
    if (token.empty()) continue;
    if (auto target = actions.Resolve(token, false)) found.push_back({{begin, end}, *target});
  }
}

View LinkedText(View fallback, const std::shared_ptr<Actions>& actions, const Inlines& inlines,
                const AttributedText& text, TextStyle style, TextAlign align, TextShapingOptions shaping) {
  const auto original = text.LinkRanges();
  if (inlines.special || original.size() != inlines.destinations.size()) return fallback;
  auto links = std::make_shared<Links>();
  // Keep explicit labels and inline code separate from adjacent prose, including CJK text.
  // HuxerUI indexes ranges in UTF-16, while the underlying bytes are UTF-8.
  std::string_view rest = text.PlainText();
  TextOffset offset = 0;
  auto take = [&](TextOffset end) {
    std::size_t n = 0;
    while (offset < end && n < rest.size()) {
      const auto c = static_cast<unsigned char>(rest[n]);
      n += c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
      offset += c >= 0xf0 ? 2 : 1;
    }
    auto chunk = rest.substr(0, n);
    rest.remove_prefix(n);
    return chunk;
  };
  auto plain = [&](TextOffset end) {
    auto first = offset;
    FindBare(*actions, take(end), first, links->items);
  };
  auto runs = text.StyleRanges();
  auto until = [&](TextOffset end) {
    while (!runs.empty() && runs.front().range.end <= end) {
      const auto& run = runs.front();
      if (run.range.start >= offset && run.style.font_family && run.style.background) {
        plain(run.range.start);
        const auto code = take(run.range.end);
        if (auto target = actions->Resolve(code, false)) links->items.push_back({run.range, *target});
        else FindBare(*actions, code, run.range.start, links->items);
      }
      runs = runs.subspan(1);
    }
    plain(end);
  };
  for (std::size_t i = 0; i < original.size(); ++i) {
    until(original[i].range.start);
    take(original[i].range.end);
    if (auto target = actions->Resolve(inlines.destinations[i], true))
      links->items.push_back({original[i].range, *target});
  }
  until(text.Length());
  if (links->items.empty() && original.empty()) return fallback;
  std::vector<TextLinkRange> ranges;
  for (const auto& link : links->items)
    ranges.push_back({link.range, Uri("ariamist:reference-" + std::to_string(ranges.size()))});
  const auto styles = text.StyleRanges();
  auto content = AttributedText::FromRanges(text.PlainText(), {styles.begin(), styles.end()}, std::move(ranges));
  return Text(content).Style(style).Align(align).Shaping(shaping)
      .On<TextEvents::LinkActivated>([actions, links](const TextLinkActivation& event) {
        for (const auto& item : links->items)
          if (item.range == event.range) return actions->Open(item.target);
      })
      .On<ViewEvents::ContextMenuRequested>([actions, links](Point p) {
        for (const auto& [rect, index] : links->fragments)
          if (rect.Contains(p)) return actions->Menu(p, links->items[index].target);
      }).With(LinkGeometry{links});
}

} // namespace

std::optional<View> ChatImageBlock(const kit::Message& message, const kit::ContentBlock& block,
                                   std::shared_ptr<kit::Conversation> chat) {
  const auto* item = std::get_if<kit::ArtifactBlock>(&block.body);
  if (!item || !item->artifact.id.value.starts_with("image-") || message.state != kit::MessageState::Complete)
    return {};
  return AttachmentImage(std::move(chat), item->artifact, item->name);
}

[[huxerui::composable]]
View ChatMedia(View body) {
  const auto state = UseService<AgentAppState>();
  const auto folder = state->Folder();
  const auto root = folder && folder->granted ? folder->path : std::string{};
  const auto compact = UseCompactWorkspace();
  const auto color = UseTheme().colors.primary;
  // A new environment value invalidates the whole transcript. Keep it stable while typing.
  struct MediaCache {
    std::shared_ptr<Actions> actions;
    kit::AgentChatMedia media;
  };
  const auto cache = UseState(std::make_shared<MediaCache>()).Get();
  const auto& previous = cache->actions;
  const auto menu = UseMenu();
  const auto dialog = UseDialog();
  const auto tasks = UseTaskScope();
  if (previous && previous->root == root && previous->compact == compact && previous->color == color &&
      previous->session == state->active->value) return ProvideEnvironment(cache->media, std::move(body));
  auto actions = std::make_shared<Actions>(Actions{
      state, UseService<Workspace>(), UseApplication(), tasks, menu, dialog, color, state->active->value, root, compact});
  auto renderer = std::make_shared<kit::AgentChatMedia::Renderer>();
  renderer->preview = [dialogs = actions->dialogs](ImageAsset image) { ShowImage(dialogs, image); };
  renderer->paragraph = [actions](View view, const markdown::MarkdownNode* node, const AttributedText& text,
                                  const TextStyle& style, TextAlign align, TextShapingOptions shaping) {
    Inlines inlines;
    if (node) inlines.Collect(*node);
    std::vector<View> pictures;
    for (const auto& [path, alt] : inlines.images) {
      // Keep the clickable image key local to its own parent, even when a URL repeats.
      if (auto target = actions->Resolve(path, true))
        pictures.push_back(Column {
          MarkdownPicture(actions, *target, alt),
        }.With(CrossAlign(CrossAxisAlignment::Stretch)));
    }
    if (pictures.size() == 1 && node && node->children.size() == 1 &&
        node->children.front().kind == markdown::NodeKind::Image) return std::move(pictures.front());
    view = LinkedText(std::move(view), actions, inlines, text, style, align, shaping);
    if (pictures.empty()) return view;
    pictures.insert(pictures.begin(), std::move(view));
    return View(Column(std::move(pictures)).With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)));
  };
  cache->actions = actions;
  cache->media = {std::move(renderer)};
  return ProvideEnvironment(cache->media, std::move(body));
}

} // namespace ariamist
