#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <installer_resources.h>
#include <huxerui/huxerui.h>
#include <huxerui/windows/installer.h>

using namespace huxerui;
using namespace huxerui::windows;
namespace installer_strings = installer::strings;

std::string InstallPathText(const std::filesystem::path& path) {
  const std::u8string value = path.u8string();
  return {value.begin(), value.end()};
}

std::optional<std::filesystem::path> ParseInstallPath(std::string_view value) {
  if (value.empty()) {
    return std::nullopt;
  }
  try {
    std::filesystem::path path(std::u8string(value.begin(), value.end()));
    return path.is_absolute() ? std::optional<std::filesystem::path>{path.lexically_normal()} : std::nullopt;
  } catch (const std::filesystem::filesystem_error&) {
    return std::nullopt;
  }
}

constexpr float kInstallerTitleBarHeight = 56.0F;

View StagePill(StringVariant label, bool is_error, const ThemeSpec& theme) {
  const Color accent = is_error ? theme.colors.error : theme.colors.on_primary_container;
  Color fill = theme.colors.primary_container;
  if (is_error) {
    fill = theme.colors.error;
    fill.alpha = 0.08F;
  }
  return Text(std::move(label))
      .Style(TextStyle{Font::System(12.0F).WithWeight(FontWeight::SemiBold), accent})
      .With(
          Padding(EdgeInsets::Symmetric(10.0F, 4.0F)),
          Background(fill),
          CornerRadius(theme.shapes.full)
      );
}

View InstallerTitleBar(StringVariant stage, bool is_error, const ThemeSpec& theme) {
  // WindowTitleBar reserves the host caption controls and supplies the drag region.
  return WindowTitleBar {
    Image(installer::images::ariamist).Fit(ImageFit::Contain).With(Frame{.width = 34.0F, .height = 34.0F}),
    Column {
      Text("Ariamist").Style(TextStyle{Font::System(16.0F).WithWeight(FontWeight::SemiBold), theme.colors.on_surface}),
      Text(installer_strings::application_setup)
          .Style(TextStyle{Font::System(11.0F), theme.colors.on_surface_variant}),
    }.With(Spacing(2.0F), CrossAlign(CrossAxisAlignment::Start), Grow()),
    StagePill(std::move(stage), is_error, theme),
  }.With(
      Frame{.min_height = kInstallerTitleBarHeight},
      Padding(EdgeInsets::Symmetric(20.0F, 0.0F)),
      Spacing(12.0F),
      Background(LinearGradient{
          .start = {0.0F, 0.0F},
          .end = {1.0F, 0.0F},
          .stops = {{0.0F, theme.colors.secondary_container}, {1.0F, theme.colors.surface_container_low}},
      })
  );
}

View CompletionMark(const ThemeSpec& theme) {
  return Canvas([background = theme.colors.primary_container,
                 foreground = theme.colors.on_primary_container](PaintContext& paint, Size) {
    paint.DrawCircle({14.0F, 14.0F}, 14.0F, background);
    const StrokeStyle stroke{.width = 2.4F, .cap = StrokeCap::Round, .join = StrokeJoin::Round};
    paint.DrawLine({8.5F, 14.5F}, {12.5F, 18.5F}, foreground, stroke);
    paint.DrawLine({12.5F, 18.5F}, {19.5F, 10.5F}, foreground, stroke);
  }).With(Frame{.width = 28.0F, .height = 28.0F});
}

View SecondaryAction(View action, const ThemeSpec& theme) {
  return std::move(action).With(SurfaceStyle{
      .background = theme.colors.secondary_container,
      .foreground = theme.colors.on_secondary_container,
      .shadow = Shadow{Color::Transparent()},
  });
}

