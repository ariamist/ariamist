#include <app_resources.h>
#include <cctype>
#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace kit = huxerui::agentkit;

std::string SkillLabel(const kit::SkillRef& ref, bool version) {
  auto label = ref.id.value.starts_with(WorkspaceAccess::PersonalPrefix) ? ref.id.value : "skills/" + ref.id.value;
  if (version) label += " · v" + std::to_string(ref.version);
  return label;
}

namespace {
Task<void> ShowSkills(std::shared_ptr<AgentAppState> state, std::shared_ptr<Workspace> workspace,
                      PopupHandle popup, ViewHandle anchor) {
  const auto session = state->active.Get();
  auto catalog = co_await state->ListSkills();
  if (session != state->active.Get()) co_return;
  auto selected = workspace->drafts[session.value].skills;
  std::vector<CheckPopupEntry> items;
  if (!selected->empty()) items.push_back({
      .icon = app::images::ic_window_close, .label = app::strings::skill_remove,
      .on_click = [selected] { selected = std::vector<kit::SkillRef>{}; },
  });
  if (catalog.Succeeded()) {
    for (const auto& skill : catalog.Value()) {
      items.push_back({
          .icon = app::images::ic_skill, .label = SkillLabel(skill.ref),
          .checked = selected.Get() == std::vector{skill.ref},
          .on_click = [selected, ref = skill.ref] { selected = std::vector{ref}; },
      });
    }
  }
  if (!items.empty()) items.push_back({.kind = CheckPopupEntry::Kind::Section});
  items.push_back({
      .icon = app::images::ic_settings, .label = app::strings::skill_manage,
      .on_click = [workspace] {
        workspace->settings_section = kSkills;
        workspace->show_settings = true;
      },
      .key = "manage-skills",
  });
  ShowCheckPopup(popup, anchor, std::move(items));
}
} // namespace

void LaunchSkillsMenu(std::shared_ptr<AgentAppState> state,
                      std::shared_ptr<Workspace> workspace,
                      TaskScope tasks,
                      PopupHandle popup,
                      ViewHandle anchor) {
  tasks.Launch(ShowSkills(std::move(state), std::move(workspace), std::move(popup), std::move(anchor)));
}

