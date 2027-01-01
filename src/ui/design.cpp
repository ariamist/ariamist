#include "ui/design.h"

#include <app_resources.h>

#include <algorithm>
#include <utility>

namespace ariamist {
using namespace huxerui;

Color WithAlpha(Color color, float alpha) {
  color.alpha = alpha;
  return color;
}

Indication CircleHover(const ThemeSpec& theme) {
  const Color foreground = theme.colors.on_surface;
  return {
      .geometry = {.clip_corner_radii = CornerRadii{theme.shapes.full}},
      .focus = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.10F : 0.07F)},
          .placement = IndicationPlacement::BehindContent,
      },
      .hover = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.10F : 0.07F)},
          .placement = IndicationPlacement::BehindContent,
      },
      .press = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.16F : 0.12F)},
          .placement = IndicationPlacement::BehindContent,
      },
  };
}

Indication SurfaceHover(const ThemeSpec& theme, float radius) {
  const Color foreground = theme.colors.on_surface;
  return {
      .geometry = {.clip_corner_radii = CornerRadii{radius}},
      .focus = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.08F : 0.055F)},
          .placement = IndicationPlacement::BehindContent,
      },
      .hover = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.08F : 0.055F)},
          .placement = IndicationPlacement::BehindContent,
      },
      .press = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.13F : 0.10F)},
          .placement = IndicationPlacement::BehindContent,
      },
  };
}

Indication SurfaceFocusPress(const ThemeSpec& theme, float radius) {
  const Color foreground = theme.colors.on_surface;
  return {
      .geometry = {.clip_corner_radii = CornerRadii{radius}},
      .focus = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.08F : 0.055F)},
          .placement = IndicationPlacement::BehindContent,
      },
      .press = IndicationLayer{
          .fill = VisualFill{WithAlpha(foreground, theme.brightness == ThemeBrightness::Dark ? 0.13F : 0.10F)},
          .placement = IndicationPlacement::BehindContent,
      },
  };
}

Color RowSurfaceColor(const ThemeSpec& theme, bool selected, bool hovered) {
  if (selected) return hovered ? theme.colors.surface_container_highest : theme.colors.surface_container_high;
  if (hovered) return WithAlpha(theme.colors.on_surface, theme.brightness == ThemeBrightness::Dark ? 0.065F : 0.045F);
  return Color::Transparent();
}

namespace {
struct WorkspaceSurfaces {
  Color main;
  Color sidebar;
  Color elevated;
  Color selected;
  Color pressed;
};

constexpr WorkspaceSurfaces light_surfaces{
    .main = Color::Rgb(255, 255, 255),
    .sidebar = Color::Rgb(246, 246, 247),
    .elevated = Color::Rgb(250, 250, 251),
    .selected = Color::Rgb(225, 226, 229),
    .pressed = Color::Rgb(216, 218, 222),
};
constexpr WorkspaceSurfaces dark_surfaces{
    .main = Color::Rgb(21, 22, 23),
    .sidebar = Color::Rgb(31, 32, 34),
    .elevated = Color::Rgb(38, 39, 42),
    .selected = Color::Rgb(53, 55, 59),
    .pressed = Color::Rgb(63, 65, 70),
};
} // namespace

ThemeSpec AriamistTheme(bool dark) {
  auto theme = dark ? HuxerDarkThemeSpec() : HuxerLightThemeSpec();
  // Share HuxerUI's color roles with AgentKit, overlays and native window chrome.
  const auto& surfaces = dark ? dark_surfaces : light_surfaces;
  auto& colors = theme.colors;
  colors.surface = surfaces.main;
  colors.background = colors.surface_container_low = surfaces.sidebar;
  colors.surface_container = surfaces.elevated;
  colors.surface_container_high = surfaces.selected;
  colors.surface_container_highest = surfaces.pressed;
  colors.on_surface = dark ? Color::Rgb(245, 246, 248) : Color::Rgb(21, 23, 27);
  colors.on_surface_variant = dark ? Color::Rgb(193, 197, 204) : Color::Rgb(72, 77, 86);
  colors.outline = WithAlpha(colors.on_surface, dark ? 0.13F : 0.11F);
  theme.typography.body_large = 15.0F;
  theme.typography.body_medium = 14.0F;
  theme.typography.body_small = 13.0F;
  theme.typography.label_large = 13.5F;
  theme.typography.title_large = 16.0F;
  theme.typography.headline_small = 22.0F;
  theme.typography.title_weight = FontWeight::SemiBold;
  theme.typography.label_weight = FontWeight::Medium;
  theme.shapes.extra_small = 4.0F;
  theme.shapes.small = 6.0F;
  theme.shapes.medium = 8.0F;
  theme.shapes.large = 10.0F;
  theme.shapes.extra_large = 14.0F;
  theme.spacing.extra_small = 4.0F;
  theme.spacing.small = 6.0F;
  theme.spacing.medium = 12.0F;
  theme.spacing.large = 16.0F;
  theme.spacing.extra_large = 24.0F;
  return theme;
}

