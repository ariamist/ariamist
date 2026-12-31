#include "workspace/desktop.h"
#include "workspace/preview.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <memory>
#include <mutex>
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

bool IsValidUtf8(std::string_view text) {
  if (text.empty()) return true;
  if (text.size() > INT_MAX) return false;
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0;
}

std::string DecodeCodePage(std::string_view raw, UINT code_page, DWORD flags) {
  if (raw.empty() || raw.size() > INT_MAX) return {};
  const int size = static_cast<int>(raw.size());
  const int wide_count = MultiByteToWideChar(code_page, flags, raw.data(), size, nullptr, 0);
  if (!wide_count) return {};
  std::wstring wide(wide_count, L'\0');
  if (MultiByteToWideChar(code_page, flags, raw.data(), size, wide.data(), wide_count) != wide_count) return {};
  const int utf8_count = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, nullptr, 0, nullptr, nullptr);
  if (!utf8_count) return {};
  std::string out(utf8_count, '\0');
  if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, out.data(), utf8_count, nullptr, nullptr) != utf8_count)
    return {};
  return out;
}

std::string DecodeShellOutput(std::string_view raw) {
  if (raw.empty()) return {};
  if (IsValidUtf8(raw)) return std::string(raw);
  if (auto oem = DecodeCodePage(raw, GetOEMCP(), MB_ERR_INVALID_CHARS); !oem.empty()) return oem;
  if (auto acp = DecodeCodePage(raw, GetACP(), MB_ERR_INVALID_CHARS); !acp.empty()) return acp;
  if (auto lossy = DecodeCodePage(raw, GetOEMCP(), 0); !lossy.empty()) return lossy;
  return DecodeCodePage(raw, CP_UTF8, 0);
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

bool Inspect(HANDLE handle, const std::wstring& path, Info& info, bool folder, bool selected = false,
             std::size_t maximum = limit) {
  if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK ||
      !GetFileInformationByHandle(handle, &info)) return false;
  auto flags = info.dwFileAttributes;
  if (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE) ||
      (!selected && (flags & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) ||
      bool(flags & FILE_ATTRIBUTE_DIRECTORY) != folder ||
      (!folder && (info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow > maximum))) return false;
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
    if (!WorkspaceAccess::ValidPath(relative, true) || !Root(root.path) || id != root.identity) return false;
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

std::optional<FileSnapshot> Snapshot(const std::wstring& path, std::stop_token stop, bool editable = false,
                                     const PreviewFormat* preview = nullptr) {
  const auto maximum = preview ? preview->bytes : limit;
  if (stop.stop_requested()) return {};
  Handle file(CreateFileW(path.c_str(), GENERIC_READ | (editable ? GENERIC_WRITE | DELETE : 0),
                          FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  Info info{}, end{};
  if (!Inspect(file.get(), path, info, false, false, maximum) || (editable &&
      ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) || !Owned(file.get()))))
    return {};
  std::string text(info.nFileSizeLow, '\0');
  DWORD read = 0;
  if (!ReadFile(file.get(), text.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow ||
      stop.stop_requested() || ((!preview || preview->IsText()) && !workspace::ValidText(text)) ||
      !Inspect(file.get(), path, end, false, false, maximum) ||
      Version(info) != Version(end)) return {};
  if (preview && preview->kind != PreviewKind::Office) return FileSnapshot{std::move(text), {}};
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

std::wstring LowerWide(std::wstring_view text) {
  std::wstring out(text);
  for (auto& ch : out) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<wchar_t>(ch - 'A' + 'a');
  }
  return out;
}

std::wstring ShellBasenameLower(std::wstring_view path) {
  const auto pos = path.find_last_of(L"\\/");
  return LowerWide(pos == std::wstring_view::npos ? path : path.substr(pos + 1));
}

bool FileExists(const std::wstring& path) {
  if (path.empty()) return false;
  const DWORD attrs = GetFileAttributesW(path.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring EnvVar(const wchar_t* name) {
  const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
  if (!needed) return {};
  std::wstring value(needed, L'\0');
  const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
  if (!written || written >= needed) return {};
  value.resize(written);
  return value;
}

std::wstring FindOnPath(const wchar_t* exe) {
  wchar_t buffer[MAX_PATH]{};
  const DWORD length = SearchPathW(nullptr, exe, nullptr, MAX_PATH, buffer, nullptr);
  if (!length || length >= MAX_PATH) return {};
  return std::wstring(buffer, length);
}

// PowerShell and bash receive one argv entry after -Command/-c. Double
// backslashes before a literal quote and before the closing delimiter.
std::wstring QuoteCommandArgument(std::wstring_view command) {
  std::wstring result = L"\"";
  std::size_t slashes = 0;
  for (wchar_t c : command) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    result += c;
  }
  result.append(slashes * 2, L'\\');
  result += L'"';
  return result;
}

std::wstring BuildShellCommandLine(const std::wstring& shell, const std::wstring& wide_command) {
  const auto base = ShellBasenameLower(shell);
  if (base == L"pwsh.exe" || base == L"powershell.exe") {
    return L"\"" + shell + L"\" -NoLogo -NoProfile -NonInteractive -Command " + QuoteCommandArgument(wide_command);
  }
  if (base == L"bash.exe") {
    return L"\"" + shell + L"\" -c " + QuoteCommandArgument(wide_command);
  }
  if (base == L"wsl.exe") {
    return L"\"" + shell + L"\" -- sh -c " + QuoteCommandArgument(wide_command);
  }
  return L"\"" + shell + L"\" /d /s /c \"" + wide_command + L"\"";
}

kit::AgentResult<CommandOutput> RunShellWindows(const std::wstring& cwd, const std::string& command,
    std::stop_token stop, std::stop_token revoked, std::chrono::milliseconds timeout,
    const std::string& shell_override, const std::function<void(std::string_view)>& stream) {
  using CommandResult = kit::AgentResult<CommandOutput>;
  constexpr std::size_t limit = 128 * 1024;
  if (stop.stop_requested() || revoked.stop_requested())
    return CommandResult::Failure({kit::ErrorCode::AlreadyClosed, "Command cancelled."});
  auto wide_command = Wide(command);
  if (wide_command.empty()) return CommandResult::Failure({kit::ErrorCode::InvalidArgument, "Command is empty."});
  std::wstring shell;
  if (!shell_override.empty()) {
    shell = Wide(shell_override);
    if (!FileExists(shell)) {
      return CommandResult::Failure(
          {kit::ErrorCode::Unsupported, "Selected terminal is unavailable. Update it in Settings."});
    }
  } else {
    shell = EnvVar(L"ComSpec");
    if (shell.empty()) shell = L"cmd.exe";
  }
  std::wstring line = BuildShellCommandLine(shell, wide_command);
  std::vector<wchar_t> mutable_line(line.begin(), line.end());
  mutable_line.push_back(L'\0');
  // Prevent concurrent shell launches from inheriting each other's write handles.
  static std::mutex launch_mutex;
  std::unique_lock launch(launch_mutex);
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
  const bool guarded = job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  std::wstring plain_cwd = cwd;
  if (plain_cwd.size() >= 7 && plain_cwd.starts_with(L"\\\\?\\") &&
      ((plain_cwd[4] >= 'A' && plain_cwd[4] <= 'Z') || (plain_cwd[4] >= 'a' && plain_cwd[4] <= 'z')) &&
      plain_cwd[5] == ':' && plain_cwd[6] == L'\\' && plain_cwd.size() - 4 < MAX_PATH) {
    plain_cwd.erase(0, 4);
  }
  const BOOL created = CreateProcessW(nullptr, mutable_line.data(), nullptr, nullptr, TRUE,
      CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, plain_cwd.c_str(), &startup, &process);
  CloseHandle(write_pipe);
  launch.unlock();
  if (!created) {
    CloseHandle(read_pipe);
    if (job) CloseHandle(job);
    return CommandResult::Failure({kit::ErrorCode::Unsupported, "Shell unavailable."});
  }
  if (!guarded || !AssignProcessToJobObject(job, process.hProcess) || ResumeThread(process.hThread) == DWORD(-1)) {
    TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    if (job) CloseHandle(job);
    return CommandResult::Failure({kit::ErrorCode::Unsupported, "Cannot manage the shell process tree."});
  }
  if (stream) stream({});
  CloseHandle(process.hThread);
  std::string output;
  std::atomic<bool> truncated = false;
  std::thread reader([read_pipe, &output, &truncated, &stream] {
    std::array<char, 8192> buffer{};
    DWORD count = 0;
    while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) && count) {
      if (stream) stream({buffer.data(), static_cast<std::size_t>(count)});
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
    if (timeout.count() > 0 && std::chrono::steady_clock::now() >= deadline) { expired = true; break; }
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
  return CommandResult::Success(CommandOutput{static_cast<int>(exit_code), DecodeShellOutput(output), truncated.load()});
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

std::optional<FileSnapshot> OfficeSnapshot(Directory directory, std::string path, std::stop_token stop) {
  const auto format = FileFormat(path);
  if (format.kind != PreviewKind::Office || !WorkspaceAccess::ValidPath(path)) return {};
  Path file;
  if (!file.Target(directory, path)) return {};
  return Snapshot(file.full, stop, false, &format);
}

std::optional<std::string> Preview(Directory directory, std::string path, std::stop_token stop) {
  Path file;
  if (!file.Target(directory, path)) return {};
  const auto format = FileFormat(path);
  auto data = Snapshot(file.full, stop, false, &format);
  if (!data) return {};
  return std::move(data->text);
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

Result CreateData(Directory directory, std::string path, std::string text, std::stop_token stop,
                       const PreviewFormat* format) {
  Path target;
  if (stop.stop_requested() || (!format && (text.size() > limit || !workspace::ValidText(text))) ||
      !target.Target(directory, path))
    return Result::Failure(denied);
  if (!Missing(target)) return Result::Failure(conflict);
  PrivateAccess access;
  if (!access.attributes.lpSecurityDescriptor) return Result::Failure(denied);
  Handle file(CreateFileW(target.full.c_str(), GENERIC_WRITE, 0, &access.attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) return Result::Failure(denied);
  DWORD written = 0;
  if (!WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) ||
      written != text.size() || !FlushFileBuffers(file.get()) || stop.stop_requested()) {
    file.reset();
    DeleteFileW(target.full.c_str());
    return Result::Failure(denied);
  }
  file.reset();
  auto after = Snapshot(target.full, {}, false, format);
  if (!after) return Result::Failure(unknown);
  return Result::Success(std::move(after->version));
}

Result ReplaceData(Directory directory, Replacement patch, std::stop_token stop,
                        const PreviewFormat* format) {
  const auto cancelled = [&] { return stop.stop_requested() || patch.revoked.stop_requested(); };
  Path file;
  if (cancelled() || (!format && (patch.text.size() > limit || !workspace::ValidText(patch.text))) ||
      !file.Target(directory, patch.path)) return Result::Failure(denied);
  auto current = Snapshot(file.full, stop, true, format);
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
  auto staged = Snapshot(temp, stop, false, format);
  auto checked = Snapshot(file.full, stop, true, format);
  if (!staged || staged->text != patch.text || !checked || checked->version != patch.expected_version)
    return Result::Failure(conflict);
  if (cancelled()) return Result::Failure(denied);
  // Require successful ACL and metadata merge. Do not fall back to remove-then-move.
  if (!ReplaceFileW(file.full.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr)) return Result::Failure(unknown);
  cleanup.path.clear();
  auto after = Snapshot(file.full, {}, false, format);
  if (!after || after->text != patch.text) return Result::Failure(unknown);
  return Result::Success(std::move(after->version));
}

std::vector<ShellOption> ListShells() {
  std::vector<ShellOption> result;
  std::vector<std::wstring> seen;
  auto add = [&](std::wstring path, std::string display) {
    if (!FileExists(path)) return;
    const auto key = LowerWide(path);
    if (std::ranges::find(seen, key) != seen.end()) return;
    seen.push_back(key);
    auto utf8_path = Utf8(path);
    if (utf8_path.empty()) return;
    result.push_back({std::move(utf8_path), std::move(display)});
  };
  wchar_t sysdir[MAX_PATH]{};
  const std::wstring system_root = GetSystemDirectoryW(sysdir, MAX_PATH) ? std::wstring(sysdir) : std::wstring{};
  const auto comspec = EnvVar(L"ComSpec");
  if (!comspec.empty()) add(comspec, "Command Prompt");
  if (!system_root.empty()) add(system_root + L"\\cmd.exe", "Command Prompt");
  if (!system_root.empty()) add(system_root + L"\\WindowsPowerShell\\v1.0\\powershell.exe", "Windows PowerShell");
  if (const auto pwsh = FindOnPath(L"pwsh.exe"); !pwsh.empty()) add(pwsh, "PowerShell");
  if (const auto pf = EnvVar(L"ProgramFiles"); !pf.empty()) {
    add(pf + L"\\PowerShell\\7\\pwsh.exe", "PowerShell 7");
    add(pf + L"\\Git\\bin\\bash.exe", "Git Bash");
  }
  if (const auto pf86 = EnvVar(L"ProgramFiles(x86)"); !pf86.empty()) {
    add(pf86 + L"\\Git\\bin\\bash.exe", "Git Bash");
  }
  if (const auto local = EnvVar(L"LOCALAPPDATA"); !local.empty()) {
    add(local + L"\\Programs\\Git\\bin\\bash.exe", "Git Bash");
  }
  if (!system_root.empty()) add(system_root + L"\\wsl.exe", "WSL");
  return result;
}

kit::AgentResult<CommandOutput> RunCommand(Directory directory, CommandPlan plan, std::stop_token stop) {
  using CommandResult = kit::AgentResult<CommandOutput>;
  const auto cancelled = [&] { return stop.stop_requested() || plan.revoked.stop_requested(); };
  Path root;
  if (cancelled() || !root.Root(directory.path) || root.id != directory.identity || (!plan.shell && !WorkspaceAccess::ValidPath(plan.path)))
    return CommandResult::Failure(denied);
  if (plan.shell) return RunShellWindows(root.full, plan.command, stop, plan.revoked, plan.timeout, plan.executable, plan.stream);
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
