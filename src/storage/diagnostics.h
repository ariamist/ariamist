#pragma once

#if ARIAMIST_DESKTOP
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace huxerui::agentkit { class SessionStore; }

namespace ariamist::diagnostics {
void Start(std::filesystem::path directory);
void InstallTerminationHandler();
#ifdef _WIN32
void InstallWindowsExceptionHandler(const std::filesystem::path& directory);
#endif
bool Enabled();
void Database(std::uint64_t schema, std::uint64_t revision, std::string_view commit);
std::shared_ptr<huxerui::agentkit::SessionStore> Observe(std::shared_ptr<huxerui::agentkit::SessionStore> store);
void Action(std::string_view operation, std::string_view session = {}, std::uint64_t sequence = 0);
std::string Report(std::string_view message);
bool CanSkip();
bool SkipOnRestart();
bool ShouldSkip(std::string session);
} // namespace ariamist::diagnostics
#endif