[[huxerui::composable]]
View ApplyWorkbenchStyles(View content) {
  const auto& theme = UseTheme();
  const auto& type = theme.typography;
  const CornerRadii small{theme.shapes.small};

  auto buttons = UseEnvironment<ButtonStyle>();
  buttons.padding = EdgeInsets::Symmetric(11.0F, 5.0F);
  buttons.minimum_height = 28.0F;
  buttons.label_style.font = Font::FromFamily(type.family, type.label_large).WithWeight(type.label_weight);
  buttons.normal.corner_radii = small;
  buttons.disabled.corner_radii = small;

  auto chips = UseEnvironment<ChipStyle>();
  chips.padding = EdgeInsets::Symmetric(9.0F, 4.0F);
  chips.minimum_height = 26.0F;
  chips.icon_size = 13.0F;
  chips.icon_spacing = 5.0F;
  chips.label_style.font = Font::FromFamily(type.family, type.body_small).WithWeight(type.label_weight);
  chips.normal.corner_radii = small;
  chips.normal.background = Color::Transparent();
  chips.normal.border = Border{theme.colors.outline, 1.0F};
  chips.selected.corner_radii = small;
  chips.selected.background = theme.colors.primary_container;
  chips.selected.border = Border{WithAlpha(theme.colors.primary, 0.32F), 1.0F};
  chips.selected.foreground = theme.colors.on_primary_container;
  chips.disabled.corner_radii = small;
  chips.disabled_selected.corner_radii = small;

  auto icon_buttons = UseEnvironment<IconButtonStyle>();
  icon_buttons.icon_size = 15.0F;
  icon_buttons.minimum_interactive_size = 28.0F;
  icon_buttons.state_layer_size = 28.0F;
  icon_buttons.normal.corner_radii = CornerRadii{theme.shapes.full};
  icon_buttons.disabled.corner_radii = CornerRadii{theme.shapes.full};
  icon_buttons.indication = CircleHover(theme);

  auto dividers = UseEnvironment<DividerStyle>();
  dividers.color = theme.colors.outline;
  dividers.thickness = 1.0F;

  return ProvideEnvironment(
      std::move(buttons),
      ProvideEnvironment(
          std::move(chips),
          ProvideEnvironment(
              std::move(icon_buttons),
              ProvideEnvironment(std::move(dividers), content))));
}

[[huxerui::composable]]
View DialogFrame(DialogSize size, std::vector<View> fields, View actions) {
  const auto& theme = UseTheme();
  const auto client = UseWindow().ClientSize();
  const float preferred = size == DialogSize::Compact ? 340.0F : size == DialogSize::Wide ? 520.0F : 430.0F;
  const float width = std::clamp(client.width - 32.0F, 280.0F, preferred);
  const float max_height = std::clamp(client.height - 128.0F, 80.0F, 560.0F);
  return Column {
    ScrollView {
      Column(std::move(fields)).With(
          Padding(EdgeInsets::Symmetric(16.0F, 14.0F)),
          Spacing(10.0F),
          CrossAlign(CrossAxisAlignment::Stretch)
      ),
    }.With(Frame{.max_height = max_height}, ScrollBar()),
    Divider(),
    Column {
      View(actions),
    }.With(
        Padding(EdgeInsets::Symmetric(14.0F, 10.0F)),
        CrossAlign(CrossAxisAlignment::Stretch),
        Background(theme.colors.surface_container_low)
    ),
  }.With(
      Frame{.width = width, .max_width = width},
      CrossAlign(CrossAxisAlignment::Stretch),
      Background(theme.colors.surface_container),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.large),
      ClipChildren()
  );
}