#if ARIAMIST_DESKTOP
namespace {
using SkillCatalog = std::shared_ptr<const std::vector<SkillFiles>>;

[[huxerui::composable]]
View SkillRows(SkillCatalog catalog, std::optional<FolderStatus> folder) {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto query = UseState(TextEditingValue{});
  auto expanded = UseState(std::string{});
  auto limit = UseState(16);
  const auto session = state->active.Get();
  const auto scope = folder ? folder->id : kit::WorkspaceId{};
  auto selected = workspace->drafts[session.value].skills;
  const auto& theme = UseTheme();
  if (catalog->empty()) return SectionTitle(folder ? app::strings::skill_setup : app::strings::skill_personal_setup).Key("skills-empty");

  auto search = TextField(query).Variant(TextFieldVariant::Outlined)
      .Placeholder(app::strings::skill_search).LeadingIcon(app::images::ic_search)
      .OnChanged([query, limit](const TextEditingValue& value) {
        query = value;
        limit = 16;
      }).Key("skills-search");
  const auto lower = [](std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
  };
  const auto needle = lower(query->text);
  std::vector<View> rows;
  for (const auto& skill : *catalog) {
    const auto& name = skill.name;
    if (!needle.empty() && !lower(name).contains(needle)) continue;
    if (rows.size() >= static_cast<std::size_t>(limit.Get())) {
      rows.push_back(SecondaryButton(app::strings::load_more, [limit] { limit = limit.Get() + 16; }));
      break;
    }
    const auto id = folder ? name : std::string(WorkspaceAccess::PersonalPrefix) + name;
    const kit::SkillRef ref{WorkspaceAccess::SkillSourceId(), {id}, skill.version};
    const bool enabled = state->SkillEnabled(scope, name);
    const bool open = expanded.Get() == name;
    const bool chosen = !selected->empty() && selected->front().id == ref.id;
    auto toggle = [expanded, name] { expanded = expanded.Get() == name ? std::string{} : name; };
    auto title = Row {
      ActionIcon(open ? app::images::ic_chevron_down : app::images::ic_chevron_right,
                 app::strings::skill_preview, toggle, open, true, "skill-preview-" + name),
      Column {
        Text(name, TextRole::Body).LineLimit(1).Overflow(TextOverflow::Ellipsis),
        Text("skills/" + name + "/SKILL.md", TextRole::Label).LineLimit(1).Overflow(TextOverflow::Ellipsis)
            .With(Foreground(theme.colors.on_surface_variant)),
      }.With(Grow(), Spacing(2.0F), CrossAlign(CrossAxisAlignment::Stretch)).OnClick(toggle),
      Switch(enabled).OnChanged([state, folder, name](bool on) {
        state->SetSkillEnabled(folder, name, on);
      }).With(Enabled{!state->busy}).Key("skill-enabled-" + name),
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center));
    std::vector<View> fields{std::move(title)};
    if (open) {
      std::vector<View> details;
      if (enabled || chosen) details.push_back(Flow {
        enabled ? CompactPillButton(app::strings::skill_use, [state, workspace, selected, ref, folder, session, scope, name] {
          if (session != state->active.Get() || !state->SkillEnabled(scope, name)) return;
          if (folder) {
            auto current = state->Folder();
            if (!current || !current->granted || current->id != folder->id || current->model != folder->model) return;
          } else if (!state->CanUsePersonalSkills()) return;
          selected = std::vector{ref};
          workspace->ReturnToChat();
        }, app::images::ic_skill, false, !state->ComposerBusy() && (folder || state->CanUsePersonalSkills()),
           "skill-use-" + name) : View{},
        chosen ? CompactPillButton(app::strings::skill_remove, [selected] {
          selected = std::vector<kit::SkillRef>{};
        }, app::images::ic_window_close, false, !state->ComposerBusy(), "skill-remove-" + name) : View{},
      }.With(Spacing(6.0F)));
      details.push_back(Text(skill.instructions, TextRole::Body).Key("skill-instructions-" + name));
      if (!skill.resources.empty()) {
        details.push_back(SectionTitle(app::strings::skill_refs));
        for (const auto& [path, contents] : skill.resources)
          details.push_back(Text(path, TextRole::Label).With(Foreground(theme.colors.on_surface_variant)));
      }
      fields.push_back(SectionCard(std::move(details), 12.0F));
    }
    rows.push_back(Column(std::move(fields)).With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch))
        .Key("skill-row-" + name));
  }
  if (rows.empty()) rows.push_back(SectionTitle(app::strings::skill_no_matches));
  return Column {
    std::move(search),
    SettingsList(std::move(rows)),
  }.With(Spacing(16.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View SkillList(std::optional<FolderStatus> folder) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto catalog = UseState(SkillCatalog{});
  auto refresh = UseState(0);
  auto scanning = UseState(true);
  const bool personal = !folder;
  Lifecycle([state, tasks, catalog, scanning, personal] {
    scanning = true;
    auto worker = tasks.Launch([state, catalog, scanning, personal]() -> Task<void> {
      auto entries = co_await state->InspectSkills(personal);
      catalog = std::make_shared<const std::vector<SkillFiles>>(std::move(entries));
      scanning = false;
    });
    return std::function<void()>{[worker] { worker.Cancel(); }};
  }, refresh.Get());
  return Column {
    Row {
      SectionTitle(personal ? app::strings::skill_personal : app::strings::skill_scope),
      catalog.Get() ? Badge(std::to_string(catalog.Get()->size())) : View{},
      Spacer(),
      ActionIcon(app::images::ic_refresh, app::strings::files_refresh, [refresh] { ++refresh; },
                 false, !scanning, "skills-refresh"),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
    SectionTitle(personal ? app::strings::skill_personal_help : app::strings::skill_help),
    personal && !state->CanUsePersonalSkills()
        ? (state->MissingKey() ? CredentialPrompt() : SectionTitle(app::strings::select_tool_model)) : View{},
    catalog.Get() ? SkillRows(catalog.Get(), folder) : SectionTitle(app::strings::skill_loading),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View ProjectSkills() {
  auto state = UseService<AgentAppState>();
  auto workspace = UseService<Workspace>();
  auto picker = UseService<FilePicker>();
  auto tasks = UseTaskScope();
  auto dialogs = UseDialog();
  auto folder = state->Folder();
  if (!folder || folder->path.empty() || !state->CanOpenFolder()) {
    const auto& theme = UseTheme();
    return SectionCard({
      Column {
        Icon(app::images::ic_skill, 28.0F, theme.colors.primary),
        Text(folder ? app::strings::folder_disconnected : app::strings::skill_no_folder, TextRole::Body)
            .Align(TextAlign::Center),
        Text(app::strings::skill_setup, TextRole::Label).Align(TextAlign::Center)
            .With(Foreground(theme.colors.on_surface_variant)),
        CompactPillButton(app::strings::open_folder, [=] {
          LaunchPickFolder(state, workspace, picker, tasks, dialogs);
        }, app::images::ic_folder_open, false, state->CanOpenFolder() && !state->busy, "skills-open-folder"),
      }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Center)),
    }, 24.0F);
  }
  const auto key = folder->session.value + "/" + folder->id.value + "/" + folder->model.id.value +
                   "/" + std::to_string(folder->model.version);
  return Column {
    Row {
      Icon(app::images::ic_folder, 16.0F, UseTheme().colors.primary),
      Text(folder->path, TextRole::Body).LineLimit(1).Overflow(TextOverflow::Ellipsis)
          .With(Grow(), Tooltip(folder->path)),
      FolderReadButton(),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    folder->granted ? SkillList(folder).Key(key)
                    : SectionTitle(folder->supported ? app::strings::skill_grant : app::strings::select_tool_model),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View PersonalSkills() {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto app = UseApplication();
  auto failed = UseState(false);
  auto directory = state->PersonalSkillDirectory();
  if (!directory) return SectionTitle(app::strings::skill_open_failed);
  auto path = directory->Path();
  return Column {
    Row {
      Icon(app::images::ic_folder, 16.0F, UseTheme().colors.primary),
      Text(path, TextRole::Body).LineLimit(1).Overflow(TextOverflow::Ellipsis).With(Grow(), Tooltip(path)),
      CompactPillButton(app::strings::skill_open_folder, [app, tasks, failed, directory] {
        tasks.Launch([app, failed, directory]() -> Task<void> {
          failed = !(co_await app.OpenFileAsync(*directory));
        });
      }, app::images::ic_folder_open, false, true, "personal-skills-open"),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    failed.Get() ? SectionTitle(app::strings::skill_open_failed) : View{},
    Divider(),
    SkillList(std::nullopt).Key("personal-" + state->active->value),
  }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
} // namespace

[[huxerui::composable]]
View SkillSettings() {
  auto state = UseService<AgentAppState>();
  auto personal = UseState(!state->Folder() && state->PersonalSkillDirectory().has_value());
  if (state->UsingPreset()) return SectionTitle(app::strings::skill_preset);
  return Column {
    Row {
      CompactPillButton(app::strings::skill_personal, [personal] { personal = true; },
                        app::images::ic_skill, personal.Get(), true, "skills-personal"),
      CompactPillButton(app::strings::skill_project, [personal] { personal = false; },
                        app::images::ic_folder, !personal.Get(), true, "skills-project"),
    }.With(Spacing(6.0F)),
    personal.Get() ? PersonalSkills() : ProjectSkills(),
  }.With(Spacing(16.0F), CrossAlign(CrossAxisAlignment::Stretch));
}
#endif
} // namespace ariamist
