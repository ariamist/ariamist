#include "workspace/desktop.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <memory>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

namespace ariamist {
namespace {
std::wstring Wide(std::string_view text) {
  if (text.empty() || text.size() > INT_MAX || text.contains('\0')) return {};
  const int size = static_cast<int>(text.size());
  int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
  if (!count) return {};
  std::wstring value(count, L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, value.data(), count) != count) return {};
  return value;
}

std::string Utf8(std::wstring_view text) {
  if (text.empty() || text.size() > INT_MAX) return {};
  int size = static_cast<int>(text.size());
  int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, nullptr, 0, nullptr, nullptr);
  if (!count) return {};
  std::string value(count, '\0');
  if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size,
                          value.data(), count, nullptr, nullptr) != count) return {};
  return value;
}
} // namespace

namespace workspace {
bool ValidText(std::string_view text) { return text.empty() || !Wide(text).empty(); }

bool Previewable(std::string_view text, bool multiline) {
  if (text.empty()) return true;
  auto wide = Wide(text);
  if (wide.empty()) return false;
  for (auto ch : wide) {
    if (multiline && (ch == '\r' || ch == '\n' || ch == '\t')) continue;
    if (ch < 32 || (ch >= 127 && ch <= 159) || ch == 0xad || ch == 0x061c || ch == 0xfeff ||
        (ch >= 0x200b && ch <= 0x200f) || (ch >= 0x2028 && ch <= 0x202e) ||
        (ch >= 0x2060 && ch <= 0x206f)) return false;
  }
  return true;
}

bool WindowsName(std::string_view name) {
  if (name.empty() || name.ends_with('.') || name.ends_with(' ') ||
      name.find_first_of("<>:\"/\\|?*") != std::string_view::npos) return false;
  auto stem = name.substr(0, name.find('.'));
  while (stem.ends_with(' ')) stem.remove_suffix(1);
  std::string key(stem);
  for (auto& ch : key) if ('a' <= ch && ch <= 'z') ch -= 'a' - 'A';
  if (key == "CON" || key == "NUL" || key == "AUX" || key == "PRN" || key == "CONIN$" || key == "CONOUT$") return false;
  if (key.starts_with("COM") || key.starts_with("LPT")) {
    auto suffix = key.substr(3);
    if ((suffix.size() == 1 && suffix.front() >= '0' && suffix.front() <= '9') ||
        suffix == "¹" || suffix == "²" || suffix == "³") return false;
  }
  return true;
}
} // namespace workspace

namespace desktop {
namespace kit = huxerui::agentkit;
namespace {
struct Close {
  void operator()(HANDLE handle) const { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, Close>;
using Info = BY_HANDLE_FILE_INFORMATION;
using Result = kit::AgentResult<std::string>;
const kit::AgentError denied{kit::ErrorCode::PermissionDenied, "Workspace operation denied."};
const kit::AgentError conflict{kit::ErrorCode::Conflict, "Target changed after preview."};
const kit::AgentError unknown{kit::ErrorCode::ResultUnknown, "Verify the target before retrying."};

std::string Identity(const Info& info) {
  return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(info.nFileIndexHigh) + ":" +
         std::to_string(info.nFileIndexLow) + ":" + std::to_string(info.ftCreationTime.dwHighDateTime) + ":" +
         std::to_string(info.ftCreationTime.dwLowDateTime);
}

std::string Version(const Info& info) {
  return Identity(info) + ":" + std::to_string(info.ftLastWriteTime.dwHighDateTime) + ":" +
         std::to_string(info.ftLastWriteTime.dwLowDateTime) + ":" + std::to_string(info.nFileSizeLow);
}

bool Inspect(HANDLE handle, const std::wstring& path, Info& info, bool folder, bool selected = false) {
  if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK ||
      !GetFileInformationByHandle(handle, &info)) return false;
  auto flags = info.dwFileAttributes;
  if (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE) ||
      (!selected && (flags & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) ||
      bool(flags & FILE_ATTRIBUTE_DIRECTORY) != folder ||
      (!folder && (info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow > limit))) return false;
  // Compare the resolved spelling too, so short aliases cannot name a hidden entry.
  std::wstring actual(path.size() + 1, L'\0');
  auto length = GetFinalPathNameByHandleW(handle, actual.data(), static_cast<DWORD>(actual.size()), FILE_NAME_NORMALIZED);
  return length == path.size() && CompareStringOrdinal(actual.data(), length, path.data(), length, TRUE) == CSTR_EQUAL;
}

// Keep every ancestor open without delete sharing until the operation is finished.
struct Path {
  std::vector<Handle> parents;
  std::wstring full;
  std::string id;

