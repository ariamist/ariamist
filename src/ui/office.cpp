#if ARIAMIST_DESKTOP
#include <app_resources.h>
#include "ui/design.h"
#include "ui/preview.h"
#include "workspace/office.h"
#include <huxerui/office.h>

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;
namespace {
using office::OfficeDocument;

std::optional<OfficeDocument> ParseOffice(FileSnapshot file, std::string path) {
  return workspace::DecodeOffice(path, file.text);
}

// Lib-Office commits the formula bar and in-grid editor on selection change.
// A rejected input keeps the selection in place. Never save the older cell value.
bool CommitPendingCell(office::OfficeController controller) {
  if (controller.Format() != office::DocumentFormat::Xlsx) return true;
  auto sheet = controller.Spreadsheet();
  const auto cell = sheet.ActiveCellSelection();
  sheet.SelectCell(cell.anchor_row == 1 ? 2 : 1, cell.anchor_col);
  if (sheet.ActiveCellSelection() == cell) return false;
  sheet.SelectRange({{cell.anchor_row, cell.anchor_col}, {cell.end_row, cell.end_col}});
  return true;
}

[[huxerui::composable]]
View EditorDialog(DialogContext dialog, FolderStatus folder, std::string directory, std::string path,
                  std::string extension, State<std::string> open, State<int> epoch) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto dialogs = UseDialog();
  auto controller = office::UseOfficeController();
  const auto slide_title = UseString(app::strings::office_slide);
  auto initial = UseString(app::strings::office_name);
  if (!path.empty()) {
    initial = path.substr(path.rfind('/') + 1);
    initial.resize(initial.size() - extension.size());
  }
  auto name = UseState(TextEditingValue::FromText(initial));
  auto version = UseState(std::string{});
  auto saving = UseState(false);
  auto failed = UseState(false);
  auto save_error = UseState(false);
  const auto current = host->Folder();
  const bool authorized = current && current->granted && current->session == folder.session &&
                          current->id == folder.id && current->model == folder.model;
  Lifecycle([=] {
    auto load = tasks.Launch([=]() -> Task<void> {
      if (path.empty()) {
        if (extension == ".docx") controller.Load(OfficeDocument::CreateWord(initial));
        if (extension == ".xlsx") controller.Load(OfficeDocument::CreateWorkbook(initial));
        if (extension == ".pptx") controller.Load(OfficeDocument::CreatePresentation(initial));
        co_return;
      }
      auto file = co_await host->OpenOfficeAsync(folder, path);
      if (file) {
        version = file->version;
        auto doc = co_await RunWorker(ParseOffice, std::move(*file), path);
        if (doc) {
          controller.Load(std::move(*doc), initial);
          co_return;
        }
      }
      failed = true;
    });
    return [load] { load.Cancel(); };
  }, path, extension);

  const bool ready = authorized && controller.HasDocument();
  const bool editable = ready && !saving.Get();
  const auto target = (directory.empty() ? "" : directory + "/") + name->text + extension;
  const bool valid = !name->text.empty() && !name->text.contains('/') && !name->text.contains('\\') &&
                     WorkspaceAccess::ValidPath(target);
  auto save = [=] {
    if (saving.Get() || !controller.Document() || !valid) return;
    if (!CommitPendingCell(controller)) {
      save_error = true;
      return;
    }
    saving = true;
    save_error = false;
    tasks.Launch([=]() -> Task<void> {
      auto bytes = co_await RunWorker(workspace::EncodeOffice, *controller.Document());
      if (bytes) {
        Replacement patch{target, target == path ? version.Get() : std::string{}, std::move(*bytes)};
        auto result = co_await host->SaveOfficeAsync(folder, std::move(patch));
        if (result.Succeeded()) {
          open = target;
          ++epoch;
          dialog.Dismiss();
          co_return;
        }
      }
      saving = false;
      save_error = true;
    });
  };
  auto close = [=] {
    if (saving.Get()) return;
    if (!controller.IsDirty()) dialog.Dismiss();
    else dialogs.Show(app::strings::office_discard, app::strings::office_unsaved,
                      app::strings::close, app::strings::cancel, [dialog] { dialog.Dismiss(); });
  };

