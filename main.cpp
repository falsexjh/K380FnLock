#include "keyboard.h"
#include "resource.h"

#include <dbt.h>
extern "C" {
#include <hidsdi.h>
}
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <cwctype>

namespace {

constexpr wchar_t kTitle[] = L"k380 fn lock";
constexpr wchar_t kWindowClass[] = L"K380FnLock.Tray.046DB342";
constexpr wchar_t kTrayMutex[] = L"Local\\K380FnLock.Tray.046DB342";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"K380FnLock";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kTaskDone = WM_APP + 2;
constexpr UINT kRefreshMessage = WM_APP + 3;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr int kHotkeyId = 1;
constexpr UINT kStartupMenu = 1;
constexpr UINT kLockMenu = 2;

const wchar_t* StatusTip(Result result) {
    if (result.state == State::Locked) return L"k380 fn lock\n状态：lock";
    if (result.state == State::Unlocked) return L"k380 fn lock\n状态：unlock";
    if (result.error == Error::NotFound) return L"k380 fn lock\n状态：未连接";
    return L"k380 fn lock\n状态：未知";
}

const wchar_t* ErrorMessage(Error error) {
    switch (error) {
    case Error::NotFound: return L"未检测到 K380。请在 Windows 蓝牙中连接键盘。";
    case Error::Unsupported: return L"这台键盘没有提供兼容的 Fn Lock 功能。";
    case Error::Access: return L"无法访问 K380 的 HID 通道。";
    case Error::Timeout: return L"K380 没有响应。请按一下键盘唤醒它，再试一次。";
    case Error::Rejected: return L"K380 拒绝了 HID++ 命令。";
    case Error::Unreadable: return L"K380 的 Fn Lock 状态无法读回。";
    case Error::Mismatch: return L"键盘读回的状态与预期不一致。";
    case Error::Busy: return L"另一条 K380 命令正在执行。";
    default: return L"K380 HID 通信失败。请确认蓝牙连接。";
    }
}

struct Hotkey {
    UINT modifiers = MOD_CONTROL | MOD_ALT;
    UINT key = VK_F11;
};

bool ParseKey(wchar_t* name, UINT& key) {
    for (wchar_t* p = name; *p; ++p) *p = static_cast<wchar_t>(std::towupper(*p));
    if (name[0] && !name[1] &&
        ((name[0] >= L'A' && name[0] <= L'Z') || (name[0] >= L'0' && name[0] <= L'9'))) {
        key = name[0];
        return true;
    }
    if (name[0] == L'F' && name[1] >= L'1' && name[1] <= L'9') {
        wchar_t* end = nullptr;
        const long number = std::wcstol(name + 1, &end, 10);
        if (*end == L'\0' && number <= 24 && number != 12) {
            key = VK_F1 + static_cast<UINT>(number) - 1;
            return true;
        }
    }
    return false;
}

bool ReadHotkey(Hotkey& hotkey) {
    wchar_t path[MAX_PATH]{};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, ARRAYSIZE(path));
    constexpr wchar_t suffix[] = L"\\K380FnLock\\settings.ini";
    if (length == 0 || length + ARRAYSIZE(suffix) > ARRAYSIZE(path)) return true;
    lstrcpyW(path + length, suffix);

    wchar_t modifiers[32]{};
    wchar_t key[16]{};
    GetPrivateProfileStringW(L"Hotkey", L"Modifiers", L"Ctrl+Alt", modifiers, ARRAYSIZE(modifiers), path);
    GetPrivateProfileStringW(L"Hotkey", L"Key", L"F11", key, ARRAYSIZE(key), path);
    if (_wcsicmp(key, L"Off") == 0) {
        hotkey.key = 0;
        return true;
    }
    if (!ParseKey(key, hotkey.key)) return false;

    hotkey.modifiers = 0;
    wchar_t* part = modifiers;
    while (part) {
        wchar_t* next = std::wcschr(part, L'+');
        if (next) *next++ = L'\0';
        if (_wcsicmp(part, L"Ctrl") == 0) hotkey.modifiers |= MOD_CONTROL;
        else if (_wcsicmp(part, L"Alt") == 0) hotkey.modifiers |= MOD_ALT;
        else if (_wcsicmp(part, L"Shift") == 0) hotkey.modifiers |= MOD_SHIFT;
        else if (_wcsicmp(part, L"Win") == 0) hotkey.modifiers |= MOD_WIN;
        else return false;
        part = next;
    }
    return hotkey.modifiers != 0;
}