[[huxerui::composable]]
View DialogHeader(StringVariant title, std::optional<StringVariant> subtitle) {
  const auto& theme = UseTheme();
  return Column {
    Text(title, TextRole::Title),
    subtitle ? Text(*subtitle, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant)) : View{},
  }.With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View SectionCard(std::vector<View> children, float padding, float spacing) {
  const auto& theme = UseTheme();
  return Column(std::move(children)).With(
      Padding(padding),
      Spacing(spacing),
      CrossAlign(CrossAxisAlignment::Stretch),
      Background(theme.colors.surface_container_low),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.medium)
  );
}

View SettingsList(std::vector<View> rows) {
  std::vector<View> items;
  items.reserve(rows.size() * 2);
  for (auto& row : rows) {
    if (!row) continue;
    if (!items.empty()) items.push_back(Divider());
    items.push_back(std::move(row));
  }
  return Column(std::move(items)).With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View SectionTitle(StringVariant label) {
  const auto& theme = UseTheme();
  return Text(std::move(label), TextRole::Label)
      .Style({Font::FromFamily(theme.typography.family, theme.typography.body_medium)
                  .WithWeight(theme.typography.title_weight), theme.colors.on_surface});
}

[[huxerui::composable]]
View SettingRow(StringVariant label, View control, std::optional<StringVariant> description) {
  const auto& theme = UseTheme();
  const auto& type = theme.typography;
  auto heading = Text(std::move(label), TextRole::Body)
      .Style({Font::FromFamily(type.family, type.body_medium).WithWeight(type.label_weight), theme.colors.on_surface});
  View detail = description ? Text(*description, TextRole::Label)
      .Style({Font::FromFamily(type.family, type.body_small), theme.colors.on_surface_variant}) : View{};
  if (description && UseWindow().ClientSize().width < 480.0F) {
    return Column {
      std::move(heading),
      std::move(detail),
      std::move(control),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Start));
  }
  return Row {
    Column {
      std::move(heading),
      std::move(detail),
    }.With(Grow(1.0F), Spacing(theme.spacing.extra_small), CrossAlign(CrossAxisAlignment::Start)),
    std::move(control),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Center));
}

[[huxerui::composable]]
View StatusBannerView(BannerTone tone, View content, std::string key) {
  const auto& theme = UseTheme();
  Color accent = theme.colors.primary;
  Color bg = WithAlpha(theme.colors.primary_container, 0.45F);
  ImageResource icon = app::images::ic_info;
  switch (tone) {
    case BannerTone::Info:
      break;
    case BannerTone::Warning:
      accent = Color::Rgb(217, 119, 6);
      bg = WithAlpha(accent, theme.brightness == ThemeBrightness::Dark ? 0.14F : 0.08F);
      icon = app::images::ic_warning;
      break;
    case BannerTone::Error:
      accent = theme.colors.error;
      bg = WithAlpha(accent, theme.brightness == ThemeBrightness::Dark ? 0.14F : 0.08F);
      icon = app::images::ic_error;
      break;
    case BannerTone::Success:
      accent = theme.colors.on_tertiary_container;
      bg = WithAlpha(theme.colors.tertiary_container, 0.7F);
      icon = app::images::ic_info;
      break;
  }
  View banner = Row {
    Icon(icon, 13.0F, accent),
    View(content).With(Grow()),
  }.With(
      Spacing(7.0F),
      Padding(EdgeInsets::Symmetric(10.0F, 6.0F)),
      CrossAlign(CrossAxisAlignment::Center),
      Background(bg),
      Border{WithAlpha(accent, 0.25F), 1.0F},
      CornerRadius(theme.shapes.small)
  );
  if (!key.empty()) banner = std::move(banner).Key(std::move(key));
  return banner;
}

[[huxerui::composable]]
View StatusBanner(BannerTone tone, StringVariant text, std::string key) {
  const auto& theme = UseTheme();
  const Color fg = tone == BannerTone::Error ? theme.colors.error : theme.colors.on_surface;
  return StatusBannerView(tone, Text(std::move(text), TextRole::Label).With(Foreground(fg)), std::move(key));
}