  bool Pin(bool selected) {
    Handle dir(CreateFileW(full.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    Info info{};
    if (!Inspect(dir.get(), full, info, true, selected)) return false;
    id = Identity(info);
    parents.push_back(std::move(dir));
    return true;
  }

  bool Root(const std::string& path) {
    if (path.size() > 32760 || !workspace::Previewable(path) || path.size() < 3 || path[1] != ':' ||
        !(('A' <= path[0] && path[0] <= 'Z') || ('a' <= path[0] && path[0] <= 'z'))) return false;
    auto normalized = path;
    std::ranges::replace(normalized, '\\', '/');
    if (normalized[2] != '/') return false;
    auto drive = Wide(normalized.substr(0, 2)) + L"\\";
    if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) return false;
    full = L"\\\\?\\" + drive;
    if (!Pin(true)) return false;
    std::string_view rest(normalized);
    rest.remove_prefix(3);
    if (rest.ends_with('/')) rest.remove_suffix(1);
    return Descend(rest, true);
  }

  void Append(std::string_view name) {
    if (!full.ends_with(L'\\')) full += L'\\';
    full += Wide(name);
  }

  bool Descend(std::string_view relative, bool selected = false) {
    while (!relative.empty()) {
      auto slash = relative.find('/');
      auto part = relative.substr(0, slash);
      if (!workspace::WindowsName(part)) return false;
      Append(part);
      if (!Pin(selected)) return false;
      if (slash == std::string_view::npos) break;
      relative.remove_prefix(slash + 1);
    }
    return true;
  }

  bool Target(const Directory& root, const std::string& relative) {
    if (!WorkspaceAccess::ValidPath(relative) || !Root(root.path) || id != root.identity) return false;
    auto slash = relative.rfind('/');
    if (slash != std::string::npos && !Descend(relative.substr(0, slash))) return false;
    Append(relative.substr(slash + 1));
    return true;
  }
};

struct CurrentUser {
  std::vector<std::byte> buffer;