bool StartupCommand(wchar_t (&command)[MAX_PATH + 2]) {
    command[0] = L'"';
    const DWORD length = GetModuleFileNameW(nullptr, command + 1, MAX_PATH);
    if (!length || length >= MAX_PATH || length > 258) return false;
    command[length + 1] = L'"';
    command[length + 2] = L'\0';
    return true;
}

bool StartupEnabled() {
    wchar_t expected[MAX_PATH + 2]{};
    if (!StartupCommand(expected)) return false;
    wchar_t current[MAX_PATH + 2]{};
    DWORD bytes = sizeof(current);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr,
                        current, &bytes) == ERROR_SUCCESS && _wcsicmp(current, expected) == 0;
}

bool SetStartup(bool enabled) {
    if (!enabled) {
        const LSTATUS code = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND;
    }
    wchar_t command[MAX_PATH + 2]{};
    if (!StartupCommand(command)) return false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const DWORD bytes = (lstrlenW(command) + 1) * sizeof(wchar_t);
    const LSTATUS code = RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(command), bytes);
    RegCloseKey(key);
    return code == ERROR_SUCCESS;
}

struct Task {
    HWND window = nullptr;
    Command command = Command::Status;
    Result result;
};

DWORD WINAPI RunTask(void* parameter) {
    auto& task = *static_cast<Task*>(parameter);
    task.result = RunKeyboardCommand(task.command);
    PostMessageW(task.window, kTaskDone, 0, 0);
    return 0;
}

struct App {
    HINSTANCE instance;
    HWND window = nullptr;
    HDEVNOTIFY notification = nullptr;
    HANDLE worker = nullptr;
    Task task;
    Result current;
    HICON locked = nullptr;
    HICON unlocked = nullptr;
    HICON unknown = nullptr;
    UINT taskbarCreated = 0;
    bool added = false;
    bool version4 = false;
    bool hotkeyRegistered = false;
    bool menuOpen = false;
    bool suspended = false;
    bool refreshPending = false;
    bool staleTask = false;
    unsigned int togglesPending = 0;

    NOTIFYICONDATAW IconData() const {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = window;
        icon.uID = 1;
        return icon;
    }