[[huxerui::composable]]
View Badge(StringVariant label, BadgeTone tone) {
  const auto& theme = UseTheme();
  Color bg = theme.colors.surface_container_high;
  Color fg = theme.colors.on_surface_variant;
  switch (tone) {
    case BadgeTone::Neutral:
      break;
    case BadgeTone::Accent:
      bg = theme.colors.primary_container;
      fg = theme.colors.on_primary_container;
      break;
    case BadgeTone::Success:
      bg = theme.colors.tertiary_container;
      fg = theme.colors.on_tertiary_container;
      break;
    case BadgeTone::Warning: {
      const Color amber = Color::Rgb(217, 119, 6);
      bg = WithAlpha(amber, theme.brightness == ThemeBrightness::Dark ? 0.2F : 0.12F);
      fg = theme.brightness == ThemeBrightness::Dark ? Color::Rgb(251, 191, 36) : Color::Rgb(161, 74, 4);
      break;
    }
    case BadgeTone::Danger:
      bg = WithAlpha(theme.colors.error, theme.brightness == ThemeBrightness::Dark ? 0.2F : 0.1F);
      fg = theme.colors.error;
      break;
  }
  return Text(std::move(label), TextRole::Label)
      .LineLimit(1)
      .With(
          Padding(EdgeInsets::Symmetric(6.0F, 2.0F)),
          Foreground(fg),
          Background(bg),
          CornerRadius(theme.shapes.extra_small)
      );
}

[[huxerui::composable]]
View Icon(ImageResource resource, float size, std::optional<Color> tint) {
  const auto& theme = UseTheme();
  return Image(resource)
      .Fit(ImageFit::Contain)
      .Tint(tint.value_or(theme.colors.on_surface_variant))
      .With(Frame{.width = size, .height = size});
}

[[huxerui::composable]]
View ActionIcon(ImageResource resource, StringVariant tooltip, std::function<void()> on_click,
                bool active, bool enabled, std::string key, float size) {
  const auto& theme = UseTheme();
  const Color tint = active ? theme.colors.on_primary_container : theme.colors.on_surface_variant;
  View button = Row {
    Icon(resource, size >= 40.0F ? 19.0F : 14.0F, tint),
  }.With(
      MainAlign(MainAxisAlignment::Center),
      CrossAlign(CrossAxisAlignment::Center),
      Frame{.width = size, .height = size},
      Background(active ? theme.colors.primary_container : Color::Transparent()),
      CornerRadius(size * 0.5F),
      CircleHover(theme),
      Enabled{enabled},
      Semantics{
          .role = SemanticRole::Button,
          .label = tooltip,
          .identifier = key.empty() ? std::nullopt : std::optional<std::string>{key},
          .descendants = SemanticDescendantPolicy::Exclude,
      },
      Tooltip(tooltip)
  ).OnClick(std::move(on_click));
  if (!key.empty()) button = std::move(button).Key(std::move(key));
  return button;
}

namespace {

struct SelectionTrack {
  class Extension;
  Color color;
  float radius;
  TweenSpec motion;
  bool operator==(const SelectionTrack&) const = default;
};

// The track is on the scrolling content, or directly on a VirtualList whose
// realized rows already have viewport-relative layout offsets.
const std::string* FindSelectedRow(ViewNode& node, Rect& bounds) {
  if (const auto* key = node.LayoutValue<SelectedRow>()) {
    bounds = node.Bounds();
    return key;
  }
  for (auto& child : node.Children()) {
    if (const auto* key = FindSelectedRow(child, bounds)) {
      const auto offset = child.LayoutOffset();
      bounds.x += offset.x;
      bounds.y += offset.y;
      return key;
    }
  }
  return nullptr;
}

class SelectionTrack::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const SelectionTrack& style) : style_(style) {}

  void Update(ViewNode&, const SelectionTrack& style) {
    style_ = style;
    InvalidatePaint(PaintInvalidation::Content);
  }

  FrameResult OnFrame(ViewNode& node, const FrameInfo& frame) override {
    Rect next;
    const auto* key = FindSelectedRow(node, next);
    if (!key || !next.Intersects(node.Bounds())) {
      key_.clear();
      offset_.Set(0.0F);
      next = {};
    } else if (*key != key_) {
      // Animate only a change of identity. Scrolling and resizing follow the
      // live layout, and another click starts at the current painted position.
      if (!key_.empty()) {
        offset_.Set(visible_.y - next.y);
        offset_.AnimateTo(0.0F, style_.motion);
      }
      key_ = *key;
    }
    const auto step = offset_.Advance(frame);
    next.y += offset_.Value();
    if (visible_ != next) {
      visible_ = next;
      InvalidatePaint(PaintInvalidation::Content);
    }
    return {.needs_frame = step.needs_frame};
  }

  void PaintBehindContent(const ViewNode& node, PaintContext& paint) const override {
    if (visible_.IsEmpty()) return;
    paint.PushClip(node.Bounds());
    paint.DrawRect(visible_, style_.color, CornerRadii{style_.radius});
    paint.PopClip();
  }

