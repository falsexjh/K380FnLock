#include "bluetooth.h"
#include "keyboard.h"

#include <cfgmgr32.h>
#include <dbt.h>
#include <initguid.h>
#include <bthdef.h>
#include <bluetoothapis.h>

#include <cstddef>
#include <cstring>
#include <cwchar>
#include <memory>
#include <new>

namespace {

bool IsK380Address(BTH_ADDR address) {
    constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"BTHENUM", flags) != CR_SUCCESS) return false;
    std::unique_ptr<wchar_t[]> ids(new (std::nothrow) wchar_t[length]);
    if (!ids || CM_Get_Device_ID_ListW(L"BTHENUM", ids.get(), length, flags) != CR_SUCCESS) return false;

    wchar_t addressText[13]{};
    for (int i = 11; i >= 0; --i) {
        addressText[i] = L"0123456789ABCDEF"[address & 0xF];
        address >>= 4;
    }

    // The Bluetooth HID service instance ends in &<remote address>_<service flags>.
    // Match the service's VID/PID as well as the entire address.
    for (const wchar_t* id = ids.get(); *id; id += std::wcslen(id) + 1) {
        if (!IsK380Interface(id)) continue;
        const wchar_t* instance = std::wcsrchr(id, L'\\');
        const wchar_t* suffix = instance ? std::wcsrchr(instance, L'&') : nullptr;
        if (suffix && _wcsnicmp(suffix + 1, addressText, 12) == 0 && suffix[13] == L'_') return true;
    }
    return false;
}

} // namespace

void BluetoothWatch::Start(HWND window) {
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_BTHPORT_DEVICE_INTERFACE;
    interfaceNotification_ = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    RefreshRadios(window);
}

void BluetoothWatch::RefreshRadios(HWND window) {
    CloseRadios();
    BLUETOOTH_FIND_RADIO_PARAMS params{sizeof(params)};
    HANDLE radio = nullptr;
    const HBLUETOOTH_RADIO_FIND search = BluetoothFindFirstRadio(&params, &radio);
    if (!search) return;
    do {
        DEV_BROADCAST_HANDLE filter{};
        filter.dbch_size = sizeof(filter);
        filter.dbch_devicetype = DBT_DEVTYP_HANDLE;
        filter.dbch_handle = radio;
        const HDEVNOTIFY notification = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (notification) radios_.push_back({radio, notification});
        else CloseHandle(radio);
    } while (BluetoothFindNextRadio(search, &radio));
    BluetoothFindRadioClose(search);
}

void BluetoothWatch::CloseRadios() {
    for (const Radio& radio : radios_) {
        UnregisterDeviceNotification(radio.notification);
        CloseHandle(radio.handle);
    }
    radios_.clear();
}

void BluetoothWatch::Stop() {
    CloseRadios();
    if (interfaceNotification_) UnregisterDeviceNotification(interfaceNotification_);
    interfaceNotification_ = nullptr;
}

bool BluetoothWatch::IsRadioInterface(const GUID& interfaceClass) const {
    return IsEqualGUID(interfaceClass, GUID_BTHPORT_DEVICE_INTERFACE) != FALSE;
}

BluetoothEvent BluetoothWatch::GetKeyboardEvent(LPARAM payload) const {
    if (!payload) return BluetoothEvent::None;
    const auto* header = reinterpret_cast<const DEV_BROADCAST_HDR*>(payload);
    if (header->dbch_devicetype != DBT_DEVTYP_HANDLE) return BluetoothEvent::None;
    const auto* event = reinterpret_cast<const DEV_BROADCAST_HANDLE*>(payload);
    constexpr size_t dataOffset = offsetof(DEV_BROADCAST_HANDLE, dbch_data);
    if (event->dbch_size < dataOffset) return BluetoothEvent::None;

    BTH_ADDR address = 0;
    bool connected = false;
    constexpr size_t hciSize = offsetof(BTH_HCI_EVENT_INFO, connected) + sizeof(UCHAR);
    constexpr size_t l2capSize = offsetof(BTH_L2CAP_EVENT_INFO, connected) + sizeof(UCHAR);
    if (IsEqualGUID(event->dbch_eventguid, GUID_BLUETOOTH_HCI_EVENT) &&
        event->dbch_size >= dataOffset + hciSize) {
        BTH_HCI_EVENT_INFO data{};
        std::memcpy(&data, event->dbch_data, hciSize);
        address = data.bthAddress;
        connected = data.connected != 0;
    } else if (IsEqualGUID(event->dbch_eventguid, GUID_BLUETOOTH_L2CAP_EVENT) &&
               event->dbch_size >= dataOffset + l2capSize) {
        BTH_L2CAP_EVENT_INFO data{};
        std::memcpy(&data, event->dbch_data, l2capSize);
        if (data.psm != PSM_HID_INTERRUPT) return BluetoothEvent::None;
        address = data.bthAddress;
        connected = data.connected != 0;
    }

    if (!address || !IsK380Address(address)) return BluetoothEvent::None;
    return connected ? BluetoothEvent::Connected : BluetoothEvent::Disconnected;
}