  const auto size = UseWindow().ClientSize();
  const auto& theme = UseTheme();
  View body;
  if (!authorized || failed.Get()) {
    body = StatusBanner(BannerTone::Error, authorized ? app::strings::files_unreadable : app::strings::files_need_grant);
  } else if (!ready) {
    body = ProgressCircle().With(Frame{.width = 20.0F, .height = 20.0F});
  } else {
    body = office::OfficeView(controller).With(Enabled{editable}, ClipChildren()).Key("office-document");
  }
  return Column {
    Row {
      TextField(name).Variant(TextFieldVariant::Outlined)
          .OnChanged([name](const TextEditingValue& value) { name = value; })
          .With(Grow(), Enabled{editable}).Key("office-name"),
      Text(extension, TextRole::Label),
      SecondaryButton(app::strings::office_undo, [controller] { controller.Undo(); }, editable && controller.CanUndo()),
      SecondaryButton(app::strings::office_redo, [controller] { controller.Redo(); }, editable && controller.CanRedo()),
      ready && controller.Format() == office::DocumentFormat::Docx && size.width >= 740.0F
          ? Row {
              SecondaryButton("B", [controller] { controller.Word().ToggleBold(); }, editable, "office-bold"),
              SecondaryButton("I", [controller] { controller.Word().ToggleItalic(); }, editable, "office-italic"),
              SecondaryButton("U", [controller] { controller.Word().ToggleUnderline(); }, editable, "office-underline"),
            }.With(Spacing(4.0F), PreventFocusChange{}) : View{},
      ready && controller.Format() == office::DocumentFormat::Pptx
          ? CompactPillButton(app::strings::office_slide, [controller, slide_title] {
              auto slides = controller.Presentation();
              if (auto index = slides.AddSlide(slide_title)) slides.SetActiveSlide(*index);
            }, app::images::ic_plus, false, editable, "office-slide") : View{},
    }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)),
    Divider(),
    std::move(body).With(Grow()),
    Divider(),
    Row {
      Text(save_error.Get() ? app::strings::office_save_error : app::strings::office_hint, TextRole::Label)
          .With(Grow(), Foreground(save_error.Get() ? theme.colors.error : theme.colors.on_surface_variant)),
      SecondaryButton(app::strings::close, close, !saving.Get(), "office-close"),
      Button(!path.empty() && path != target ? app::strings::office_copy : app::strings::save)
          .OnClick(save).With(Enabled{editable && valid}).Key("office-save"),
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center)),
  }.With(Frame{.width = size.width - 48.0F, .height = size.height - 48.0F}, Padding(14.0F),
         Spacing(8.0F), CrossAlign(CrossAxisAlignment::Stretch), Background(theme.colors.surface),
         CornerRadius(theme.shapes.large));
}
} // namespace

[[huxerui::composable]]
View OfficeAction(std::string directory, std::string path, State<std::string> open, State<int> epoch) {
  auto menu = UseMenu();
  auto anchor = UseViewHandle();
  auto dialogs = UseDialog();
  auto folder = UseService<AgentAppState>()->Folder();
  if (!folder || !folder->granted) return {};
  auto show = [=](std::string extension) {
    dialogs.Show([=](DialogContext dialog) {
      return EditorDialog(dialog, *folder, directory, path, extension, open, epoch);
    }, DialogOptions{.dismiss_on_outside_press = false, .dismiss_on_cancel = false});
  };
  if (path.empty()) {
    return ActionIcon(app::images::ic_plus, app::strings::office_new, [=] {
      menu.Show(anchor, {
        MenuItem(app::images::ic_file_text, app::strings::office_word, [show] { show(".docx"); }),
        MenuItem(app::images::ic_list, app::strings::office_sheet, [show] { show(".xlsx"); }),
        MenuItem(app::images::ic_computer, app::strings::office_deck, [show] { show(".pptx"); }),
      });
    }, false, true, "office-new", 24.0F).With(anchor);
  }
  if (FileFormat(path).kind != PreviewKind::Office) return {};
  return CompactPillButton(app::strings::edit, [=] { show(path.substr(path.rfind('.'))); },
                           app::images::ic_edit, false, true, "office-edit");
}
} // namespace ariamist
#endif