    bool UpdateIcon(bool add = false) {
        auto icon = IconData();
        icon.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        if (add) {
            icon.uFlags |= NIF_MESSAGE;
            icon.uCallbackMessage = kTrayMessage;
        }
        icon.hIcon = current.state == State::Locked ? locked :
                     current.state == State::Unlocked ? unlocked : unknown;
        lstrcpynW(icon.szTip, StatusTip(current), ARRAYSIZE(icon.szTip));
        added = Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY, &icon) != FALSE;
        if (add && added) {
            icon.uVersion = NOTIFYICON_VERSION_4;
            version4 = Shell_NotifyIconW(NIM_SETVERSION, &icon) != FALSE;
        }
        return added;
    }

    void Notify(const wchar_t* message, DWORD severity = NIIF_INFO) const {
        auto icon = IconData();
        icon.uFlags = NIF_INFO;
        icon.dwInfoFlags = severity | NIIF_NOSOUND;
        lstrcpynW(icon.szInfoTitle, kTitle, ARRAYSIZE(icon.szInfoTitle));
        lstrcpynW(icon.szInfo, message, ARRAYSIZE(icon.szInfo));
        Shell_NotifyIconW(NIM_MODIFY, &icon);
    }

    void StartNext() {
        if (worker || suspended || (togglesPending == 0 && !refreshPending)) return;
        const Command command = togglesPending ? Command::Toggle : Command::Status;
        if (togglesPending) --togglesPending;
        refreshPending = false;
        staleTask = false;
        task = {window, command, {}};
        worker = CreateThread(nullptr, 0, RunTask, &task, 0, nullptr);
        if (!worker && command == Command::Toggle) Notify(L"无法启动 K380 操作。", NIIF_WARNING);
    }

    void FinishTask() {
        if (!worker) return;
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
        worker = nullptr;
        if (!staleTask) {
            current = task.result;
            if (!UpdateIcon()) UpdateIcon(true);
            if (task.command == Command::Toggle) {
                if (current.error != Error::None) {
                    Notify(ErrorMessage(current.error), NIIF_WARNING);
                } else {
                    Notify(current.state == State::Locked ? L"lock · 标准功能键" : L"unlock · 多媒体键");
                }
            }
        } else if (task.command == Command::Toggle && !suspended) {
            Notify(L"设备连接已变化，正在重新读取状态。", NIIF_WARNING);
        }
        StartNext();
    }

    void QueueToggle() {
        if (suspended) return;
        ++togglesPending;
        StartNext();
    }

    void RefreshSoon(UINT delay, bool invalidate) {
        if (invalidate) {
            staleTask = true;
            current = {State::Unknown, Error::NotFound};
            if (added) UpdateIcon();
        }
        if (suspended) return;
        if (!SetTimer(window, kRefreshTimer, delay, nullptr)) {
            refreshPending = true;
            StartNext();
        }
    }

    void ShowMenu(bool keyboard) {
        if (menuOpen) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        menuOpen = true;
        const bool enabled = StartupEnabled();
        AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : 0), kStartupMenu, L"开机启动");
        AppendMenuW(menu, MF_STRING | (current.state == State::Locked ? MF_CHECKED : 0),
                    kLockMenu, L"Fn 锁定");

        POINT position{};
        GetCursorPos(&position);
        if (keyboard) {
            NOTIFYICONIDENTIFIER id{};
            id.cbSize = sizeof(id);
            id.hWnd = window;
            id.uID = 1;
            RECT rect{};
            if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect))) position = {rect.left, rect.bottom};
        }
        SetForegroundWindow(window);
        const UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                             position.x, position.y, 0, window, nullptr);
        PostMessageW(window, WM_NULL, 0, 0);
        DestroyMenu(menu);
        menuOpen = false;
        auto icon = IconData();
        Shell_NotifyIconW(NIM_SETFOCUS, &icon);

        if (selected == kLockMenu) QueueToggle();
        if (selected == kStartupMenu && !SetStartup(!enabled)) {
            Notify(L"无法修改开机启动设置。", NIIF_WARNING);
        }
    }

    void Start() {
        locked = LoadIconW(instance, MAKEINTRESOURCEW(IDI_LOCK));
        unlocked = LoadIconW(instance, MAKEINTRESOURCEW(IDI_UNLOCK));
        unknown = LoadIconW(instance, MAKEINTRESOURCEW(IDI_UNKNOWN));
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        UpdateIcon(true);

        DEV_BROADCAST_DEVICEINTERFACE_W filter{};
        filter.dbcc_size = sizeof(filter);
        filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        HidD_GetHidGuid(&filter.dbcc_classguid);
        notification = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

        Hotkey hotkey;
        if (!ReadHotkey(hotkey)) {
            hotkey = {};
            Notify(L"快捷键设置无效，使用 Ctrl+Alt+F11。", NIIF_WARNING);
        }
        if (hotkey.key) {
            hotkeyRegistered = RegisterHotKey(window, kHotkeyId, hotkey.modifiers | MOD_NOREPEAT,
                                              hotkey.key) != FALSE;
            if (!hotkeyRegistered) Notify(L"快捷键注册失败。仍可从托盘切换。", NIIF_WARNING);
        }
        refreshPending = true;
        StartNext();
    }

    void Stop() {
        if (hotkeyRegistered) UnregisterHotKey(window, kHotkeyId);
        if (notification) UnregisterDeviceNotification(notification);
        if (added) {
            auto icon = IconData();
            Shell_NotifyIconW(NIM_DELETE, &icon);
        }
        if (worker) {
            WaitForSingleObject(worker, INFINITE);
            CloseHandle(worker);
            worker = nullptr;
        }
    }
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* app = static_cast<App*>(create->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }

    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!app) return DefWindowProcW(window, message, wParam, lParam);
    if (app->taskbarCreated && message == app->taskbarCreated) {
        app->UpdateIcon(true);
        return 0;
    }

    switch (message) {
    case WM_CREATE:
        app->Start();
        return 0;
    case kTrayMessage: {
        const UINT action = LOWORD(lParam);
        if (action == WM_LBUTTONUP || action == WM_CONTEXTMENU ||
            (!app->version4 && action == WM_RBUTTONUP) || action == NIN_KEYSELECT) {
            app->ShowMenu(action == NIN_KEYSELECT || (action == WM_CONTEXTMENU && wParam == static_cast<WPARAM>(-1)));
        }
        return 0;
    }
    case WM_HOTKEY:
        if (wParam == kHotkeyId) app->QueueToggle();
        return 0;
    case kTaskDone:
        app->FinishTask();
        return 0;
    case kRefreshMessage:
        app->RefreshSoon(150, false);
        return 0;
    case WM_TIMER:
        if (wParam == kRefreshTimer) {
            KillTimer(window, kRefreshTimer);
            app->refreshPending = true;
            app->StartNext();
        }
        return 0;
    case WM_DEVICECHANGE:
        if ((wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) && lParam) {
            const auto* device = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W*>(lParam);
            if (device->dbcc_devicetype == DBT_DEVTYP_DEVICEINTERFACE && IsK380Interface(device->dbcc_name)) {
                app->RefreshSoon(400, wParam == DBT_DEVICEREMOVECOMPLETE);
            }
        }
        return TRUE;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            app->suspended = true;
            app->staleTask = true;
            app->togglesPending = 0;
            app->current = {};
            if (app->added) app->UpdateIcon();
        } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            app->suspended = false;
            app->RefreshSoon(1000, false);
        }
        return TRUE;
    case WM_DESTROY:
        app->Stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void Print(DWORD stream, const char* text) {
    HANDLE output = GetStdHandle(stream);
    if (!output || output == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        output = GetStdHandle(stream);
    }
    if (output && output != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(output, text, static_cast<DWORD>(lstrlenA(text)), &written, nullptr);
    }
}

