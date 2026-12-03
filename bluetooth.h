#pragma once

#include <windows.h>
#include <vector>

enum class BluetoothEvent { None, Connected, Disconnected };

class BluetoothWatch {
public:
    void Start(HWND window);
    void RefreshRadios(HWND window);
    void Stop();
    bool IsRadioInterface(const GUID& interfaceClass) const;
    BluetoothEvent GetKeyboardEvent(LPARAM payload) const;

private:
    struct Radio {
        HANDLE handle;
        HDEVNOTIFY notification;
    };

    void CloseRadios();
    HDEVNOTIFY interfaceNotification_ = nullptr;
    std::vector<Radio> radios_;
};