std::vector<View> PromptActions(const InstallerHandle& installer, const InstallerPrompt& prompt,
                                const ThemeSpec& theme) {
  std::vector<View> actions;
  for (const InstallerPromptChoice choice : prompt.choices) {
    StringVariant label = installer_strings::continue_action;
    switch (choice) {
    case InstallerPromptChoice::Ok:
      label = prompt.kind == InstallerPromptKind::FilesInUse ? installer_strings::close_apps : installer_strings::ok;
      break;
    case InstallerPromptChoice::Cancel:
      label = installer_strings::cancel;
      break;
    case InstallerPromptChoice::Abort:
      label = installer_strings::abort;
      break;
    case InstallerPromptChoice::Retry:
      label = installer_strings::retry;
      break;
    case InstallerPromptChoice::TryAgain:
      label = installer_strings::try_again;
      break;
    case InstallerPromptChoice::Ignore:
      label = installer_strings::ignore;
      break;
    case InstallerPromptChoice::Yes:
      if (prompt.kind == InstallerPromptKind::CloseApplications) {
        label = installer_strings::close_apps;
      } else if (prompt.kind == InstallerPromptKind::ForceCloseApplications) {
        label = installer_strings::force_close_apps;
      } else {
        label = prompt.kind == InstallerPromptKind::Restart ? installer_strings::restart_now : installer_strings::yes;
      }
      break;
    case InstallerPromptChoice::No:
      label = prompt.kind == InstallerPromptKind::Restart ? installer_strings::restart_later : installer_strings::no;
      break;
    case InstallerPromptChoice::Continue:
      label = installer_strings::continue_action;
      break;
    }
    View action = Button(std::move(label)).OnClick([installer, id = prompt.id, choice] {
      installer.Respond(id, choice);
    });
    if (!prompt.recommended || choice != *prompt.recommended) {
      action = SecondaryAction(std::move(action), theme);
    }
    actions.push_back(std::move(action));
  }
  return actions;
}

[[huxerui::composable]]
View RestartDialog(const InstallerHandle& installer, const InstallerPrompt& prompt) {
  const ThemeSpec& theme = UseTheme();
  return Column {
    Text(installer_strings::restart_title, TextRole::Title),
    Text(installer_strings::restart_confirmation).With(Foreground(theme.colors.on_surface_variant)),
    Flow(PromptActions(installer, prompt, theme)).With(Spacing(10.0F), MainAlign(MainAxisAlignment::End)),
  }.With(
      Frame{.width = 420.0F},
      Padding(24.0F),
      Spacing(16.0F),
      Background(theme.colors.surface_container_high),
      CornerRadius(theme.shapes.large)
  );
}