private:
  SelectionTrack style_;
  std::string key_;
  Rect visible_;
  MotionController offset_;
};

} // namespace

View WithSlidingSelection(View list, const ThemeSpec& theme) {
  return std::move(list).With(SelectionTrack{theme.colors.surface_container_high, theme.shapes.small,
                                             TweenSpec{theme.motion.normal, theme.motion.standard}});
}

[[huxerui::composable]]
View NavRow(ImageResource resource, StringVariant label, std::function<void()> on_click,
            bool enabled, std::string key, RowSelection selection) {
  const auto& theme = UseTheme();
  const bool active = selection != RowSelection::None;
  View row = Row {
    Icon(resource, 14.0F, active ? theme.colors.on_surface : theme.colors.on_surface_variant),
    Text(std::move(label), TextRole::Label)
        .LineLimit(1)
        .Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Foreground(active ? theme.colors.on_surface : theme.colors.on_surface_variant)),
  }.With(
      Spacing(8.0F),
      Padding(EdgeInsets::Symmetric(8.0F, 6.0F)),
      CrossAlign(CrossAxisAlignment::Center),
      Background(selection == RowSelection::Static ? theme.colors.surface_container_high : Color::Transparent()),
      CornerRadius(theme.shapes.small),
      active ? SurfaceFocusPress(theme, theme.shapes.small) : SurfaceHover(theme, theme.shapes.small),
      Enabled{enabled}
  ).OnClick(std::move(on_click));
  if (selection == RowSelection::Sliding) row = std::move(row).LayoutValue<SelectedRow>(key);
  if (!key.empty()) row = std::move(row).Key(std::move(key));
  return row;
}

[[huxerui::composable]]
View SegmentBar(std::vector<SegmentOption> options, bool enabled, bool expand) {
  const auto& theme = UseTheme();
  std::vector<View> items;
  items.reserve(options.size());
  for (auto& opt : options) {
    View item = Row {
      Text(std::move(opt.label), TextRole::Label)
          .LineLimit(1)
          .Overflow(TextOverflow::Ellipsis)
          .With(Foreground(opt.selected ? theme.colors.on_surface : theme.colors.on_surface_variant)),
    }.With(
        Padding(EdgeInsets::Symmetric(9.0F, 4.0F)),
        Background(opt.selected ? theme.colors.surface : Color::Transparent()),
        Border{opt.selected ? theme.colors.outline : Color::Transparent(), 1.0F},
        CornerRadius(theme.shapes.extra_small),
        SurfaceHover(theme, theme.shapes.extra_small),
        Enabled{enabled}
    ).OnClick(std::move(opt.on_select));
    if (expand) item = std::move(item).With(MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center), Grow());
    if (!opt.key.empty()) item = std::move(item).Key(std::move(opt.key));
    items.push_back(std::move(item));
  }
  return Row(std::move(items)).With(
      Spacing(2.0F),
      Padding(2.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Background(theme.colors.surface_container),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.small)
  );
}

