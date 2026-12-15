// FloatDock loader / watcher. No window, no tray icon.
//
//   floatdock.exe               watcher: injects the TAP into explorer and
//                               re-injects whenever explorer restarts
//                               (hold Shift while it starts to skip)
//   floatdock.exe --inject [dll] inject once and exit (used by the watcher)
//   floatdock.exe --off         revert the dock and stop the watcher
//
// The watcher only sleeps in GetMessage: 0% CPU, ~1 MB of RAM. Injection runs
// in a short-lived child process so Windows.UI.Xaml.dll is never loaded into
// the watcher itself.
#include <windows.h>
#include <cstdio>
#include <string>

// {7C1E3D52-9A4B-4F0E-8D21-5B6F2A9C4E17}
static constexpr GUID CLSID_FloatDockTap = {0x7c1e3d52, 0x9a4b, 0x4f0e, {0x8d, 0x21, 0x5b, 0x6f, 0x2a, 0x9c, 0x4e, 0x17}};
static constexpr wchar_t kOffEvent[] = L"Local\\FloatDock.Off";
static constexpr wchar_t kMutex[] = L"Local\\FloatDock.Watcher";
static constexpr wchar_t kWndClass[] = L"FloatDockWatcher";
static constexpr UINT_PTR kRetryTimer = 1;
static constexpr int kMaxRetries = 15;

using PFN_IXDE = HRESULT(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, CLSID, LPCWSTR);

static std::wstring ExePath() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

static std::wstring ExeDir() {
    std::wstring s = ExePath();
    return s.substr(0, s.find_last_of(L'\\') + 1);
}

static void Log(const wchar_t* fmt, ...) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, (ExeDir() + L"floatdock.log").c_str(), L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(f, L"%02d:%02d:%02d [%lu] ", t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fwprintf(f, L"\n");
    fclose(f);
}

// Newest floatdock_tap*.dll next to the exe: explorer keeps the old DLL locked
// until it restarts, so install.ps1 adds updates under a new name.
static std::wstring FindTap() {
    std::wstring best = ExeDir() + L"floatdock_tap.dll";
    FILETIME bestTime{};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((ExeDir() + L"floatdock_tap*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    do {
        if (CompareFileTime(&fd.ftLastWriteTime, &bestTime) > 0) {
            bestTime = fd.ftLastWriteTime;
            best = ExeDir() + fd.cFileName;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// ---------------------------------------------------------------- injection

static HRESULT InjectOnce(const std::wstring& dll) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    HMODULE xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!xaml) return HRESULT_FROM_WIN32(GetLastError());
    auto ixde = reinterpret_cast<PFN_IXDE>(GetProcAddress(xaml, "InitializeXamlDiagnosticsEx"));
    if (!ixde) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    HRESULT hr = E_FAIL;
    for (int i = 1; i <= 100; i++) {  // other tools may already hold a connection name
        wchar_t name[64];
        swprintf_s(name, L"VisualDiagConnection%d", i);
        hr = ixde(name, pid, nullptr, dll.c_str(), CLSID_FloatDockTap, nullptr);
        if (hr != HRESULT_FROM_WIN32(ERROR_PIPE_BUSY)) break;
    }
    return hr;
}

static bool RunInjectChild() {
    std::wstring cmd = L"\"" + ExePath() + L"\" --inject";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

// ---------------------------------------------------------------- watcher

static UINT g_taskbarCreated;
static int g_retries;

static void TryInject(HWND hwnd) {
    if (RunInjectChild()) {
        g_retries = 0;
        KillTimer(hwnd, kRetryTimer);
        return;
    }
    if (++g_retries <= kMaxRetries)
        SetTimer(hwnd, kRetryTimer, 2000, nullptr);
    else
        Log(L"watcher: giving up after %d retries", kMaxRetries);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && g_taskbarCreated) {
        Log(L"watcher: TaskbarCreated, re-injecting");
        g_retries = 0;
        SetTimer(hwnd, kRetryTimer, 1500, nullptr);  // let the new taskbar build its XAML
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == kRetryTimer) {
            KillTimer(hwnd, kRetryTimer);
            TryInject(hwnd);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int RunWatcher(HINSTANCE inst) {
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) {
        Log(L"watcher: Shift held, not starting");
        return 0;
    }
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kWndClass;
    RegisterClassW(&wc);
    // Hidden top-level window (never shown): message-only windows miss the TaskbarCreated broadcast.
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWndClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    ChangeWindowMessageFilterEx(hwnd, g_taskbarCreated, MSGFLT_ALLOW, nullptr);

    Log(L"watcher: started");
    TryInject(hwnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    Log(L"watcher: stopped");
    if (mutex) CloseHandle(mutex);
    return 0;
}

// ---------------------------------------------------------------- entry

static int TurnOff() {
    if (HWND w = FindWindowW(kWndClass, nullptr)) PostMessageW(w, WM_CLOSE, 0, 0);
    HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kOffEvent);
    if (!ev) return 0;  // nothing injected
    SetEvent(ev);
    Sleep(1500);  // every loaded instance wakes and reverts
    ResetEvent(ev);
    CloseHandle(ev);
    Log(L"off");
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring mode = argc >= 2 ? argv[1] : L"";

    if (mode == L"--off") return TurnOff();

    if (mode == L"--inject") {
        std::wstring dll = FindTap();
        if (argc >= 3) {
            wchar_t full[MAX_PATH];
            GetFullPathNameW(argv[2], MAX_PATH, full, nullptr);
            dll = full;
        }
        HRESULT hr = InjectOnce(dll);
        Log(L"inject %s -> 0x%08X", dll.c_str(), static_cast<unsigned>(hr));
        return SUCCEEDED(hr) ? 0 : 1;
    }

    return RunWatcher(inst);
}