int RunCli(int argc, wchar_t** argv) {
    constexpr char usage[] = "Usage: K380FnLock.exe [--enable | --disable | --toggle | --status | --exit]\r\n";
    if (argc != 2) {
        Print(STD_ERROR_HANDLE, usage);
        return 2;
    }
    const wchar_t* option = argv[1];
    if (std::wcscmp(option, L"--help") == 0) {
        Print(STD_OUTPUT_HANDLE, usage);
        return 0;
    }
    if (std::wcscmp(option, L"--exit") == 0) {
        const HWND tray = FindWindowW(kWindowClass, nullptr);
        if (tray && !PostMessageW(tray, WM_CLOSE, 0, 0)) {
            Print(STD_ERROR_HANDLE, "Could not close the tray instance.\r\n");
            return 5;
        }
        return 0;
    }

    Command command = Command::Status;
    if (std::wcscmp(option, L"--enable") == 0) command = Command::Enable;
    else if (std::wcscmp(option, L"--disable") == 0) command = Command::Disable;
    else if (std::wcscmp(option, L"--toggle") == 0) command = Command::Toggle;
    else if (std::wcscmp(option, L"--status") != 0) {
        Print(STD_ERROR_HANDLE, usage);
        return 2;
    }

    const Result result = RunKeyboardCommand(command);
    if (command != Command::Status) {
        const HWND tray = FindWindowW(kWindowClass, nullptr);
        if (tray) PostMessageW(tray, kRefreshMessage, 0, 0);
    }
    if (result.error == Error::None) {
        Print(STD_OUTPUT_HANDLE, result.state == State::Locked ? "lock\r\n" : "unlock\r\n");
        return 0;
    }

    const char* error = "HID communication failed";
    int code = 5;
    switch (result.error) {
    case Error::NotFound: error = "K380 is not connected"; code = 3; break;
    case Error::Unsupported: error = "Fn Lock is unavailable on this K380"; code = 4; break;
    case Error::Unreadable:
        error = result.writeAcknowledged ? "K380 acknowledged the write, but readback failed"
                                         : "K380 Fn Lock state could not be read";
        code = 4;
        break;
    case Error::Access: error = "K380 HID access denied"; break;
    case Error::Timeout: error = "K380 did not respond. Wake the keyboard and retry"; break;
    case Error::Rejected: error = "K380 rejected the HID++ request"; break;
    case Error::Mismatch: error = "K380 reported a different Fn Lock state"; break;
    case Error::Busy: error = "K380 is busy"; code = 6; break;
    default: break;
    }
    char output[192]{};
    std::snprintf(output, sizeof(output), "%s (Win32=%lu, HID++=0x%02X).\r\n", error,
                  static_cast<unsigned long>(result.systemError), static_cast<unsigned int>(result.protocolError));
    Print(STD_ERROR_HANDLE, output);
    return code;
}

int RunTray(HINSTANCE instance) {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kTrayMutex);
    if (!mutex) return 5;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    App app{};
    app.instance = instance;
    WNDCLASSW windowClass{};
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClass;
    if (!RegisterClassW(&windowClass) ||
        !CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, kTitle, WS_POPUP,
                         0, 0, 0, 0, nullptr, nullptr, instance, &app)) {
        CloseHandle(mutex);
        return 5;
    }

    MSG message{};
    BOOL received;
    while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (received < 0 && IsWindow(app.window)) DestroyWindow(app.window);
    CloseHandle(mutex);
    return received < 0 ? 5 : static_cast<int>(message.wParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    if (!*commandLine) return RunTray(instance);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
    const int result = RunCli(argc, argv);
    LocalFree(argv);
    return result;
}
