#include "wallflow/win/monitor_list.hpp"

#include <windows.h>
#include <shellscalingapi.h>  // GetDpiForMonitor

namespace wallflow::win {

namespace {

// The monitor's device interface path, e.g. "\\?\DISPLAY#GSM5B7F#5&...#{e6f07b5f-...}": names the
// monitor model and the port, and stays the same across replugs. EnumDisplayDevices called with
// an adapter output ("\\.\DISPLAY1") lists the monitors on it; EDD_GET_DEVICE_INTERFACE_NAME
// makes DeviceID that path instead of a short hardware id.
std::wstring stable_id(const wchar_t* device) {
    DISPLAY_DEVICEW monitor{};
    monitor.cb = sizeof monitor;
    for (DWORD i = 0; ::EnumDisplayDevicesW(device, i, &monitor, EDD_GET_DEVICE_INTERFACE_NAME); ++i) {
        if ((monitor.StateFlags & DISPLAY_DEVICE_ACTIVE) != 0 && monitor.DeviceID[0] != L'\0') {
            return monitor.DeviceID;
        }
        monitor = DISPLAY_DEVICEW{};
        monitor.cb = sizeof monitor;
    }
    return device;  // no monitor reported (seen on some virtual displays): the output name will do
}

BOOL CALLBACK add_monitor(HMONITOR handle, HDC, LPRECT, LPARAM data) {
    // `data` is the address of the vector being filled, passed through EnumDisplayMonitors.
    auto& monitors = *reinterpret_cast<std::vector<MonitorInfo>*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    // MONITORINFOEXW starts with a MONITORINFO, so its address can be passed as one; the cbSize
    // tells Windows to fill the longer version, with the device name.
    if (!::GetMonitorInfoW(handle, &info)) {
        return TRUE;  // gone meanwhile: skip it, keep going
    }
    MonitorInfo monitor;
    monitor.device = info.szDevice;
    monitor.id = stable_id(info.szDevice);
    monitor.rect = {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom};
    monitor.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (SUCCEEDED(::GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
        monitor.dpi = dpi_x;
    }
    monitors.push_back(std::move(monitor));
    return TRUE;
}

}  // namespace

std::vector<MonitorInfo> list_monitors() {
    std::vector<MonitorInfo> monitors;
    ::EnumDisplayMonitors(nullptr, nullptr, &add_monitor, reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

}  // namespace wallflow::win