  PSID Sid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return nullptr;
    Handle token(raw);
    DWORD count = 0;
    GetTokenInformation(raw, TokenUser, nullptr, 0, &count);
    if (!count) return nullptr;
    buffer.resize(count);
    if (!GetTokenInformation(raw, TokenUser, buffer.data(), count, &count)) return nullptr;
    return reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
  }
};

bool Owned(HANDLE handle) {
  CurrentUser user;
  auto sid = user.Sid();
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR security = nullptr;
  if (!sid || GetSecurityInfo(handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                              nullptr, nullptr, &security) != ERROR_SUCCESS) return false;
  bool matches = owner && EqualSid(owner, sid);
  LocalFree(security);
  return matches;
}

std::optional<FileSnapshot> Snapshot(const std::wstring& path, std::stop_token stop, bool editable = false) {
  if (stop.stop_requested()) return {};
  Handle file(CreateFileW(path.c_str(), GENERIC_READ | (editable ? GENERIC_WRITE | DELETE : 0),
                          FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  Info info{}, end{};
  if (!Inspect(file.get(), path, info, false) || (editable &&
      ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) || !Owned(file.get()))))
    return {};
  std::string text(info.nFileSizeLow, '\0');
  DWORD read = 0;
  if (!ReadFile(file.get(), text.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow ||
      stop.stop_requested() || !workspace::ValidText(text) || !Inspect(file.get(), path, end, false) ||
      Version(info) != Version(end)) return {};
  auto version = Version(info) + ":" + Digest(text);
  return FileSnapshot{std::move(text), std::move(version)};
}

struct PrivateAccess {
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
  PrivateAccess() {
    CurrentUser user;
    auto sid = user.Sid();
    LPWSTR value = nullptr;
    if (!sid || !ConvertSidToStringSidW(sid, &value)) return;
    std::wstring dacl = std::wstring(L"D:P(A;OICI;FA;;;") + value + L")(A;OICI;FA;;;SY)";
    LocalFree(value);
    ConvertStringSecurityDescriptorToSecurityDescriptorW(
        dacl.c_str(), SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr);
  }
  ~PrivateAccess() { LocalFree(attributes.lpSecurityDescriptor); }
  PrivateAccess(const PrivateAccess&) = delete;
};

bool Missing(const Path& path) {
  return GetFileAttributesW(path.full.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
}

kit::AgentResult<CommandOutput> RunShellWindows(const std::wstring& cwd, const std::string& command,
    std::stop_token stop, std::stop_token revoked, std::chrono::milliseconds timeout) {
  using CommandResult = kit::AgentResult<CommandOutput>;
  constexpr std::size_t limit = 128 * 1024;
  if (stop.stop_requested() || revoked.stop_requested())
    return CommandResult::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  auto wide_command = Wide(command);
  if (wide_command.empty()) return CommandResult::Failure({kit::ErrorCode::InvalidArgument, "Command is empty."});
  std::wstring shell;
  wchar_t comspec[MAX_PATH]{};
  if (GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH)) shell = comspec;
  else shell = L"cmd.exe";
  std::wstring line = L"\"" + shell + L"\" /d /s /c \"" + wide_command + L"\"";
  std::vector<wchar_t> mutable_line(line.begin(), line.end());
  mutable_line.push_back(L'\0');
  SECURITY_ATTRIBUTES pipe_access{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE read_pipe = nullptr, write_pipe = nullptr;
  if (!CreatePipe(&read_pipe, &write_pipe, &pipe_access, 0))
    return CommandResult::Failure({kit::ErrorCode::Unsupported, "Shell unavailable."});
  SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW startup{sizeof(STARTUPINFOW)};
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = write_pipe;
  startup.hStdError = write_pipe;
  PROCESS_INFORMATION process{};
  auto job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  const BOOL created = CreateProcessW(nullptr, mutable_line.data(), nullptr, nullptr, TRUE,
      CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, cwd.c_str(), &startup, &process);
  CloseHandle(write_pipe);
  if (!created) {
    CloseHandle(read_pipe);
    if (job) CloseHandle(job);
    return CommandResult::Failure({kit::ErrorCode::Unsupported, "Shell unavailable."});
  }
  if (job) AssignProcessToJobObject(job, process.hProcess);
  ResumeThread(process.hThread);
  CloseHandle(process.hThread);
  std::string output;
  std::atomic<bool> truncated = false;
  std::thread reader([read_pipe, &output, &truncated] {
    std::array<char, 8192> buffer{};
    DWORD count = 0;
    while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) && count) {
      const auto room = output.size() < limit ? limit - output.size() : 0;
      const auto take = std::min(room, static_cast<std::size_t>(count));
      if (take) output.append(buffer.data(), take);
      if (take < static_cast<std::size_t>(count)) truncated = true;
    }
    CloseHandle(read_pipe);
  });
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  bool expired = false;
  bool cancelled = false;
  while (WaitForSingleObject(process.hProcess, 50) == WAIT_TIMEOUT) {
    if (stop.stop_requested() || revoked.stop_requested()) { cancelled = true; break; }
    if (std::chrono::steady_clock::now() >= deadline) { expired = true; break; }
  }
  if (cancelled || expired) {
    if (job) TerminateJobObject(job, 1);
    else TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, INFINITE);
  }
  DWORD exit_code = 1;
  GetExitCodeProcess(process.hProcess, &exit_code);
  CloseHandle(process.hProcess);
  if (job) CloseHandle(job);
  if (reader.joinable()) reader.join();
  if (expired) return CommandResult::Failure({kit::ErrorCode::DeadlineExceeded, "Command timed out."});
  if (cancelled) return CommandResult::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  return CommandResult::Success(CommandOutput{static_cast<int>(exit_code), std::move(output), truncated.load()});
}
} // namespace

std::optional<Directory> InspectDirectory(std::string path) {
  Path root;
  if (!root.Root(path)) return {};
  return Directory{std::move(path), root.id};
}

std::optional<FileSnapshot> InspectFile(Directory directory, std::string path, std::stop_token stop) {
  Path file;
  if (!file.Target(directory, path)) return {};
  return Snapshot(file.full, stop);
}

bool Visit(const Directory& directory, const std::string& path, const Visitor& visitor) {
  Path folder;
  if (!folder.Root(directory.path) || folder.id != directory.identity) return false;
  if (!path.empty()) {
    if (!WorkspaceAccess::ValidPath(path)) return false;
    if (!folder.Descend(path)) return GetLastError() == ERROR_FILE_NOT_FOUND;
  }
  folder.Append("*");
  WIN32_FIND_DATAW entry{};
  auto find = FindFirstFileW(folder.full.c_str(), &entry);
  if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
  struct Guard { HANDLE handle; ~Guard() { FindClose(handle); } } guard{find};
  do {
    auto kind = Kind::Skip;
    auto name = Utf8(entry.cFileName);
    if (!name.empty() && !name.starts_with('.') && !(entry.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE)))
      kind = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? Kind::Directory : Kind::File;
    if (!visitor(name, kind)) return false;
  } while (FindNextFileW(find, &entry));
  return GetLastError() == ERROR_NO_MORE_FILES;
}

