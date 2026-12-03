#include "keyboard.h"

#include <cfgmgr32.h>
extern "C" {
#include <hidsdi.h>
}
#include <hidpi.h>
#include <initguid.h>
#include <devpkey.h>

#include <cstddef>
#include <cwchar>
#include <memory>
#include <new>
#include <vector>

namespace {

constexpr USHORT kVendor = 0x046D;
constexpr USHORT kProduct = 0xB342;
constexpr USHORT kUsagePage = 0xFF00;
constexpr USHORT kShortUsage = 0x0001;
constexpr USHORT kLongUsage = 0x0002;
constexpr unsigned char kShortReport = 0x10;
constexpr unsigned char kLongReport = 0x11;
constexpr unsigned char kDirectDevice = 0xFF;
constexpr unsigned char kSoftwareId = 0x0E;
constexpr USHORT kFnFeatures[] = {0x40A2, 0x40A0};
constexpr DWORD kShortLength = 7;
constexpr DWORD kLongLength = 20;
constexpr DWORD kReplyTimeoutMs = 900;

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle) : value(handle) {}
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

Result IoError(DWORD code) {
    Error error = Error::Transport;
    if (code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION) {
        error = Error::Access;
    } else if (code == ERROR_DEVICE_NOT_CONNECTED || code == ERROR_FILE_NOT_FOUND) {
        error = Error::NotFound;
    } else if (code == WAIT_TIMEOUT || code == ERROR_SEM_TIMEOUT) {
        error = Error::Timeout;
    }
    return {State::Unknown, error, code};
}

DWORD WaitForIo(HANDLE device, OVERLAPPED& io, ULONGLONG deadline, DWORD& bytes) {
    const ULONGLONG now = GetTickCount64();
    const DWORD remaining = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
    const DWORD wait = WaitForSingleObject(io.hEvent, remaining);
    if (wait == WAIT_OBJECT_0) {
        return GetOverlappedResult(device, &io, &bytes, FALSE) ? ERROR_SUCCESS : GetLastError();
    }
    const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_SEM_TIMEOUT;
    CancelIoEx(device, &io);
    // Windows owns the report buffer and OVERLAPPED until cancellation completes.
    GetOverlappedResult(device, &io, &bytes, TRUE);
    return error;
}

Result Exchange(HANDLE shortDevice, HANDLE longDevice, HANDLE event,
                unsigned char feature, unsigned char function,
                unsigned char first, unsigned char second, unsigned char& reply) {
    const unsigned char address = static_cast<unsigned char>((function << 4) | kSoftwareId);
    unsigned char output[kShortLength] = {kShortReport, kDirectDevice, feature, address, first, second};
    const ULONGLONG deadline = GetTickCount64() + kReplyTimeoutMs;
    DWORD bytes = 0;
    ResetEvent(event);
    OVERLAPPED write{};
    write.hEvent = event;
    if (!WriteFile(shortDevice, output, sizeof(output), &bytes, &write)) {
        DWORD error = GetLastError();
        if (error == ERROR_IO_PENDING) error = WaitForIo(shortDevice, write, deadline, bytes);
        if (error != ERROR_SUCCESS) return IoError(error);
    }
    if (bytes != sizeof(output)) return IoError(ERROR_WRITE_FAULT);

    while (GetTickCount64() < deadline) {
        unsigned char input[kLongLength]{};
        ResetEvent(event);
        OVERLAPPED read{};
        read.hEvent = event;
        if (!ReadFile(longDevice, input, sizeof(input), &bytes, &read)) {
            DWORD error = GetLastError();
            if (error == ERROR_IO_PENDING) error = WaitForIo(longDevice, read, deadline, bytes);
            if (error != ERROR_SUCCESS) return IoError(error);
        }
        if (bytes < 5 || input[0] != kLongReport ||
            input[1] != kDirectDevice) continue;

        if (input[2] == feature && input[3] == address) {
            reply = input[4];
            return {};
        }
        if (bytes >= 6 && input[2] == 0xFF && input[3] == feature && input[4] == address) {
            return {State::Unknown, Error::Rejected, 0, input[5]};
        }
    }
    return IoError(ERROR_SEM_TIMEOUT);
}

Result DecodeState(unsigned char inversion) {
    if (inversion > 1) return {State::Unknown, Error::Unreadable};
    // HID++ Fn inversion 0 gives the unmodified F-keys.
    return {inversion == 0 ? State::Locked : State::Unlocked};
}

