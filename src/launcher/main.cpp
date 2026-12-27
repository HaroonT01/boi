// BOIII-style standalone launcher for bo1-client.
// Starts BlackOps.exe / BlackOpsMP.exe suspended, injects bo1-client.dll before the
// game's entry point executes (so all IAT hooks and component_loader::post_load run
// before CRT/WinMain), then resumes the game.
#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <string>
#include <vector>

namespace {
std::wstring quote_arg(const std::wstring &arg) {
  if (arg.empty() || arg.find_first_of(L" \t\"") == std::wstring::npos) {
    return arg;
  }
  std::wstring out = L"\"";
  for (const wchar_t c : arg) {
    if (c == L'"') {
      out += L"\\\"";
    } else {
      out.push_back(c);
    }
  }
  out.push_back(L'"');
  return out;
}

void print_usage() {
  std::fwprintf(stderr,
                L"Usage: bo1-client.exe [options] [-- game args...]\n"
                L"  -sp, -zm, --zombies  Launch BlackOps.exe (SP + Zombies)\n"
                L"  -mp, --multiplayer   Launch BlackOpsMP.exe (default)\n"
                L"  -exe <path>          Launch a specific executable\n"
                L"  -dir <path>          Game working directory\n"
                L"  -dll <path>          Client DLL to inject (default: bo1-client.dll next to launcher)\n"
                L"  -selftest            Set BO1_CLIENT_SELFTEST=1\n"
                L"  -noconsole           Set BO1_CLIENT_NOCONSOLE=1\n"
                L"  -realsteam           Set BO1_CLIENT_REAL_STEAM=1\n"
                L"  -dedicated           Launch MP in dedicated server mode (+set dedicated 2)\n"
                L"  -port <port>         Set server UDP port (+set net_port <port>)\n"
                L"  -config <cfg>        Server config file to execute on startup (default: dedicated.cfg)\n"
                L"  -no-wait             Return immediately after resuming the game\n");
}

bool inject_before_entry(const HANDLE process, const std::wstring &dll_path, DWORD &out_remote_module) {
  const size_t bytes = (dll_path.size() + 1) * sizeof(wchar_t);
  void *remote_mem = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!remote_mem) {
    std::fwprintf(stderr, L"[launcher] VirtualAllocEx failed (%lu)\n", GetLastError());
    return false;
  }

  SIZE_T written = 0;
  if (!WriteProcessMemory(process, remote_mem, dll_path.c_str(), bytes, &written) || written != bytes) {
    std::fwprintf(stderr, L"[launcher] WriteProcessMemory failed (%lu)\n", GetLastError());
    VirtualFreeEx(process, remote_mem, 0, MEM_RELEASE);
    return false;
  }

  const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
  const auto load_library_w =
      reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<void *>(GetProcAddress(kernel32, "LoadLibraryW")));
  if (!load_library_w) {
    std::fwprintf(stderr, L"[launcher] could not locate LoadLibraryW\n");
    VirtualFreeEx(process, remote_mem, 0, MEM_RELEASE);
    return false;
  }

  const HANDLE remote_thread = CreateRemoteThread(process, nullptr, 0, load_library_w, remote_mem, 0, nullptr);
  if (!remote_thread) {
    std::fwprintf(stderr, L"[launcher] CreateRemoteThread failed (%lu)\n", GetLastError());
    VirtualFreeEx(process, remote_mem, 0, MEM_RELEASE);
    return false;
  }

  const DWORD wait = WaitForSingleObject(remote_thread, 30000);
  out_remote_module = 0;
  GetExitCodeThread(remote_thread, &out_remote_module);
  CloseHandle(remote_thread);
  VirtualFreeEx(process, remote_mem, 0, MEM_RELEASE);

  if (wait != WAIT_OBJECT_0) {
    std::fwprintf(stderr, L"[launcher] timed out waiting for DLL load (%lu)\n", wait);
    return false;
  }
  return true;
}
} // namespace

