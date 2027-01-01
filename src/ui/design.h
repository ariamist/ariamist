#pragma once

#include <huxerui/huxerui.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ariamist {

enum class DialogSize { Compact, Standard, Wide };
enum class BannerTone { Info, Warning, Error, Success };
enum class BadgeTone { Neutral, Accent, Success, Warning, Danger };
enum class RowSelection { None, Static, Sliding };

/// Mark the active row with its stable key inside a sliding selection list.
struct SelectedRow {
  using Value = std::string;
};

huxerui::View WithSlidingSelection(huxerui::View list, const huxerui::ThemeSpec& theme);

inline constexpr float kHeaderHeight = 44.0F;
inline constexpr float kCompactHeaderHeight = kHeaderHeight + 8.0F;
inline constexpr float kChatContentWidth = 840.0F;
// Match the send/stop slot in the AgentKit composer.
inline constexpr float kComposerActionSize = 32.0F;
inline constexpr float kComposerActionRadius = kComposerActionSize / 2.0F;
inline constexpr float kComposerIconSize = 16.0F;
inline constexpr huxerui::Frame kComposerActionFrame{.width = kComposerActionSize, .height = kComposerActionSize};

struct SegmentOption {
  huxerui::StringVariant label;
  bool selected = false;
  std::function<void()> on_select;
  std::string key;
};

huxerui::ThemeSpec AriamistTheme(bool dark);
huxerui::View ApplyWorkbenchStyles(huxerui::View content);

huxerui::Color WithAlpha(huxerui::Color color, float alpha);
huxerui::Indication CircleHover(const huxerui::ThemeSpec& theme);
huxerui::Indication SurfaceHover(const huxerui::ThemeSpec& theme, float radius);
huxerui::Indication SurfaceFocusPress(const huxerui::ThemeSpec& theme, float radius);
huxerui::Color RowSurfaceColor(const huxerui::ThemeSpec& theme, bool selected, bool hovered);

struct CheckPopupEntry {
  enum class Kind { Item, Section, Header };
  Kind kind = Kind::Item;
  std::optional<huxerui::ImageResource> icon;
  huxerui::StringVariant label = huxerui::StringVariant("");
  bool checked = false;
  bool enabled = true;
  std::function<void()> on_click;
  std::string key;
};

void ShowCheckPopup(huxerui::PopupHandle popup,
                    const huxerui::ViewHandle& anchor,
                    std::vector<CheckPopupEntry> entries,
                    huxerui::PopupOptions options = {},
                    std::function<void()> on_close = {});

huxerui::View DialogFrame(DialogSize size, std::vector<huxerui::View> fields, huxerui::View actions);
huxerui::View DialogHeader(huxerui::StringVariant title,
                           std::optional<huxerui::StringVariant> subtitle = std::nullopt);
huxerui::View SectionCard(std::vector<huxerui::View> children, float padding = 10.0F, float spacing = 8.0F);
huxerui::View SettingsList(std::vector<huxerui::View> rows);
huxerui::View SectionTitle(huxerui::StringVariant label);
huxerui::View SettingRow(huxerui::StringVariant label, huxerui::View control,
                         std::optional<huxerui::StringVariant> description = std::nullopt);
huxerui::View StatusBanner(BannerTone tone, huxerui::StringVariant text, std::string key = {});
huxerui::View StatusBannerView(BannerTone tone, huxerui::View content, std::string key = {});
huxerui::View Badge(huxerui::StringVariant label, BadgeTone tone = BadgeTone::Neutral);
huxerui::View Icon(huxerui::ImageResource resource, float size = 14.0F,
                   std::optional<huxerui::Color> tint = std::nullopt);
huxerui::View ActionIcon(huxerui::ImageResource resource, huxerui::StringVariant tooltip,
                         std::function<void()> on_click, bool active = false,
                         bool enabled = true, std::string key = {}, float size = 26.0F);
huxerui::View NavRow(huxerui::ImageResource resource, huxerui::StringVariant label,
                     std::function<void()> on_click, bool enabled = true, std::string key = {},
                     RowSelection selection = RowSelection::None);
huxerui::View SegmentBar(std::vector<SegmentOption> options, bool enabled = true, bool expand = false);
huxerui::View SecondaryButton(huxerui::StringVariant label, std::function<void()> on_click,
                              bool enabled = true, std::string key = {});
huxerui::View CompactPillButton(huxerui::StringVariant label, std::function<void()> on_click,
                                std::optional<huxerui::ImageResource> icon = std::nullopt,
                                bool active = false, bool enabled = true, std::string key = {});

} // namespace ariamist