Command PreferredCommand() {
    wchar_t path[MAX_PATH]{};
    if (!GetSettingsPath(path)) return Command::Status;
    wchar_t mode[12]{};
    GetPrivateProfileStringW(L"Keyboard", L"Mode", L"", mode, ARRAYSIZE(mode), path);
    if (_wcsicmp(mode, L"lock") == 0) return Command::Enable;
    if (_wcsicmp(mode, L"unlock") == 0) return Command::Disable;
    return Command::Status;
}

bool SavePreference(State state) {
    wchar_t path[MAX_PATH]{};
    return GetSettingsPath(path, true) &&
           WritePrivateProfileStringW(L"Keyboard", L"Mode",
               state == State::Locked ? L"lock" : L"unlock", path) != FALSE;
}

Result Operate(HANDLE shortDevice, HANDLE longDevice, Command command) {
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.value) return IoError(GetLastError());

    unsigned char feature = 0;
    for (const USHORT id : kFnFeatures) {
        const Result root = Exchange(shortDevice, longDevice, event.value, 0, 0,
            static_cast<unsigned char>(id >> 8), static_cast<unsigned char>(id), feature);
        if (root.error != Error::None) return root;
        if (feature != 0) break;
    }
    if (feature == 0) return {State::Unknown, Error::Unsupported};

    unsigned char reply = 0;
    Result current = Exchange(shortDevice, longDevice, event.value, feature, 0, 0, 0, reply);
    if (current.error == Error::None) {
        current = DecodeState(reply);
    } else if (current.error == Error::Rejected && (current.protocolError == 0x07 || current.protocolError == 0x09)) {
        current.error = Error::Unreadable;
    }

    if (command == Command::Status) return current;
    if (current.error != Error::None &&
        (command == Command::Toggle || current.error != Error::Unreadable)) return current;

    State desired = State::Unlocked;
    if (command == Command::Enable ||
        (command == Command::Toggle && current.state == State::Unlocked)) desired = State::Locked;
    if (current.state == desired) return current;

    const Result write = Exchange(shortDevice, longDevice, event.value, feature, 1,
                                   desired == State::Locked ? 0 : 1, 0, reply);
    if (write.error != Error::None && write.error != Error::Timeout) return write;

    const Result read = Exchange(shortDevice, longDevice, event.value, feature, 0, 0, 0, reply);
    if (read.error == Error::None) {
        const Result verified = DecodeState(reply);
        if (verified.state == desired) return verified;
        if (verified.state != State::Unknown) {
            return {verified.state, Error::Mismatch, 0, 0, write.error == Error::None};
        }
    }
    if (write.error != Error::None) return write;

    return {State::Unknown, Error::Unreadable, read.systemError, read.protocolError, true};
}

bool HasText(const wchar_t* path, const wchar_t* part) {
    const size_t length = std::wcslen(part);
    for (; *path; ++path) {
        if (_wcsnicmp(path, part, length) == 0) return true;
    }
    return false;
}

CONFIGRET GetParent(const wchar_t* path, DEVINST& parent) {
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    ULONG size = sizeof(id);
    DEVPROPTYPE type = 0;
    CONFIGRET code = CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type,
        reinterpret_cast<PBYTE>(id), &size, 0);
    if (code != CR_SUCCESS) return code;
    if (type != DEVPROP_TYPE_STRING) return CR_INVALID_DATA;
    DEVINST instance = 0;
    code = CM_Locate_DevNodeW(&instance, id, CM_LOCATE_DEVNODE_NORMAL);
    return code == CR_SUCCESS ? CM_Get_Parent(&parent, instance, 0) : code;
}

struct Collection {
    const wchar_t* path;
    DEVINST parent;
    USHORT usage;
};

