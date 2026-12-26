#include <huxerui/alphavideo.h>
#include <huxerui/media_player.h>
#include <huxerui/speech.h>
#include <huxerui/terminal.h>
#include <huxerui/webview.h>
#include "ui/shell.h"
#include "ui/workspace.h"
#if ARIAMIST_HAS_GIT
#include <huxerui/git.h>
#endif
#if ARIAMIST_HAS_PLUGINS
#include "plugins/plugins.h"
#endif

#if ARIAMIST_HAS_VAULT
#include <huxerui/securestorage.h>
#endif

huxerui::View App();
void InstallAgent(huxerui::ApplicationContext& context);

const huxerui::Application application{
    App,
    {
        .window = {
            .title = "Ariamist",
            .initial_size = {1080.0F, 760.0F},
#if ARIAMIST_DESKTOP
            .minimum_size = huxerui::Size{480.0F, 360.0F},
#if defined(__APPLE__)
            .chrome_mode = huxerui::WindowChromeMode::Custom,
#else
            .chrome_mode = huxerui::WindowChromeMode::None,
#endif
            .title_bar_height = 48.0F,
#elif !defined(__EMSCRIPTEN__)
            .content_mode = huxerui::WindowContentMode::EdgeToEdge,
#endif
        },
#if !ARIAMIST_DESKTOP && !defined(__EMSCRIPTEN__)
        // Wider phones can exceed the default 840 DIP breakpoint in landscape.
        .viewport_breakpoints = {.expanded_width = 1024.0F},
#endif
        .show_debug_overlay = false,
        .single_instance = true,
        .application_hooks = {
            huxerui::media::Install, huxerui::alphavideo::Install,
            huxerui::InstallWebView, huxerui::terminal::Install, huxerui::speech::Install,
#if ARIAMIST_HAS_GIT
            huxerui::git::Install,
#endif
#if ARIAMIST_HAS_VAULT
            huxerui::securestorage::Install,
#endif
            InstallAgent, ariamist::InstallShell,
#if ARIAMIST_HAS_GIT
            ariamist::InstallGit,
#endif
            ariamist::InstallSpeech,
#if ARIAMIST_HAS_PLUGINS
            ariamist::InstallPlugins,
#endif
        },
    },
};