namespace {

[[huxerui::composable]]
View CheckPopupRow(CheckPopupEntry entry, PopupHandle popup, std::shared_ptr<LayerId> layer,
                   std::function<void()> on_close) {
  const auto& theme = UseTheme();
  auto hovered = UseState(false);
  View row = Row {
    entry.icon ? Icon(*entry.icon, 16.0F, theme.colors.on_surface_variant) : View{},
    Text(std::move(entry.label), TextRole::Label)
        .LineLimit(1)
        .Overflow(TextOverflow::Ellipsis)
        .With(Grow(), Foreground(entry.enabled ? theme.colors.on_surface : theme.colors.on_surface_variant)),
    entry.checked
        ? View(Icon(app::images::ic_check, 13.0F, theme.colors.primary))
        : View(Spacer().With(Frame{.width = 13.0F, .height = 13.0F})),
  }.With(
      Spacing(12.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets::Symmetric(10.0F, 6.0F)),
      CornerRadius(theme.shapes.small),
      Background(entry.enabled && hovered.Get() ? theme.colors.surface_container_highest : Color::Transparent()),
      Enabled{entry.enabled}
  ).On<ViewEvents::Hover>([hovered](const HoverEvent& event) {
    hovered = event.type != HoverEventType::Leave;
  }).OnClick([popup, layer, on_click = std::move(entry.on_click), on_close = std::move(on_close)] {
    popup.Dismiss(*layer);
    if (on_close) on_close();
    if (on_click) on_click();
  });
  if (!entry.key.empty()) row = std::move(row).Key(std::move(entry.key));
  return row;
}

[[huxerui::composable]]
View CheckPopupContent(PopupHandle popup, std::shared_ptr<LayerId> layer,
                       std::vector<CheckPopupEntry> entries, std::function<void()> on_close) {
  const auto& theme = UseTheme();
  std::vector<View> rows;
  rows.reserve(entries.size());
  for (auto& entry : entries) {
    if (entry.kind == CheckPopupEntry::Kind::Section) {
      rows.push_back(Divider());
    } else if (entry.kind == CheckPopupEntry::Kind::Header) {
      rows.push_back(Text(std::move(entry.label), TextRole::Label)
          .With(Padding(EdgeInsets::Symmetric(10.0F, 4.0F)),
                Foreground(theme.colors.on_surface_variant)));
    } else {
      rows.push_back(CheckPopupRow(std::move(entry), popup, layer, on_close));
    }
  }
  return Column(std::move(rows)).With(
      Frame{.min_width = 180.0F, .max_width = 320.0F},
      Padding(4.0F),
      Spacing(2.0F),
      CrossAlign(CrossAxisAlignment::Stretch),
      Background(theme.colors.surface_container),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.medium)
  );
}

} // namespace

void ShowCheckPopup(PopupHandle popup,
                    const ViewHandle& anchor,
                    std::vector<CheckPopupEntry> entries,
                    PopupOptions options,
                    std::function<void()> on_close) {
  auto layer = std::make_shared<LayerId>(0);
  if (on_close && !options.on_dismiss_request) {
    options.on_dismiss_request = [popup, layer, on_close] {
      popup.Dismiss(*layer);
      on_close();
    };
  }
  *layer = popup.Show(anchor,
      [popup, layer, entries = std::move(entries), on_close = std::move(on_close)](PopupContext) mutable {
        return CheckPopupContent(popup, layer, entries, on_close);
      },
      std::move(options));
}

[[huxerui::composable]]
View SecondaryButton(StringVariant label, std::function<void()> on_click,
                     bool enabled, std::string key) {
  const auto& theme = UseTheme();
  View btn = Row {
    Text(std::move(label), TextRole::Label)
        .LineLimit(1)
        .With(Foreground(theme.colors.on_surface)),
  }.With(
      CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets::Symmetric(10.0F, 5.0F)),
      Frame{.min_height = 28.0F},
      Background(theme.colors.surface_container_low),
      Border{theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.small),
      SurfaceHover(theme, theme.shapes.small),
      Enabled{enabled}
  ).OnClick(std::move(on_click));
  if (!key.empty()) btn = std::move(btn).Key(std::move(key));
  return btn;
}

[[huxerui::composable]]
View CompactPillButton(StringVariant label, std::function<void()> on_click,
                       std::optional<ImageResource> icon, bool active, bool enabled, std::string key) {
  const auto& theme = UseTheme();
  const Color fg = active ? theme.colors.on_primary_container : theme.colors.on_surface;
  View btn = Row {
    icon ? Icon(*icon, 13.0F, active ? theme.colors.primary : theme.colors.on_surface_variant) : View{},
    Text(std::move(label), TextRole::Label)
        .LineLimit(1)
        .Overflow(TextOverflow::Ellipsis)
        .With(Foreground(fg)),
  }.With(
      Spacing(5.0F),
      CrossAlign(CrossAxisAlignment::Center),
      Padding(EdgeInsets::Symmetric(8.0F, 4.0F)),
      Frame{.min_height = 26.0F},
      Background(active ? theme.colors.primary_container : theme.colors.surface),
      Border{active ? WithAlpha(theme.colors.primary, 0.35F) : theme.colors.outline, 1.0F},
      CornerRadius(theme.shapes.small),
      SurfaceHover(theme, theme.shapes.small),
      Enabled{enabled}
  ).OnClick(std::move(on_click));
  if (!key.empty()) btn = std::move(btn).Key(std::move(key));
  return btn;
}

} // namespace ariamist