std::optional<std::vector<DirectoryEntry>> List(Directory directory, std::string path, std::stop_token stop) {
  if (stop.stop_requested() || (!path.empty() && !WorkspaceAccess::ValidPath(path))) return {};
  std::vector<DirectoryEntry> entries;
  int budget = 512;
  if (!Visit(directory, path, [&](std::string_view name, Kind kind) {
    if (stop.stop_requested()) return false;
    if (--budget < 0) return false;
    if (kind == Kind::Skip || !WorkspaceAccess::ValidPath(name)) return true;
    entries.push_back({std::string(name), kind == Kind::Directory});
    return true;
  })) return {};
  std::ranges::sort(entries, [](const DirectoryEntry& a, const DirectoryEntry& b) {
    if (a.directory != b.directory) return a.directory > b.directory;
    return a.name < b.name;
  });
  return entries;
}

bool Absent(Directory directory, std::string name) {
  Path target;
  return target.Target(directory, name) && Missing(target);
}

Result Create(Directory directory, std::string path, std::string text, std::stop_token stop) {
  Path target;
  if (stop.stop_requested() || text.size() > limit || !workspace::ValidText(text) || !target.Target(directory, path))
    return Result::Failure(denied);
  if (!Missing(target)) return Result::Failure(conflict);
  PrivateAccess access;
  if (!access.attributes.lpSecurityDescriptor) return Result::Failure(denied);
  Handle file(CreateFileW(target.full.c_str(), GENERIC_WRITE, 0, &access.attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) return Result::Failure(denied);
  DWORD written = 0;
  if (!WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) ||
      written != text.size() || !FlushFileBuffers(file.get())) return Result::Failure(denied);
  file.reset();
  auto after = Snapshot(target.full, {}, false);
  if (!after) return Result::Failure(unknown);
  return Result::Success(std::move(after->version));
}