[[huxerui::composable]]
View InstallerContent() {
  const InstallerHandle installer = UseInstaller();
  const WindowHandle window = UseWindow();
  const TaskScope tasks = UseTaskScope();
  const ThemeSpec& theme = UseTheme();
  const InstallerStatus status = installer.Status();
  auto destination = UseState<std::optional<TextEditingValue>>(std::nullopt);
  auto desktop_shortcut = UseState<std::optional<bool>>(std::nullopt);
  StringVariant stage;
  StringVariant heading;
  std::vector<View> details;
  std::vector<View> actions;
  View uninstall;
  bool is_error_stage = false;

  const bool restart_prompt = status.prompt && status.prompt->kind == InstallerPromptKind::Restart;
  if (status.prompt && !restart_prompt) {
    is_error_stage = status.prompt->kind == InstallerPromptKind::ForceCloseApplications ||
                     status.prompt->kind == InstallerPromptKind::Error;
    stage = installer_strings::action_required;
    heading = installer_strings::setup_needs_attention;
    if (status.prompt->kind == InstallerPromptKind::CloseApplications) {
      details.push_back(Text(installer_strings::apps_running));
    } else if (status.prompt->kind == InstallerPromptKind::ForceCloseApplications) {
      details.push_back(Text(installer_strings::force_close_warning).With(Foreground(theme.colors.error)));
    } else if (status.prompt->kind == InstallerPromptKind::FilesInUse) {
      details.push_back(Text(installer_strings::files_in_use));
    }
    if (!status.prompt->message.empty()) {
      details.push_back(Text(status.prompt->message).With(Foreground(theme.colors.on_surface_variant)));
    }
    actions = PromptActions(installer, *status.prompt, theme);
  } else if (status.phase == InstallerPhase::Detecting) {
    stage = installer_strings::welcome;
    heading = installer_strings::preparing_setup;
    details.push_back(
        Text(installer_strings::checking_installed_version).With(Foreground(theme.colors.on_surface_variant))
    );
    details.push_back(ProgressBar(status.progress));
  } else if (status.phase == InstallerPhase::Ready &&
             status.product == InstallerProductState::NewerVersion) {
    is_error_stage = true;
    stage = installer_strings::version_check;
    heading = installer_strings::newer_version_installed;
    details.push_back(Text(installer_strings::remove_newer_version)
                          .With(Foreground(theme.colors.on_surface_variant)));
    actions.push_back(
        Button(installer_strings::close).OnClick([window] { window.Close(); }).With(Frame{.min_width = 112.0F})
    );
  } else if (status.phase == InstallerPhase::Ready && status.product == InstallerProductState::SameVersion) {
    stage = installer_strings::maintenance;
    heading = installer_strings::manage_installation;
    details.push_back(
        Text(installer_strings::already_installed).With(Foreground(theme.colors.on_surface_variant))
    );
    actions.push_back(
        SecondaryAction(Button(installer_strings::cancel).OnClick([window] { window.Close(); }), theme)
    );
    uninstall = SecondaryAction(
        Button(installer_strings::uninstall).OnClick([installer] { installer.Uninstall(); }), theme
    );
    actions.push_back(
        Button(installer_strings::repair)
            .OnClick([installer] { installer.Repair(); })
            .With(Frame{.min_width = 112.0F})
    );
  } else if (status.phase == InstallerPhase::Ready &&
             (status.product == InstallerProductState::Absent || status.product == InstallerProductState::Present)) {
    const bool is_update = status.product == InstallerProductState::Present;
    const TextEditingValue destination_value = destination->value_or(
        TextEditingValue::FromText(InstallPathText(status.default_destination))
    );
    const std::optional<std::filesystem::path> destination_path = ParseInstallPath(destination_value.text);
    const std::filesystem::path browse_initial = destination_path.value_or(status.default_destination);
    const bool create_desktop_shortcut =
        desktop_shortcut->value_or(status.default_create_desktop_shortcut);
    stage = is_update ? installer_strings::update_stage : installer_strings::installation;
    heading = is_update ? installer_strings::ready_to_update : installer_strings::ready_to_install;
    details.push_back(
        Text(is_update ? installer_strings::update_options : installer_strings::installation_options)
            .With(Foreground(theme.colors.on_surface_variant))
    );
    details.push_back(Row {
      TextField(destination_value)
          .Label(installer_strings::installation_folder)
          .Variant(TextFieldVariant::Outlined)
          .Validation(
              destination_path ? ValidationResult::None()
                               : ValidationResult::Invalid(installer_strings::invalid_installation_folder)
          )
          .OnChanged([destination](const TextEditingValue& value) { destination = value; })
          .With(Grow()),
      SecondaryAction(
          Button(installer_strings::browse).OnClick([installer, destination, browse_initial, tasks] {
            tasks.Launch([installer, destination, browse_initial]() -> Task<void> {
              const std::optional<std::filesystem::path> selected =
                  co_await installer.ChooseDestinationAsync(browse_initial);
              if (selected) {
                destination = TextEditingValue::FromText(InstallPathText(*selected));
              }
            });
          }),
          theme
      ),
    }.With(
        Spacing(10.0F),
        CrossAlign(destination_path ? CrossAxisAlignment::End : CrossAxisAlignment::Center)
    ));
    details.push_back(Row {
      Checkbox(installer_strings::create_desktop_shortcut, create_desktop_shortcut)
          .OnChanged([desktop_shortcut](bool enabled) { desktop_shortcut = enabled; }),
    }.With(CrossAlign(CrossAxisAlignment::Center)));
    actions.push_back(
        SecondaryAction(Button(installer_strings::cancel).OnClick([window] { window.Close(); }), theme)
    );
    actions.push_back(
        Button(is_update ? installer_strings::update : installer_strings::install)
            .OnClick([installer, destination_path, create_desktop_shortcut] {
              if (destination_path) {
                installer.Install({
                    .destination = *destination_path,
                    .create_desktop_shortcut = create_desktop_shortcut,
                });
              }
            })
            .With(Enabled(destination_path.has_value()), Frame{.min_width = 112.0F})
    );
  } else if (status.phase == InstallerPhase::Ready) {
    is_error_stage = true;
    stage = installer_strings::setup;
    heading = installer_strings::setup_could_not_continue;
    details.push_back(
        Text(installer_strings::installed_version_unknown).With(Foreground(theme.colors.on_surface_variant))
    );
    actions.push_back(
        Button(installer_strings::close).OnClick([window] { window.Close(); }).With(Frame{.min_width = 112.0F})
    );
  } else if (status.phase == InstallerPhase::Planning || status.phase == InstallerPhase::Applying ||
             status.phase == InstallerPhase::Canceling) {
    stage = installer_strings::installing;
    heading = installer_strings::installing_product;
    if (status.phase == InstallerPhase::Canceling) {
      stage = installer_strings::rollback;
      heading = installer_strings::canceling_and_rolling_back;
    } else if (status.action == InstallerAction::Repair) {
      stage = installer_strings::repairing;
      heading = installer_strings::repairing_product;
    } else if (status.action == InstallerAction::Uninstall) {
      stage = installer_strings::removing;
      heading = installer_strings::uninstalling_product;
    }
    StringVariant progress_message = status.current_package.empty()
                                         ? StringVariant(installer_strings::operation_may_take_a_moment)
                                         : StringVariant(status.current_package);
    details.push_back(Text(std::move(progress_message)).With(Foreground(theme.colors.on_surface_variant)));
    details.push_back(ProgressBar(status.progress));
    if (status.phase != InstallerPhase::Canceling) {
      actions.push_back(
          SecondaryAction(Button(installer_strings::cancel).OnClick([installer] { installer.Cancel(); }), theme)
      );
    }
  } else if (status.phase == InstallerPhase::Completed) {
    stage = installer_strings::complete;
    heading = status.action == InstallerAction::Uninstall ? installer_strings::application_removed
                                                          : installer_strings::installation_complete;
    StringVariant message;
    if (status.action == InstallerAction::Uninstall) {
      message = status.restart == InstallerRestart::Required ? installer_strings::application_removed_restart_message
                                                              : installer_strings::application_removed_message;
    } else {
      message = status.restart == InstallerRestart::Required
                    ? installer_strings::installation_complete_restart_message
                    : installer_strings::installation_complete_message;
    }
    details.push_back(Text(std::move(message)).With(Foreground(theme.colors.on_surface_variant)));
    actions.push_back(
        Button(installer_strings::close).OnClick([window] { window.Close(); }).With(Frame{.min_width = 112.0F})
    );
  } else if (status.phase == InstallerPhase::Canceled) {
    stage = installer_strings::canceled;
    heading = installer_strings::installation_canceled;
    details.push_back(
        Text(installer_strings::no_further_changes).With(Foreground(theme.colors.on_surface_variant))
    );
    actions.push_back(
        Button(installer_strings::close).OnClick([window] { window.Close(); }).With(Frame{.min_width = 112.0F})
    );
  } else if (status.failure) {
    is_error_stage = true;
    stage = installer_strings::setup_error;
    heading = installer_strings::installation_failed;
    const bool busy = status.failure->code == 1618 || status.failure->code == 0x80070652U;
    StringVariant message = busy ? StringVariant(installer_strings::installer_busy)
                                 : StringVariant(status.failure->message);
    details.push_back(Text(std::move(message)).With(Foreground(theme.colors.error)));
    actions.push_back(
        Button(installer_strings::close).OnClick([window] { window.Close(); }).With(Frame{.min_width = 112.0F})
    );
  }

  View title = Text(std::move(heading), TextRole::Title).With(FontSize(theme.typography.headline_small));
  if (status.phase == InstallerPhase::Completed) {
    title = Row {
      CompletionMark(theme),
      std::move(title).With(Grow()),
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center));
  }
  details.insert(details.begin(), std::move(title));

  std::vector<View> content;
  content.push_back(ScrollView {
    Column(std::move(details)).With(Spacing(16.0F), CrossAlign(CrossAxisAlignment::Stretch)),
  }.With(Grow()));
  if (!actions.empty()) {
    content.push_back(Divider());
    content.push_back(Row {
      std::move(uninstall),
      Flow(std::move(actions)).With(
          Spacing(10.0F),
          MainAlign(MainAxisAlignment::End),
          CrossAlign(CrossAxisAlignment::Center),
          Grow()
      ),
    }.With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Center)));
  }

  Dialog restart_dialog;
  if (restart_prompt) {
    restart_dialog = Dialog{
        .visible = true,
        .content = [installer, prompt = *status.prompt] { return RestartDialog(installer, prompt); },
        .dismiss_on_cancel = true,
        .on_dismiss_request = [installer, id = status.prompt->id] { installer.Respond(id, InstallerPromptChoice::No); },
    };
  }

  return Column {
    InstallerTitleBar(std::move(stage), is_error_stage, theme),
    Column(std::move(content)).With(
        Frame{.max_width = 840.0F},
        Padding(EdgeInsets::Symmetric(32.0F, 24.0F)),
        Spacing(16.0F),
        CrossAlign(CrossAxisAlignment::Stretch),
        Grow()
    ),
  }.With(CrossAlign(CrossAxisAlignment::Center), Background(theme.colors.surface), Grow(), std::move(restart_dialog));
}

View InstallerPage() {
  const bool dark = UseSystemThemeBrightness() == ThemeBrightness::Dark;
  return HuxerTheme {dark ? HuxerDarkThemeSpec() : HuxerLightThemeSpec(), InstallerContent()};
}

const Application application{
    InstallerPage,
    {
        .window = {
            .title = "Ariamist",
            .initial_size = {660.0F, 424.0F},
            .minimum_size = Size{600.0F, 400.0F},
            .chrome_mode = WindowChromeMode::Custom,
            .title_bar_height = kInstallerTitleBarHeight,
        },
        .show_debug_overlay = false,
        .window_hooks = {InstallInstallerSession},
    },
};
