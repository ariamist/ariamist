#pragma once

#include <string>
#include <string_view>

namespace ariamist::linux_host {

// Match only a direct invocation. Never promote a whole script or retry a failed command.
enum class Elevation { None, Sudo, Polkit };

inline Elevation ElevationFor(std::string_view command) {
  const auto start = command.find_first_not_of(" \t");
  if (start == command.npos) return Elevation::None;
  command.remove_prefix(start);
  const auto program = command.substr(0, command.find_first_of(" \t"));
  if (program == "sudo" || program == "/usr/bin/sudo" || program == "/bin/sudo") return Elevation::Sudo;
  if (program == "pkexec" || program == "/usr/bin/pkexec" || program == "/bin/pkexec") return Elevation::Polkit;
  return Elevation::None;
}

inline std::string DesktopCommand(std::string_view command, Elevation elevation) {
  if (elevation == Elevation::None) return std::string(command);
  const auto end = command.find_first_of(" \t", command.find_first_not_of(" \t"));
  const auto args = end == command.npos ? std::string{} : std::string(command.substr(end));
  // The user's shell still owns pipes and redirections. Only the leading program
  // uses the desktop authentication path. Do not create a reusable sudo timestamp.
  return (elevation == Elevation::Sudo ? "/usr/bin/sudo -A -k" :
          "/usr/bin/pkexec --disable-internal-agent --keep-cwd") + args;
}

} // namespace ariamist::linux_host
