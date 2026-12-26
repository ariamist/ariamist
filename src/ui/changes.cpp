#if ARIAMIST_DESKTOP && ARIAMIST_HAS_GIT
#include <app_resources.h>
#include <huxerui/git.h>
#include "ui/design.h"
#include "ui/workspace.h"
#include "workspace/arguments.h"

namespace ariamist {
using namespace huxerui;

namespace {
struct Selection {
  git::DiffKind kind = git::DiffKind::Worktree;
  std::string path;
  bool operator==(const Selection&) const = default;
};

struct Change {
  Selection file;
  git::DeltaKind status;
};

struct Line {
  git::LineKind kind;
  int number;
  std::string text;
};

struct Preview {
  std::string root;
  Selection selected;
  std::vector<Change> files;
  std::vector<Line> lines;
  std::optional<StringResource> notice;
};

using ResultView = std::shared_ptr<const Preview>;

Task<ResultView> ReadChanges(std::shared_ptr<git::GitService> service, std::string root, Selection selected) {
  auto result = std::make_shared<Preview>();
  result->root = root;
  result->selected = selected;
  auto notice = [&](StringResource message) {
    result->notice = message;
    return result;
  };
  if (!service) co_return notice(app::strings::changes_failed);
  const File folder(root);
  auto location = co_await service->DiscoverAsync(folder);
  if (!location.Succeeded() || !location.Value().work_directory)
    co_return notice(app::strings::changes_no_repo);

  // Discovery may walk up to a parent repository. Never offer siblings of the selected folder.
  std::string prefix;
  const auto& worktree = *location.Value().work_directory;
  for (auto here = folder; here != worktree;) {
    auto parent = here.Parent();
    if (!parent || *parent == here) co_return notice(app::strings::changes_failed);
    prefix = here.Name() + "/" + prefix;
    here = *parent;
  }
  auto opened = co_await service->OpenAsync(location.Value());
  if (!opened.Succeeded()) co_return notice(app::strings::changes_failed);
  auto& repo = opened.Value();
  if (selected.path.empty()) {
    for (auto kind : {git::DiffKind::Worktree, git::DiffKind::Staged}) {
      git::DiffQuery query{.kind = kind};
      if (!prefix.empty()) query.paths.push_back(prefix.substr(0, prefix.size() - 1));
      auto summary = co_await repo.SummarizeDiffAsync(std::move(query));
      if (!summary.Succeeded()) co_return notice(app::strings::changes_failed);
      for (const auto& file : summary.Value().files) {
        const auto& name = file.new_path.empty() ? file.old_path : file.new_path;
        if (!name.starts_with(prefix) || !workspace::Previewable(name)) continue;
        result->files.push_back({{kind, name.substr(prefix.size())}, file.kind});
      }
    }
    if (result->files.empty()) co_return notice(app::strings::changes_clean);
    co_return result;
  }

  git::PatchQuery query{.comparison = {.kind = selected.kind}, .path = prefix + selected.path,
                        .max_bytes = 1024 * 1024};
  auto patch = co_await repo.ReadPatchAsync(std::move(query));
  if (!patch.Succeeded()) co_return notice(app::strings::changes_failed);
  auto& diff = patch.Value();
  if (diff.file.binary) co_return notice(app::strings::changes_no_text);
  for (auto& hunk : diff.hunks) {
    if (result->lines.size() >= 10000) co_return notice(app::strings::changes_truncated);
    if (!workspace::Previewable(hunk.header, true)) co_return notice(app::strings::changes_no_text);
    result->lines.push_back({git::LineKind::Marker, -1, std::move(hunk.header)});
    for (auto& line : hunk.lines) {
      if (result->lines.size() >= 10000) co_return notice(app::strings::changes_truncated);
      if (line.text.size() > 16384) co_return notice(app::strings::changes_long_line);
      if (!workspace::Previewable(line.text, true)) co_return notice(app::strings::changes_no_text);
      result->lines.push_back({line.kind, line.new_line > 0 ? line.new_line : line.old_line, std::move(line.text)});
    }
  }
  if (diff.truncated) co_return notice(app::strings::changes_truncated);
  if (result->lines.empty()) co_return notice(app::strings::changes_no_text);
  co_return result;
}

View Status(git::DeltaKind kind) {
  switch (kind) {
    case git::DeltaKind::Untracked: return Badge("?", BadgeTone::Success);
    case git::DeltaKind::Added: return Badge("A", BadgeTone::Success);
    case git::DeltaKind::Deleted: return Badge("D", BadgeTone::Danger);
    case git::DeltaKind::Conflicted: return Badge("!", BadgeTone::Warning);
    default: return Badge("M", BadgeTone::Accent);
  }
}

[[huxerui::composable]]
View ChangeRow(Change change, bool group_start, State<Selection> selection) {
  const auto& theme = UseTheme();
  const bool staged = change.file.kind == git::DiffKind::Staged;
  return Column {
    group_start ? View(Text(staged ? app::strings::changes_staged : app::strings::changes_unstaged, TextRole::Label)
        .With(Foreground(theme.colors.on_surface_variant), Padding(8.0F))) : View{},
    Row {
      Status(change.status),
      Text(change.file.path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow()),
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center), Padding(8.0F),
           CornerRadius(theme.shapes.small), SurfaceHover(theme, theme.shapes.small))
        .OnClick([selection, file = change.file] { selection = file; })
        .Key((staged ? "staged-" : "unstaged-") + change.file.path),
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View PatchLine(Line line) {
  const auto& colors = UseTheme().colors;
  const bool add = line.kind == git::LineKind::Added;
  const bool remove = line.kind == git::LineKind::Deleted;
  const bool marker = line.kind == git::LineKind::Marker;
  const auto bg = add ? colors.tertiary_container : remove ? WithAlpha(colors.error, 0.14F) :
                  marker ? colors.surface_container_high : colors.surface;
  const auto fg = add ? colors.on_tertiary_container : remove ? colors.error :
                  marker ? colors.on_surface_variant : colors.on_surface;
  auto text = line.text;
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
  return Row {
    marker ? View{} : View(Text((line.number > 0 ? std::to_string(line.number) : "") +
        (add ? " +" : remove ? " −" : "  "), TextRole::Label).With(Frame{.width = 54.0F}, Foreground(fg))),
    Text(text).Style(TextStyle{.font = Font::Monospace(13.0F)}).With(Foreground(fg), Grow()),
  }.With(Background(bg), Padding(EdgeInsets::Symmetric(6.0F, marker ? 6.0F : 2.0F)));
}
} // namespace

[[huxerui::composable]]
View ChangesPanel(std::string root, std::size_t completed_runs) {
  auto workspace = UseService<Workspace>();
  auto tasks = UseTaskScope();
  auto preview = UseState(ResultView{});
  auto selection = UseState(Selection{});
  auto previous_root = UseState(root);
  const auto selected = previous_root.Get() == root ? selection.Get() : Selection{};
  const bool listing = selected.path.empty();
  const auto& theme = UseTheme();
  Lifecycle([=] {
    if (previous_root.Get() != root) {
      previous_root = root;
      selection = Selection{};
    }
    preview = nullptr;
    auto worker = tasks.Launch([=]() -> Task<void> {
      auto data = co_await ReadChanges(workspace->git, root, selected);
      preview = std::move(data);
    });
    return [worker] { worker.Cancel(); };
  }, root, selected, workspace->git_revision.Get(), completed_runs);

  auto data = preview.Get();
  if (data && (data->root != root || data->selected != selected)) data.reset();
  View body;
  if (data && !data->files.empty()) {
    body = VirtualList(data->files.size(), [data, selection](std::size_t i) {
      const auto& files = data->files;
      return ChangeRow(files[i], i == 0 || files[i - 1].file.kind != files[i].file.kind, selection);
    }).With(Grow(), ScrollBar()).Key("changes-files");
  } else if (data && !data->lines.empty()) {
    body = VirtualList(data->lines.size(), [data](std::size_t i) {
      return PatchLine(data->lines[i]);
    }).With(Grow(), ScrollBar()).Key("changes-diff");
  }
  return Column {
    Row {
      listing ? View{} : ActionIcon(app::images::ic_arrow_left, app::strings::changes_back,
          [selection] { selection = Selection{}; }, false, true, "changes-back", 24.0F),
      listing ? View(Text(app::strings::changes_tab, TextRole::Label).With(Grow()))
              : View(Text(selected.path, TextRole::Label).LineLimit(1).Overflow(TextOverflow::MiddleEllipsis).With(Grow())),
      ActionIcon(app::images::ic_refresh, app::strings::git_refresh,
          [workspace] { ++workspace->git_revision; }, false, true, "changes-refresh", 24.0F),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center), Padding(EdgeInsets::Symmetric(8.0F, 6.0F))),
    !data || data->notice ? View(Text(data ? *data->notice : app::strings::review_loading, TextRole::Label)
        .With(Padding(10.0F), Foreground(theme.colors.on_surface_variant))) : View{},
    std::move(body),
  }.With(Grow(), CrossAlign(CrossAxisAlignment::Stretch));
}
} // namespace ariamist
#endif
