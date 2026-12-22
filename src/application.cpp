#include <huxerui/alphavideo.h>
#include <huxerui/media_player.h>
#include "ui/shell.h"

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
            .chrome_mode = huxerui::WindowChromeMode::Custom,
            .title_bar_height = 48.0F,
#endif
        },
        .show_debug_overlay = false,
        .single_instance = true,
        .application_hooks = {
            huxerui::media::Install, huxerui::alphavideo::Install,
#if ARIAMIST_HAS_VAULT
            huxerui::securestorage::Install,
#endif
            InstallAgent, ariamist::InstallShell,
        },
    },
};