Result Replace(Directory directory, Replacement patch, std::stop_token stop) {
  const auto cancelled = [&] { return stop.stop_requested() || patch.revoked.stop_requested(); };
  Path file;
  if (cancelled() || patch.text.size() > limit || !workspace::ValidText(patch.text) ||
      !file.Target(directory, patch.path)) return Result::Failure(denied);
  auto current = Snapshot(file.full, stop, true);
  if (!current || current->version != patch.expected_version) return Result::Failure(conflict);
  auto temp = file.full.substr(0, file.full.rfind(L'\\') + 1) + L".ariamist-" + Wide(kit::NewCommandId().value);
  PrivateAccess access;
  if (cancelled() || !access.attributes.lpSecurityDescriptor) return Result::Failure(denied);
  Handle output(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, &access.attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (output.get() == INVALID_HANDLE_VALUE) return Result::Failure(denied);
  struct Cleanup {
    Handle& output;
    std::wstring path;
    ~Cleanup() { output.reset(); if (!path.empty()) DeleteFileW(path.c_str()); }
  } cleanup{output, temp};
  DWORD written = 0;
  if (!WriteFile(output.get(), patch.text.data(), static_cast<DWORD>(patch.text.size()), &written, nullptr) ||
      written != patch.text.size() || !FlushFileBuffers(output.get())) return Result::Failure(denied);
  output.reset();
  auto staged = Snapshot(temp, stop);
  auto checked = Snapshot(file.full, stop, true);
  if (!staged || staged->text != patch.text || !checked || checked->version != patch.expected_version)
    return Result::Failure(conflict);
  if (cancelled()) return Result::Failure(denied);
  // Require successful ACL and metadata merge. Do not fall back to remove-then-move.
  if (!ReplaceFileW(file.full.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr)) return Result::Failure(unknown);
  cleanup.path.clear();
  auto after = Snapshot(file.full, {});
  if (!after || after->text != patch.text) return Result::Failure(unknown);
  return Result::Success(std::move(after->version));
}

kit::AgentResult<CommandOutput> RunCommand(Directory directory, CommandPlan plan, std::stop_token stop) {
  using CommandResult = kit::AgentResult<CommandOutput>;
  const auto cancelled = [&] { return stop.stop_requested() || plan.revoked.stop_requested(); };
  Path root;
  if (cancelled() || !root.Root(directory.path) || root.id != directory.identity || (!plan.shell && !WorkspaceAccess::ValidPath(plan.path)))
    return CommandResult::Failure(denied);
  if (plan.shell) return RunShellWindows(root.full, plan.command, stop, plan.revoked, plan.timeout);
  Path target;
  if (!target.Target(directory, plan.path)) return CommandResult::Failure(denied);
  if (plan.command == "wc_lines") {
    auto file = Snapshot(target.full, stop);
    if (!file || file->version != plan.baseline) return CommandResult::Failure(conflict);
    if (cancelled()) return CommandResult::Failure(denied);
    return CommandResult::Success(CommandOutput{0, std::to_string(std::ranges::count(file->text, '\n')), false});
  }
  if (plan.command != "mkdir" || plan.path.contains('/')) return CommandResult::Failure(denied);
  if (!Missing(target)) return CommandResult::Failure(conflict);
  PrivateAccess access;
  if (!access.attributes.lpSecurityDescriptor || cancelled() || !CreateDirectoryW(target.full.c_str(), &access.attributes))
    return CommandResult::Failure(denied);
  if (!target.Pin(false)) return CommandResult::Failure(unknown);
  return CommandResult::Success(CommandOutput{0, target.id, false});
}
} // namespace desktop
} // namespace ariamist