Result FindAndOperate(Command command) {
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    std::unique_ptr<wchar_t[]> paths;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ULONG length = 0;
        CONFIGRET code = CM_Get_Device_Interface_List_SizeW(&length, &hidGuid, nullptr,
                                                           CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (code != CR_SUCCESS) return IoError(CM_MapCrToWin32Err(code, ERROR_GEN_FAILURE));
        paths.reset(new (std::nothrow) wchar_t[length]);
        if (!paths) return IoError(ERROR_OUTOFMEMORY);

        code = CM_Get_Device_Interface_ListW(&hidGuid, nullptr, paths.get(), length,
                                            CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (code == CR_SUCCESS) break;
        if (code != CR_BUFFER_SMALL || attempt == 2) {
            return IoError(CM_MapCrToWin32Err(code, ERROR_GEN_FAILURE));
        }
    }

    std::vector<Collection> collections;
    Result result{State::Unknown, Error::NotFound};
    for (const wchar_t* path = paths.get(); *path; path += std::wcslen(path) + 1) {
        if (!IsK380Interface(path)) continue;
        Handle info(CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr));
        if (info.value == INVALID_HANDLE_VALUE) {
            result = IoError(GetLastError());
            continue;
        }
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        if (!HidD_GetAttributes(info.value, &attributes)) {
            result = IoError(GetLastError());
            continue;
        }
        if (attributes.VendorID != kVendor || attributes.ProductID != kProduct) continue;

        PHIDP_PREPARSED_DATA descriptor = nullptr;
        if (!HidD_GetPreparsedData(info.value, &descriptor)) {
            result = IoError(GetLastError());
            continue;
        }
        HIDP_CAPS caps{};
        const NTSTATUS capsStatus = HidP_GetCaps(descriptor, &caps);
        HidD_FreePreparsedData(descriptor);
        if (capsStatus != HIDP_STATUS_SUCCESS) {
            result = IoError(ERROR_INVALID_DATA);
            continue;
        }
        if (caps.UsagePage != kUsagePage ||
            (caps.Usage != kShortUsage && caps.Usage != kLongUsage)) continue;
        const bool isShort = caps.Usage == kShortUsage;
        if ((isShort && caps.OutputReportByteLength != kShortLength) ||
            (!isShort && caps.InputReportByteLength != kLongLength)) {
            result = {State::Unknown, Error::Unsupported};
            continue;
        }
        DEVINST parent = 0;
        const CONFIGRET parentStatus = GetParent(path, parent);
        if (parentStatus != CR_SUCCESS) {
            result = IoError(CM_MapCrToWin32Err(parentStatus, ERROR_GEN_FAILURE));
            continue;
        }
        collections.push_back({path, parent, caps.Usage});
    }

    // On Windows the K380 accepts short requests and returns long responses
    // through a different top-level collection on the same Bluetooth device.
    for (const Collection& output : collections) {
        if (output.usage != kShortUsage) continue;
        for (const Collection& input : collections) {
            if (input.usage != kLongUsage || input.parent != output.parent) continue;
            Handle shortDevice(CreateFileW(output.path, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
            if (shortDevice.value == INVALID_HANDLE_VALUE) {
                result = IoError(GetLastError());
                break;
            }
            Handle longDevice(CreateFileW(input.path, GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
            if (longDevice.value == INVALID_HANDLE_VALUE) {
                result = IoError(GetLastError());
                break;
            }
            return Operate(shortDevice.value, longDevice.value, command);
        }
    }
    return result;
}

} // namespace

bool IsK380Interface(const wchar_t* path) {
    return HasText(path, L"vid&0002046d_pid&b342") ||
           HasText(path, L"vid&046d_pid&b342") ||
           HasText(path, L"vid_046d&pid_b342");
}

bool GetSettingsPath(wchar_t (&path)[MAX_PATH], bool createDirectory) {
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, ARRAYSIZE(path));
    constexpr wchar_t folder[] = L"\\K380FnLock";
    constexpr wchar_t file[] = L"\\settings.ini";
    if (!length || length >= ARRAYSIZE(path) ||
        length + ARRAYSIZE(folder) + ARRAYSIZE(file) - 1 > ARRAYSIZE(path)) return false;
    lstrcpyW(path + length, folder);
    if (createDirectory && !CreateDirectoryW(path, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    lstrcpyW(path + length + ARRAYSIZE(folder) - 1, file);
    return true;
}

Result RunKeyboardCommand(Command command) {
    Handle lock(CreateMutexW(nullptr, FALSE, L"Local\\K380FnLock.Keyboard.046DB342"));
    if (!lock.value) return IoError(GetLastError());
    const DWORD wait = WaitForSingleObject(lock.value, 3500);
    if (wait == WAIT_TIMEOUT) return {State::Unknown, Error::Busy};
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return IoError(GetLastError());
    const bool save = command != Command::Status && command != Command::Restore;
    Result result = FindAndOperate(command == Command::Restore ? PreferredCommand() : command);
    if (save && result.error == Error::None && result.state != State::Unknown) {
        result.preferenceSaveFailed = !SavePreference(result.state);
    }
    ReleaseMutex(lock.value);
    return result;
}