int main() {
  int argc = 0;
  wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv || argc < 1) {
    return 1;
  }

  wchar_t self_buf[MAX_PATH]{};
  GetModuleFileNameW(nullptr, self_buf, MAX_PATH);
  const std::filesystem::path self_dir = std::filesystem::path(self_buf).parent_path();

  std::wstring target_exe_name = L"BlackOpsMP.exe";
  std::filesystem::path explicit_exe;
  std::filesystem::path work_dir;
  std::filesystem::path dll_path = self_dir / L"bo1-client.dll";
  bool wait_for_exit = true;
  std::vector<std::wstring> pass_args;

  bool forwarding = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (forwarding) {
      pass_args.push_back(arg);
      continue;
    }
    if (arg == L"--") {
      forwarding = true;
    } else if (arg == L"-h" || arg == L"--help") {
      print_usage();
      LocalFree(argv);
      return 0;
    } else if (arg == L"-mp" || arg == L"--multiplayer") {
      target_exe_name = L"BlackOpsMP.exe";
    } else if (arg == L"-sp" || arg == L"-zm" || arg == L"--zombies" || arg == L"--singleplayer") {
      target_exe_name = L"BlackOps.exe";
    } else if (arg == L"-exe" && i + 1 < argc) {
      explicit_exe = argv[++i];
    } else if (arg == L"-dir" && i + 1 < argc) {
      work_dir = argv[++i];
    } else if (arg == L"-dll" && i + 1 < argc) {
      dll_path = argv[++i];
    } else if (arg == L"-selftest") {
      SetEnvironmentVariableW(L"BO1_CLIENT_SELFTEST", L"1");
    } else if (arg == L"-noconsole") {
      SetEnvironmentVariableW(L"BO1_CLIENT_NOCONSOLE", L"1");
    } else if (arg == L"-realsteam") {
      SetEnvironmentVariableW(L"BO1_CLIENT_REAL_STEAM", L"1");
    } else if (arg == L"-dedicated") {
      SetEnvironmentVariableW(L"BO1_CLIENT_DEDICATED", L"1");
      pass_args.push_back(L"+set");
      pass_args.push_back(L"dedicated");
      pass_args.push_back(L"2");
    } else if (arg == L"-port" && i + 1 < argc) {
      const std::wstring port = argv[++i];
      pass_args.push_back(L"+set");
      pass_args.push_back(L"net_port");
      pass_args.push_back(port);
    } else if (arg == L"-config" && i + 1 < argc) {
      SetEnvironmentVariableW(L"BO1_CLIENT_SERVER_CFG", argv[++i]);
    } else if (arg == L"-no-wait") {
      wait_for_exit = false;
    } else {
      pass_args.push_back(arg);
    }
  }
  LocalFree(argv);

  std::error_code ec;
  std::filesystem::path exe_path =
      !explicit_exe.empty() ? explicit_exe : (!work_dir.empty() ? (work_dir / target_exe_name) : (self_dir / target_exe_name));
  exe_path = std::filesystem::absolute(exe_path, ec);
  if (!std::filesystem::is_regular_file(exe_path, ec)) {
    std::fwprintf(stderr, L"[launcher] target executable not found: %ls\n", exe_path.c_str());
    return 2;
  }

  dll_path = std::filesystem::absolute(dll_path, ec);
  if (!std::filesystem::is_regular_file(dll_path, ec)) {
    std::fwprintf(stderr, L"[launcher] client DLL not found: %ls\n", dll_path.c_str());
    return 3;
  }

  if (work_dir.empty()) {
    work_dir = exe_path.parent_path();
  } else {
    work_dir = std::filesystem::absolute(work_dir, ec);
  }

  std::wstring cmdline = quote_arg(exe_path.wstring());
  for (const std::wstring &arg : pass_args) {
    cmdline += L" " + quote_arg(arg);
  }
  std::vector<wchar_t> cmd_mutable(cmdline.begin(), cmdline.end());
  cmd_mutable.push_back(L'\0');

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};

  if (!CreateProcessW(exe_path.c_str(), cmd_mutable.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                      work_dir.c_str(), &si, &pi)) {
    std::fwprintf(stderr, L"[launcher] CreateProcessW failed for %ls (%lu)\n", exe_path.c_str(), GetLastError());
    return 4;
  }

  DWORD remote_mod = 0;
  const bool injected = inject_before_entry(pi.hProcess, dll_path.wstring(), remote_mod);

  DWORD child_code = STILL_ACTIVE;
  GetExitCodeProcess(pi.hProcess, &child_code);
  if (child_code != STILL_ACTIVE) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(child_code);
  }

  if (!injected || remote_mod == 0) {
    std::fwprintf(stderr, L"[launcher] failed to load %ls into child process (remote HMODULE=%#lx)\n",
                  dll_path.c_str(), remote_mod);
    TerminateProcess(pi.hProcess, 5);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 5;
  }

  if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
    std::fwprintf(stderr, L"[launcher] ResumeThread failed (%lu)\n", GetLastError());
    TerminateProcess(pi.hProcess, 6);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 6;
  }

  int exit_code = 0;
  if (wait_for_exit) {
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    exit_code = static_cast<int>(code);
  }

  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return exit_code;
}
