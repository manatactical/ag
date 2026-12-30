/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "FakeDisplay.hpp"
#include "KeyAndMouse.hpp"
#include "Utils.hpp"

#ifdef JUCE_WINDOWS
#include <windows.h>
#include <windowsx.h>
#include <oleacc.h>
#include <MinHook.h>
#include <objbase.h>
#include <shellapi.h>
#include <setupapi.h>
#include <newdev.h>
#include <BinaryData.h>
#endif

namespace e47::FakeDisplay {

setLogTagStatic("fakedisplay");

// JUCE derives the logical position of a display from a neighbour. With different scalings a display can end up on
// another one, and windows would open there.
static bool isSeparate(const Displays::Display& disp) {
    auto& all = Desktop::getInstance().getDisplays().displays;
    return std::none_of(all.begin(), all.end(),
                        [&](auto& d) { return &d != &disp && d.totalArea.intersects(disp.totalArea); });
}

const Displays::Display* find(const String& id) {
    for (auto& m : getMonitors()) {
        if (m.id == id) {
            for (auto& d : Desktop::getInstance().getDisplays().displays) {
                if (d.physicalBounds == m.physicalBounds) {
                    return isSeparate(d) ? &d : nullptr;
                }
            }
        }
    }
    return nullptr;
}

bool touchesInPointsOnly(juce::Rectangle<int> rect, const std::vector<juce::Rectangle<int>>& displays) {
    return std::none_of(displays.begin(), displays.end(), [&](auto& d) {
        // grown by one pixel, more than a single one in common means an overlap or a common edge
        auto common = d.getIntersection(rect.expanded(1));
        return common.getWidth() > 1 || common.getHeight() > 1;
    });
}

std::vector<juce::Point<int>> getCornerPositions(const std::vector<juce::Rectangle<int>>& displays, int width,
                                                 int height) {
    auto sorted = displays;
    std::stable_partition(sorted.begin(), sorted.end(), [](auto& d) { return d.getPosition().isOrigin(); });
    std::vector<juce::Point<int>> ret;
    for (auto& d : sorted) {
        for (auto pos : {d.getBottomRight(), juce::Point<int>(d.getX() - width, d.getBottom()),
                         juce::Point<int>(d.getRight(), d.getY() - height),
                         juce::Point<int>(d.getX() - width, d.getY() - height)}) {
            if (touchesInPointsOnly({pos.x, pos.y, width, height}, displays)) {
                ret.push_back(pos);
            }
        }
    }
    return ret;
}

std::optional<juce::Point<int>> getFreePosition(juce::Rectangle<int> area, juce::Rectangle<int> wanted,
                                                const std::vector<juce::Rectangle<int>>& others) {
    if (wanted.getWidth() > area.getWidth() || wanted.getHeight() > area.getHeight()) {
        return std::nullopt;
    }
    auto isFree = [&](juce::Rectangle<int> r) {
        return area.contains(r) &&
               std::none_of(others.begin(), others.end(), [&](auto& other) { return other.intersects(r); });
    };
    if (auto r = wanted.constrainedWithin(area); isFree(r)) {
        return r.getPosition();
    }
    std::set<int> xs{area.getX()}, ys{area.getY()};
    for (auto& other : others) {
        xs.insert(other.getRight());
        ys.insert(other.getBottom());
    }
    for (int y : ys) {
        for (int x : xs) {
            if (isFree(wanted.withPosition(x, y))) {
                return juce::Point<int>(x, y);
            }
        }
    }
    return std::nullopt;
}

#ifndef JUCE_WINDOWS

std::vector<Monitor> getMonitors() { return {}; }
std::vector<juce::Rectangle<int>> getOtherPluginWindows(const Displays::Display&, void*) { return {}; }
const Displays::Display* findCached(const String&) { return nullptr; }
bool isWindowInside(void*, const Displays::Display&) { return true; }
bool isWindowOnOtherDisplay(void*, const Displays::Display&) { return false; }
bool isButtonHeld() { return false; }
void keepInCorner(const String&) {}
void installHooks() {}
void useRealInput() {}
void mouseEvent(const String&, const void*, MouseEvType, Point<float>, uint64_t) {}
void mouseScrollEvent(const String&, const void*, Point<float>, float, float, uint64_t) {}
void keyEvent(const String&, const void*, uint16_t, uint64_t) {}
void removeClient(const void*) {}

#else

struct Adapter {
    DISPLAY_DEVICEW device;
    DEVMODEW mode;
    bool attached;  // part of the desktop, mode is valid

    juce::Rectangle<int> getBounds() const {
        return {(int)mode.dmPosition.x, (int)mode.dmPosition.y, (int)mode.dmPelsWidth, (int)mode.dmPelsHeight};
    }
};

static std::vector<Adapter> getAdapters() {
    std::vector<Adapter> ret;
    Adapter a = {};
    a.device.cb = sizeof(a.device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &a.device, 0); i++) {
        if (a.device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) {
            continue;
        }
        a.mode = {};
        a.mode.dmSize = sizeof(a.mode);
        a.attached = (a.device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
                     EnumDisplaySettingsW(a.device.DeviceName, ENUM_CURRENT_SETTINGS, &a.mode);
        ret.push_back(a);
    }
    return ret;
}

std::vector<Monitor> getMonitors() {
    std::vector<Monitor> ret;
    auto adapters = getAdapters();
    for (auto& adapter : adapters) {
        if (!adapter.attached) {
            continue;
        }
        int active = 0;
        Monitor found;
        DISPLAY_DEVICEW mon = {};
        mon.cb = sizeof(mon);
        for (DWORD j = 0; EnumDisplayDevicesW(adapter.device.DeviceName, j, &mon, EDD_GET_DEVICE_INTERFACE_NAME); j++) {
            if (mon.StateFlags & DISPLAY_DEVICE_ACTIVE) {
                active++;
                found.id = String(mon.DeviceID);
                found.name = String(mon.DeviceString);
            }
        }
        // a desktop duplicated across adapters: windows and input would end up on the other screen
        bool overlaps = std::any_of(adapters.begin(), adapters.end(), [&](auto& other) {
            return &other != &adapter && other.attached && other.getBounds().intersects(adapter.getBounds());
        });
        // more than one active monitor: the picture is duplicated, somebody could see it on the other one
        // the primary one is the screen of the server, unless it is virtual: that's the case without a real monitor
        bool visiblePrimary = (adapter.device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) &&
                              !found.id.contains(VIRTUAL_MONITOR_ID);
        if (active == 1 && !overlaps && !visiblePrimary && found.id.isNotEmpty()) {
            found.physicalBounds = adapter.getBounds();
            ret.push_back(found);
        }
    }
    return ret;
}

// Set on our plugin windows, to find those of the other processes
static constexpr const wchar_t* PLUGIN_WINDOW = L"AudioGridderPluginWindow";

std::vector<juce::Rectangle<int>> getOtherPluginWindows(const Displays::Display& disp, void* own) {
    // every time: JUCE can recreate the window
    SetPropW((HWND)own, PLUGIN_WINDOW, reinterpret_cast<HANDLE>(1));

    std::vector<HWND> windows;
    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            if (IsWindowVisible(hwnd) && nullptr != GetPropW(hwnd, PLUGIN_WINDOW)) {
                reinterpret_cast<std::vector<HWND>*>(param)->push_back(hwnd);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&windows));

    std::vector<juce::Rectangle<int>> ret;
    for (auto hwnd : windows) {
        RECT r;
        if (hwnd == (HWND)own || !GetWindowRect(hwnd, &r)) {
            continue;
        }
        auto bounds = juce::Rectangle<int>::leftTopRightBottom(r.left, r.top, r.right, r.bottom);
        if (disp.physicalBounds.intersects(bounds)) {
            // to the nearest logical pixel: rounding outwards would make touching windows overlap
            ret.push_back(((bounds - disp.physicalBounds.getPosition()).toFloat() / (float)disp.scale +
                           disp.totalArea.getPosition().toFloat())
                              .toNearestIntEdges());
        }
    }
    return ret;
}

static juce::Rectangle<int> getWindowBounds(void* hwnd) {
    RECT r = {};
    GetWindowRect((HWND)hwnd, &r);
    return juce::Rectangle<int>::leftTopRightBottom(r.left, r.top, r.right, r.bottom);
}

bool isWindowInside(void* hwnd, const Displays::Display& disp) {
    auto bounds = getWindowBounds(hwnd);
    // one pixel for the rounding of fractional scalings
    return !bounds.isEmpty() && disp.physicalBounds.expanded(1).contains(bounds);
}

bool isWindowOnOtherDisplay(void* hwnd, const Displays::Display& disp) {
    auto bounds = getWindowBounds(hwnd).reduced(1);
    auto& all = Desktop::getInstance().getDisplays().displays;
    return std::any_of(all.begin(), all.end(), [&](auto& d) {
        return d.physicalBounds != disp.physicalBounds && d.physicalBounds.intersects(bounds);
    });
}

//
// Installation of the bundled driver (https://github.com/VirtualDrivers/Virtual-Display-Driver)
//

static constexpr const wchar_t* VDD_ADAPTER = L"Virtual Display Driver";
static constexpr const wchar_t* VDD_HARDWARE_ID = L"Root\\MttVDD";
static constexpr const wchar_t* VDD_CONFIG_DIR = L"C:\\VirtualDisplayDriver";  // fixed in the driver

static bool isVirtual(const Adapter& a) { return wcscmp(a.device.DeviceString, VDD_ADAPTER) == 0; }

static bool hasVirtualAdapter() {
    auto adapters = getAdapters();
    return std::any_of(adapters.begin(), adapters.end(), isVirtual);
}

static bool writeResource(const File& file, const char* data, int size) {
    if (file.replaceWithData(data, (size_t)size)) {
        return true;
    }
    logln("failed to write " << file.getFullPathName());
    return false;
}

static bool hasHardwareId(HDEVINFO devs, SP_DEVINFO_DATA& dev) {
    wchar_t ids[1024] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(devs, &dev, SPDRP_HARDWAREID, nullptr, (PBYTE)ids,
                                           sizeof(ids) - 2 * sizeof(wchar_t), nullptr)) {
        return false;
    }
    for (auto* id = ids; *id != 0; id += wcslen(id) + 1) {
        if (_wcsicmp(id, VDD_HARDWARE_ID) == 0) {
            return true;
        }
    }
    return false;
}

// The driver has no hardware, so its device node is created here, the way devcon does it
static DWORD installDevice(const File& inf) {
    static const GUID displayClass = {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

    auto devs = SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, DIGCF_PRESENT);
    if (INVALID_HANDLE_VALUE == devs) {
        return GetLastError();
    }
    bool exists = false;
    SP_DEVINFO_DATA dev = {};
    dev.cbSize = sizeof(dev);
    for (DWORD i = 0; !exists && SetupDiEnumDeviceInfo(devs, i, &dev); i++) {
        exists = hasHardwareId(devs, dev);
    }
    SetupDiDestroyDeviceInfoList(devs);

    devs = INVALID_HANDLE_VALUE;
    bool created = false;
    DWORD err = 0;
    if (!exists) {
        static const wchar_t hwids[] = L"Root\\MttVDD\0";  // a list, terminated twice
        devs = SetupDiCreateDeviceInfoList(&displayClass, nullptr);
        if (INVALID_HANDLE_VALUE == devs) {
            return GetLastError();
        }
        dev = {};
        dev.cbSize = sizeof(dev);
        created = SetupDiCreateDeviceInfoW(devs, L"Display", &displayClass, nullptr, nullptr, DICD_GENERATE_ID, &dev) &&
                  SetupDiSetDeviceRegistryPropertyW(devs, &dev, SPDRP_HARDWAREID, (const BYTE*)hwids, sizeof(hwids)) &&
                  SetupDiCallClassInstaller(DIF_REGISTERDEVICE, devs, &dev);
        if (!created) {
            err = GetLastError();
        }
    }

    if (0 == err) {
        BOOL reboot = FALSE;
        if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, VDD_HARDWARE_ID, inf.getFullPathName().toWideCharPointer(),
                                                created ? INSTALLFLAG_FORCE : 0, &reboot)) {
            err = GetLastError();
            // the installed driver is newer
            if (!created && ERROR_NO_MORE_ITEMS == err) {
                err = 0;
            }
        }
        if (reboot) {
            logln("the driver asks for a reboot");
        }
        if (0 != err && created && !SetupDiCallClassInstaller(DIF_REMOVE, devs, &dev)) {
            logln("failed to remove the device again: " << String((int64)GetLastError()));
        }
    }

    if (INVALID_HANDLE_VALUE != devs) {
        SetupDiDestroyDeviceInfoList(devs);
    }
    return err;
}

int installDriver() {
    auto tmp = File::getSpecialLocation(File::tempDirectory).getChildFile("ag-vdd-" + Uuid().toString());
    File config{String(VDD_CONFIG_DIR)};
    if (!tmp.createDirectory() || !config.createDirectory()) {
        logln("failed to create " << tmp.getFullPathName() << " or " << config.getFullPathName());
        tmp.deleteRecursively();
        return ERROR_CANNOT_MAKE;
    }

    auto inf = tmp.getChildFile("MttVDD.inf");
    auto settings = config.getChildFile("vdd_settings.xml");
    auto edid = config.getChildFile("user_edid.bin");
    auto license = config.getChildFile("LICENSE");
    bool written = writeResource(inf, BinaryData::MttVDD_inf, BinaryData::MttVDD_infSize) &&
                   writeResource(tmp.getChildFile("MttVDD.dll"), BinaryData::MttVDD_dll, BinaryData::MttVDD_dllSize) &&
                   writeResource(tmp.getChildFile("MttVDD.cat"), BinaryData::MttVDD_cat, BinaryData::MttVDD_catSize) &&
                   // the settings of an existing installation stay, the EDID belongs to our settings. It is written
                   // first, so that a failure is repeated.
                   (settings.existsAsFile() ||
                    (writeResource(edid, BinaryData::user_edid_bin, BinaryData::user_edid_binSize) &&
                     writeResource(settings, BinaryData::vdd_settings_xml, BinaryData::vdd_settings_xmlSize))) &&
                   (license.existsAsFile() || writeResource(license, BinaryData::LICENSE, BinaryData::LICENSESize));

    DWORD err = written ? installDevice(inf) : ERROR_WRITE_FAULT;
    if (0 != err) {
        logln("driver installation failed: " << String((int64)err));
    }
    if (!tmp.deleteRecursively()) {
        logln("failed to delete " << tmp.getFullPathName());
    }
    return (int)err;
}

// Runs installDriver() in an elevated process and returns its result
static DWORD installDriverElevated() {
    auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    auto exe = File::getSpecialLocation(File::currentExecutableFile).getFullPathName();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = exe.toWideCharPointer();
    info.lpParameters = L"-installfakedisplay";
    info.nShow = SW_HIDE;
    DWORD ret = 0;
    if (!ShellExecuteExW(&info)) {
        ret = GetLastError();
    } else if (nullptr == info.hProcess) {
        ret = ERROR_INVALID_HANDLE;
    } else {
        if (WaitForSingleObject(info.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(info.hProcess, &ret)) {
            ret = GetLastError();
        }
        CloseHandle(info.hProcess);
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    return ret;
}

static bool stageMode(const WCHAR* device, DEVMODEW mode, DWORD flags) {
    auto res = ChangeDisplaySettingsExW(device, &mode, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET | flags, nullptr);
    if (DISP_CHANGE_SUCCESSFUL != res) {
        logln("failed to change the settings of " << String(device) << ": " << String((int)res));
    }
    return DISP_CHANGE_SUCCESSFUL == res;
}

static void applyStagedModes() {
    auto res = ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    if (DISP_CHANGE_SUCCESSFUL != res) {
        logln("failed to apply the display settings: " << String((int)res));
    }
}

static bool hasMonitorId(const Adapter& a) {
    DISPLAY_DEVICEW mon = {};
    mon.cb = sizeof(mon);
    for (DWORD i = 0; EnumDisplayDevicesW(a.device.DeviceName, i, &mon, EDD_GET_DEVICE_INTERFACE_NAME); i++) {
        if (String(mon.DeviceID).contains(VIRTUAL_MONITOR_ID)) {
            return true;
        }
    }
    return false;
}

// The driver can have several outputs, this is the one with the monitor
static std::optional<Adapter> getVirtualAdapter() {
    std::optional<Adapter> ret;
    for (auto& a : getAdapters()) {
        if (isVirtual(a) && (!ret || hasMonitorId(a) || (a.attached && !ret->attached && !hasMonitorId(*ret)))) {
            ret = a;
        }
    }
    return ret;
}

// The attached displays apart from the virtual one
static std::vector<Adapter> getRealAdapters() {
    auto ret = getAdapters();
    ret.erase(std::remove_if(ret.begin(), ret.end(), [](auto& a) { return !a.attached || isVirtual(a); }), ret.end());
    return ret;
}

static std::vector<juce::Rectangle<int>> getBounds(const std::vector<Adapter>& adapters) {
    std::vector<juce::Rectangle<int>> ret;
    for (auto& a : adapters) {
        ret.push_back(a.getBounds());
    }
    return ret;
}

// Without a real primary display there is nothing to place the virtual monitor next to
static bool hasPrimary(const std::vector<juce::Rectangle<int>>& bounds) {
    return std::any_of(bounds.begin(), bounds.end(), [](auto& b) { return b.getPosition().isOrigin(); });
}

static bool isSameMode(const Adapter& now, const Adapter& before) {
    return now.attached && now.getBounds() == before.getBounds() &&
           now.mode.dmDisplayOrientation == before.mode.dmDisplayOrientation &&
           now.mode.dmDisplayFrequency == before.mode.dmDisplayFrequency;
}

static bool stageVirtual(const Adapter& target, juce::Point<int> pos) {
    if (target.attached && target.getBounds().getPosition() == pos) {
        return false;
    }
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    mode.dmPosition.x = pos.x;
    mode.dmPosition.y = pos.y;
    mode.dmPelsWidth = target.attached ? target.mode.dmPelsWidth : 3840;
    mode.dmPelsHeight = target.attached ? target.mode.dmPelsHeight : 2160;
    return stageMode(target.device.DeviceName, mode, 0);
}

// Puts the virtual monitor to pos and puts real displays back, that Windows changed when it arrived. Never use
// SetDisplayConfig topologies for this, they rearrange the real monitors.
static void placeVirtualMonitor(const std::vector<Adapter>& real, std::optional<juce::Point<int>> pos) {
    if (!real.empty() && !hasPrimary(getBounds(real))) {
        return;
    }
    bool staged = false;
    for (auto& a : getAdapters()) {
        for (auto& r : real) {
            if (wcscmp(a.device.DeviceName, r.device.DeviceName) == 0 && !isVirtual(a) && !isSameMode(a, r)) {
                DWORD flags = r.getBounds().getPosition().isOrigin() ? CDS_SET_PRIMARY : 0;
                staged = stageMode(r.device.DeviceName, r.mode, flags) || staged;
            }
        }
    }
    if (auto target = getVirtualAdapter(); target && pos) {
        staged = stageVirtual(*target, *pos) || staged;
    }
    if (staged) {
        applyStagedModes();
    }
}

// Undocumented, but what Windows' display settings use: the scaling of one monitor, relative to the recommended one.
// The minimum is always 100%.
struct GetScaling {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t minScaleRel, curScaleRel, maxScaleRel;
};
struct SetScaling {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t scaleRel;
};
static_assert(sizeof(GetScaling) == 0x20 && sizeof(SetScaling) == 0x18);

// Windows recommends up to 300% for large 4K screens, which leaves little room. Changes the given monitor only.
static void setScaling100(const WCHAR* device) {
    UINT32 numPaths = 0, numModes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS) {
        logln("failed to query the display paths");
        return;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) !=
        ERROR_SUCCESS) {
        logln("failed to query the display configuration");
        return;
    }
    paths.resize(numPaths);
    for (auto& path : paths) {
        auto& source = path.sourceInfo;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name), source.adapterId, source.id};
        if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS || wcscmp(name.viewGdiDeviceName, device) != 0) {
            continue;
        }
        GetScaling get = {};
        get.header = {(DISPLAYCONFIG_DEVICE_INFO_TYPE)-3, sizeof(get), source.adapterId, source.id};
        if (DisplayConfigGetDeviceInfo(&get.header) != ERROR_SUCCESS) {
            break;
        }
        SetScaling set = {};
        set.header = {(DISPLAYCONFIG_DEVICE_INFO_TYPE)-4, sizeof(set), source.adapterId, source.id};
        set.scaleRel = get.minScaleRel;
        if (get.curScaleRel == get.minScaleRel || DisplayConfigSetDeviceInfo(&set.header) == ERROR_SUCCESS) {
            return;
        }
        break;
    }
    logln("failed to set the scaling of the virtual monitor to 100%");
}

// JUCE would update its displays only when Windows' notification arrives
static void refreshDisplays() { const_cast<Displays&>(Desktop::getInstance().getDisplays()).refresh(); }

// Returns what is wrong, or an empty string and the id of the usable virtual monitor
static String verifyPlacement(const std::vector<Adapter>& real, String& id) {
    for (auto& r : real) {
        auto now = getAdapters();
        if (std::none_of(now.begin(), now.end(), [&](auto& a) {
                return wcscmp(a.device.DeviceName, r.device.DeviceName) == 0 && isSameMode(a, r);
            })) {
            return "Windows changed the settings of a real display, please check the display settings.";
        }
    }
    auto target = getVirtualAdapter();
    id.clear();
    for (auto& m : getMonitors()) {
        if (m.id.contains(VIRTUAL_MONITOR_ID)) {
            id = m.id;
        }
    }
    if (!target || !target->attached || id.isEmpty()) {
        return "The virtual monitor did not show up. Check Device Manager > Display adapters and the display settings "
               "of Windows.";
    }
    if (!touchesInPointsOnly(target->getBounds(), getBounds(real))) {
        return "Windows did not keep the virtual monitor at a corner of the real displays.";
    }
    bool usable = false;
    runOnMsgThreadSync([&] {
        refreshDisplays();
        usable = nullptr != find(id);
    });
    if (!usable) {
        return "With the scaling of your displays the virtual monitor overlaps a real one for this program. Please use "
               "the same scaling for all displays.";
    }
    return {};
}

static std::atomic_bool s_installing{false};

bool isInstalling() { return s_installing; }

String installVirtualMonitor(String& err) {
    if (s_installing.exchange(true)) {
        err = "The virtual monitor is being installed already.";
        return {};
    }
    struct Done {
        ~Done() { s_installing = false; }
    } done;

    // taken first: the state of the real displays before the new monitor arrives
    auto real = getRealAdapters();

    if (!hasVirtualAdapter()) {
        auto res = installDriverElevated();
        if (ERROR_CANCELLED == res) {
            err = "The installation was cancelled.";
        } else if (0 != res) {
            err = "The installation of the virtual display driver failed (error " + String((int64)res) + ").";
        }
        if (err.isNotEmpty()) {
            logln(err);
            return {};
        }
    }

    for (int i = 0; i < 150 && !hasVirtualAdapter(); i++) {
        Thread::sleep(100);
    }
    Thread::sleep(2000);  // let Windows finish its own changes

    auto target = getVirtualAdapter();
    bool attached = target && target->attached;
    // without a real primary display the virtual one has that role, there is no corner to put it to
    std::vector<juce::Point<int>> positions = {{0, 0}};
    if (hasPrimary(getBounds(real))) {
        positions = getCornerPositions(getBounds(real), attached ? (int)target->mode.dmPelsWidth : 3840,
                                       attached ? (int)target->mode.dmPelsHeight : 2160);
    }
    if (positions.empty()) {
        err = "There is no free corner next to the displays for the virtual monitor.";
        logln(err);
        return {};
    }

    for (int i = 0; i < jmax(3, (int)positions.size()); i++) {
        placeVirtualMonitor(real, positions[(size_t)i % positions.size()]);
        Thread::sleep(2000);
        if (auto placed = getVirtualAdapter(); placed && placed->attached) {
            setScaling100(placed->device.DeviceName);
            Thread::sleep(500);
        }
        String id;
        err = verifyPlacement(real, id);
        if (err.isEmpty()) {
            return id;
        }
        logln(err);
    }

    // the last attempt may have moved a real display
    placeVirtualMonitor(real, std::nullopt);
    return {};
}

void keepInCorner(const String& id) {
    static std::vector<juce::Rectangle<int>> failedLayout;
    auto bounds = getBounds(getRealAdapters());
    auto target = getVirtualAdapter();
    if (s_installing || !hasPrimary(bounds) || !target || !target->attached) {
        return;
    }
    auto isGood = [&] {
        auto now = getVirtualAdapter();
        refreshDisplays();
        return now && now->attached && touchesInPointsOnly(now->getBounds(), getBounds(getRealAdapters())) &&
               nullptr != find(id);
    };
    if (isGood()) {
        failedLayout.clear();
        return;
    }
    // no fight against Windows: try again only when the real displays have changed
    if (bounds == failedLayout) {
        return;
    }
    for (auto pos : getCornerPositions(bounds, (int)target->mode.dmPelsWidth, (int)target->mode.dmPelsHeight)) {
        if (auto now = getVirtualAdapter(); now && stageVirtual(*now, pos)) {
            applyStagedModes();
        }
        if (isGood()) {
            logln("moved the virtual monitor back to a corner");
            return;
        }
    }
    logln("failed to move the virtual monitor to a corner");
    failedLayout = bounds;
}

// Marks posted input. Windows uses none of these bits; the message hook removes them before a plugin sees the message.
static constexpr WPARAM MOUSE_FAKE = 0x8000, MOUSE_ALT = 0x4000;
static constexpr LPARAM KEY_FAKE = 1 << 25, KEY_SHIFT = 1 << 26, KEY_CONTROL = 1 << 27, KEY_ALT = 1 << 28;
// Part of the repeat count, which is always 1 for a key-up.
static constexpr LPARAM KEY_REQUEUED = 1 << 8;

// Set on a window by the sender with a posted mouse move, removed by the receiver when it is ready for the next one
static constexpr const wchar_t* MOVE_PENDING = L"AudioGridderMovePending";

static constexpr int MK_BUTTONS = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON;

static bool hasModifier(uint64_t flags, void (*setter)(uint64_t&)) {
    uint64_t f = 0;
    setter(f);
    return (flags & f) != 0;
}

//
// Receiver: runs in the process that owns the plugin windows. Written on the message thread, the hooked functions read
// it from any thread.
//

static std::atomic_bool g_fake{false};
static std::atomic<POINT> g_pos{POINT{0, 0}};
static std::atomic_int g_buttons{0};
static std::atomic_bool g_shift{false}, g_control{false}, g_alt{false};
static std::atomic<HWND> g_root{nullptr};   // reported as the foreground window
static std::atomic<HWND> g_leave{nullptr};  // wants a WM_MOUSELEAVE
// Plugins move the cursor while a knob is dragged. The client's cursor does not follow, so shift its positions instead.
static std::atomic<POINT> g_warp{POINT{0, 0}};

static decltype(&GetCursorPos) realGetCursorPos;
static decltype(&SetCursorPos) realSetCursorPos;
static decltype(&GetMessagePos) realGetMessagePos;
static decltype(&TrackMouseEvent) realTrackMouseEvent;
static decltype(&GetAsyncKeyState) realGetAsyncKeyState;
static decltype(&GetForegroundWindow) realGetForegroundWindow;
static decltype(&ClipCursor) realClipCursor;
static decltype(&SetActiveWindow) realSetActiveWindow;
static decltype(&SetFocus) realSetFocus;
static decltype(&SetForegroundWindow) realSetForegroundWindow;

// Modifiers per scan code: the WM_CHAR of a key arrives later than its WM_KEYDOWN and has no markers
struct Modifiers {
    bool shift = false, control = false, alt = false;
};
static Modifiers g_keyModifiers[256];

static HWND g_ackWindow = nullptr;  // got a mouse move that is not confirmed yet
static UINT_PTR g_ackTimer = 0;

static BOOL WINAPI fakeGetCursorPos(LPPOINT p) {
    if (!g_fake || nullptr == p) {
        return realGetCursorPos(p);
    }
    *p = g_pos;
    return TRUE;
}

static BOOL WINAPI fakeSetCursorPos(int x, int y) {
    if (!g_fake) {
        return realSetCursorPos(x, y);
    }
    POINT pos = g_pos, warp = g_warp;
    g_warp = POINT{warp.x + x - pos.x, warp.y + y - pos.y};
    g_pos = POINT{x, y};
    return TRUE;
}

static DWORD WINAPI fakeGetMessagePos() {
    if (!g_fake) {
        return realGetMessagePos();
    }
    POINT pos = g_pos;
    return (DWORD)MAKELONG(pos.x, pos.y);
}

static BOOL WINAPI fakeTrackMouseEvent(LPTRACKMOUSEEVENT ev) {
    if (!g_fake || nullptr == ev || (ev->dwFlags & TME_QUERY)) {
        return realTrackMouseEvent(ev);
    }
    // the real cursor is somewhere else, Windows would report at once that it left
    if (ev->dwFlags & TME_LEAVE) {
        if (!(ev->dwFlags & TME_CANCEL)) {
            g_leave = ev->hwndTrack;
        } else if (g_leave == ev->hwndTrack) {
            g_leave = nullptr;
        }
    }
    return TRUE;
}

static bool isFakeKeyDown(int vk) {
    switch (vk) {
        case VK_LBUTTON:
            return g_buttons & MK_LBUTTON;
        case VK_RBUTTON:
            return g_buttons & MK_RBUTTON;
        case VK_MBUTTON:
            return g_buttons & MK_MBUTTON;
        case VK_SHIFT:
        case VK_LSHIFT:
            return g_shift;
        case VK_CONTROL:
        case VK_LCONTROL:
            return g_control;
        case VK_MENU:
        case VK_LMENU:
            return g_alt;
        default:
            return false;
    }
}

static SHORT WINAPI fakeGetAsyncKeyState(int vk) {
    if (!g_fake) {
        return realGetAsyncKeyState(vk);
    }
    return isFakeKeyDown(vk) ? (SHORT)0x8000 : (SHORT)0;
}

static HWND WINAPI fakeGetForegroundWindow() {
    HWND root = g_root;
    return g_fake && nullptr != root ? root : realGetForegroundWindow();
}

static BOOL WINAPI fakeClipCursor(const RECT* r) { return g_fake ? TRUE : realClipCursor(r); }

// Without isolation the server's own windows are in this process too, so activating a plugin window would take the focus
// from the user of the server.
static bool stealsFocus(HWND target) {
    if (!g_fake || nullptr == target) {
        return false;
    }
    auto foreground = realGetForegroundWindow();
    DWORD pid = 0;
    return nullptr != foreground && GetWindowThreadProcessId(foreground, &pid) != 0 && pid == GetCurrentProcessId() &&
           MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST) !=
               MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
}

static HWND WINAPI fakeSetActiveWindow(HWND hwnd) { return stealsFocus(hwnd) ? nullptr : realSetActiveWindow(hwnd); }

static HWND WINAPI fakeSetFocus(HWND hwnd) { return stealsFocus(hwnd) ? nullptr : realSetFocus(hwnd); }

static BOOL WINAPI fakeSetForegroundWindow(HWND hwnd) {
    return stealsFocus(hwnd) ? FALSE : realSetForegroundWindow(hwnd);
}

// GetKeyState and TranslateMessage use the key state of the thread
static void updateThreadKeyState() {
    BYTE keys[256];
    if (GetKeyboardState(keys)) {
        for (int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL,
                       VK_RCONTROL, VK_MENU, VK_LMENU, VK_RMENU}) {
            bool down = g_fake ? isFakeKeyDown(vk) : (GetAsyncKeyState(vk) & 0x8000) != 0;
            keys[vk] = down ? 0x80 : 0;
        }
        if (g_fake) {
            keys[VK_CAPITAL] = 0;
        }
        SetKeyboardState(keys);
    }
}

static void postLeave() {
    if (auto hwnd = g_leave.exchange(nullptr)) {
        PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
    }
}

bool isButtonHeld() { return g_buttons != 0; }

void useRealInput() {
    bool wasFake = g_fake.exchange(false);
    g_buttons = 0;
    g_shift = g_control = g_alt = false;
    g_warp = POINT{0, 0};
    g_root = nullptr;
    if (wasFake) {
        updateThreadKeyState();
    }
    postLeave();
}

// A real message arrived. A drag of the client goes on with its next message, so keep its state.
static void yieldToRealInput() {
    if (g_buttons == 0) {
        useRealInput();
    } else if (g_fake.exchange(false)) {
        updateThreadKeyState();
    }
}

static void CALLBACK confirmMove(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    g_ackTimer = 0;
    if (nullptr != g_ackWindow) {
        RemovePropW(g_ackWindow, MOVE_PENDING);
        g_ackWindow = nullptr;
    }
}

// Windows delivers timers after all other messages and paints, so the plugin has shown this move before the next one
static void confirmMoveWhenIdle(HWND hwnd) {
    if (nullptr != g_ackWindow && g_ackWindow != hwnd) {
        RemovePropW(g_ackWindow, MOVE_PENDING);
    }
    g_ackWindow = hwnd;
    g_ackTimer = SetTimer(nullptr, g_ackTimer, USER_TIMER_MINIMUM, &confirmMove);
}

static void setModifiers(bool shift, bool control, bool alt) {
    g_shift = shift;
    g_control = control;
    g_alt = alt;
    g_fake = true;
    updateThreadKeyState();
}

static void receiveMouse(MSG& msg) {
    bool isWheel = msg.message == WM_MOUSEWHEEL || msg.message == WM_MOUSEHWHEEL;
    auto keys = LOWORD(msg.wParam);
    bool alt = keys & MOUSE_ALT;
    msg.wParam &= ~(MOUSE_FAKE | MOUSE_ALT);

    int buttons = keys & MK_BUTTONS;
    if (g_buttons == 0 && buttons == 0) {
        g_warp = POINT{0, 0};
    }
    POINT pos = {GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam)};
    if (!isWheel) {
        ClientToScreen(msg.hwnd, &pos);
    }
    POINT warp = g_warp;
    pos.x += warp.x;
    pos.y += warp.y;
    g_pos = pos;
    msg.pt = pos;
    if (!isWheel) {
        ScreenToClient(msg.hwnd, &pos);
    }
    msg.lParam = MAKELPARAM(pos.x, pos.y);

    g_buttons = buttons;
    setModifiers(keys & MK_SHIFT, keys & MK_CONTROL, alt);

    if (msg.message == WM_MOUSEMOVE) {
        confirmMoveWhenIdle(msg.hwnd);
    }

    if (g_leave != msg.hwnd) {
        postLeave();
    }

    auto root = GetAncestor(msg.hwnd, GA_ROOT);
    if (!IsWindow(g_root)) {
        g_root = root;
    }

    switch (msg.message) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK: {
            // Windows does this for a real click. The window gets active in its thread only, not in the foreground.
            auto res = SendMessageW(msg.hwnd, WM_MOUSEACTIVATE, (WPARAM)root, MAKELPARAM(HTCLIENT, msg.message));
            bool activate = res != MA_NOACTIVATE && res != MA_NOACTIVATEANDEAT &&
                            !(GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
            if (activate) {
                g_root = root;
                if (GetActiveWindow() != root) {
                    SetActiveWindow(root);
                }
            }
            if (res == MA_ACTIVATEANDEAT || res == MA_NOACTIVATEANDEAT) {
                msg.message = WM_NULL;
            }
            break;
        }
        default:
            break;
    }
}

static void receiveKey(MSG& msg) {
    auto& mods = g_keyModifiers[(msg.lParam >> 16) & 0xff];
    if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
        mods = {(msg.lParam & KEY_SHIFT) != 0, (msg.lParam & KEY_CONTROL) != 0, (msg.lParam & KEY_ALT) != 0};
        setModifiers(mods.shift, mods.control, mods.alt);
    } else if (!(msg.lParam & KEY_REQUEUED)) {
        // the WM_CHAR is behind this message in the queue, but the plugin has to see it before the key is released
        PostMessageW(msg.hwnd, msg.message, msg.wParam, msg.lParam | KEY_REQUEUED);
        msg.message = WM_NULL;
        return;
    } else {
        // the client sends no event for released modifiers, so they end with the key
        setModifiers(false, false, false);
    }
    msg.lParam &= ~(KEY_FAKE | KEY_SHIFT | KEY_CONTROL | KEY_ALT | KEY_REQUEUED);
}

static LRESULT CALLBACK getMessageHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && (wParam & PM_REMOVE)) {
        auto& msg = *reinterpret_cast<MSG*>(lParam);
        if (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST) {
            if (msg.wParam & MOUSE_FAKE) {
                receiveMouse(msg);
            } else {
                yieldToRealInput();
            }
        } else if (msg.message >= WM_NCMOUSEMOVE && msg.message <= WM_NCXBUTTONDBLCLK) {
            yieldToRealInput();
        } else if (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP || msg.message == WM_SYSKEYDOWN ||
                   msg.message == WM_SYSKEYUP) {
            if (msg.lParam & KEY_FAKE) {
                receiveKey(msg);
            } else {
                yieldToRealInput();
            }
        } else if (g_fake && (msg.message == WM_CHAR || msg.message == WM_DEADCHAR || msg.message == WM_SYSCHAR ||
                              msg.message == WM_SYSDEADCHAR)) {
            auto& mods = g_keyModifiers[(msg.lParam >> 16) & 0xff];
            setModifiers(mods.shift, mods.control, mods.alt);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

template <typename F>
static bool hookFunction(const char* name, F detour, F& original) {
    auto status = MH_CreateHookApi(L"user32", name, reinterpret_cast<LPVOID>(detour),
                                   reinterpret_cast<LPVOID*>(&original));
    if (status != MH_OK) {
        logln("error: can't hook " << name << ": " << MH_StatusToString(status));
    }
    return status == MH_OK;
}

void installHooks() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;

    bool ok = MH_Initialize() == MH_OK;
    ok = ok && hookFunction("GetCursorPos", &fakeGetCursorPos, realGetCursorPos);
    ok = ok && hookFunction("SetCursorPos", &fakeSetCursorPos, realSetCursorPos);
    ok = ok && hookFunction("GetMessagePos", &fakeGetMessagePos, realGetMessagePos);
    ok = ok && hookFunction("TrackMouseEvent", &fakeTrackMouseEvent, realTrackMouseEvent);
    ok = ok && hookFunction("GetAsyncKeyState", &fakeGetAsyncKeyState, realGetAsyncKeyState);
    ok = ok && hookFunction("GetForegroundWindow", &fakeGetForegroundWindow, realGetForegroundWindow);
    ok = ok && hookFunction("ClipCursor", &fakeClipCursor, realClipCursor);
    ok = ok && hookFunction("SetActiveWindow", &fakeSetActiveWindow, realSetActiveWindow);
    ok = ok && hookFunction("SetFocus", &fakeSetFocus, realSetFocus);
    ok = ok && hookFunction("SetForegroundWindow", &fakeSetForegroundWindow, realSetForegroundWindow);
    ok = ok && MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
    if (!ok) {
        logln("error: input hooks failed, plugins will see the real mouse and keyboard");
    }
    // always needed, it removes the markers from the posted messages
    if (nullptr == SetWindowsHookExW(WH_GETMESSAGE, &getMessageHook, nullptr, GetCurrentThreadId())) {
        logln("error: can't install the message hook: " << (int)GetLastError());
    }
}

//
// Sender: runs in the process that talks to the client, which is not the owner of the windows with per-plugin isolation
//

// Posted moves are not merged like real ones. Only one is on its way, a newer one waits here and replaces the older.
struct Move {
    HWND hwnd;
    WPARAM keys;
    POINT pt;  // on the screen
};

// The input state of one client. Several can use editors in this process.
struct Client {
    int held = 0;               // pressed buttons
    HWND heldWindow = nullptr;  // where the first one was pressed
    int swallowUp = 0;          // buttons whose press was used for a native menu
    HWND keyWindow = nullptr;   // gets the key presses: last pressed, without a press yet last hovered
    HWND keyRoot = nullptr;     // the editor window of keyWindow
    bool pressed = false;
    std::optional<Move> nextMove;
    HWND moveWindow = nullptr;  // got the last posted move
    DWORD moveTime = 0;
    bool waiting = false;  // for the confirmation of a move
    UINT lastMessage = 0;  // of the last press, for double clicks
    HWND lastHwnd = nullptr;
    POINT lastPt = {};
    DWORD lastTime = 0;

    void setKeyWindow(HWND hwnd) {
        keyWindow = hwnd;
        keyRoot = GetAncestor(hwnd, GA_ROOTOWNER);
    }
    void hover(HWND hwnd) {
        // the press does not count anymore when its editor was closed
        if (!pressed || !IsWindowVisible(keyRoot)) {
            pressed = false;
            setKeyWindow(hwnd);
        }
    }
};
static std::map<const void*, Client> s_clients;

void removeClient(const void* client) { s_clients.erase(client); }

static GUITHREADINFO getThreadInfo(HWND hwnd) {
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (nullptr == hwnd || !GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, nullptr), &info)) {
        info = {};
    }
    return info;
}

const Displays::Display* findCached(const String& id) {
    static String lastId;
    static uint32 lastTime = 0;
    static juce::Rectangle<int> bounds;
    auto now = Time::getMillisecondCounter();
    if (id != lastId || now - lastTime > 1000) {
        auto* d = find(id);
        bounds = nullptr != d ? d->physicalBounds : juce::Rectangle<int>();
        lastId = id;
        lastTime = now;
    }
    if (!bounds.isEmpty()) {
        for (auto& d : Desktop::getInstance().getDisplays().displays) {
            if (d.physicalBounds == bounds) {
                return isSeparate(d) ? &d : nullptr;
            }
        }
    }
    return nullptr;
}

static bool isOnDisplay(HWND hwnd, const Displays::Display& disp) {
    RECT r;
    // a hidden window keeps its position
    return nullptr != hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) &&
           disp.physicalBounds.intersects(juce::Rectangle<int>::leftTopRightBottom(r.left, r.top, r.right, r.bottom));
}

static bool toPhysical(const Displays::Display& disp, Point<float> pos, POINT& pt) {
    auto p = Desktop::getInstance().getDisplays().logicalToPhysical(pos, &disp).roundToInt();
    pt = {p.x, p.y};
    return disp.physicalBounds.contains(p);
}

static HWND windowAt(POINT pt) {
    auto hwnd = WindowFromPoint(pt);
    if (nullptr == hwnd) {
        return nullptr;
    }
    // never click on the desktop, the taskbar or an Explorer window
    DWORD pid = 0, shellPid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    return pid != shellPid ? hwnd : nullptr;
}

static WPARAM getMouseKeys(int held, uint64_t flags) {
    WPARAM keys = MOUSE_FAKE | (WPARAM)held;
    if (hasModifier(flags, setShiftKey)) {
        keys |= MK_SHIFT;
    }
    if (hasModifier(flags, setControlKey)) {
        keys |= MK_CONTROL;
    }
    if (hasModifier(flags, setAltKey)) {
        keys |= MOUSE_ALT;
    }
    return keys;
}

// Native menus read the real mouse, so pick the item directly
static void clickMenu(HWND hwnd, const GUITHREADINFO& info, POINT pt) {
    WCHAR cls[16] = {};
    GetClassNameW(hwnd, cls, 16);
    if (String(cls) != "#32768") {
        PostMessageW(nullptr != info.hwndMenuOwner ? info.hwndMenuOwner : hwnd, WM_CANCELMODE, 0, 0);
        return;
    }
    IAccessible* acc = nullptr;
    VARIANT child;
    VariantInit(&child);
    if (SUCCEEDED(AccessibleObjectFromPoint(pt, &acc, &child)) && nullptr != acc) {
        if (FAILED(acc->accDoDefaultAction(child))) {
            logln("can't select the menu item");
        }
        acc->Release();
    }
    VariantClear(&child);
}

static bool isMovePending(const Client& c) {
    // the limit is for plugins that are too busy or filter the timer message
    return GetTickCount() - c.moveTime < 250 && nullptr != GetPropW(c.moveWindow, MOVE_PENDING);
}

static void postNextMove(Client& c) {
    if (!c.nextMove) {
        return;
    }
    auto m = *c.nextMove;
    c.nextMove.reset();
    // a child window of another thread (web views) has no message hook that could confirm the move
    if (GetWindowThreadProcessId(m.hwnd, nullptr) ==
        GetWindowThreadProcessId(GetAncestor(m.hwnd, GA_ROOT), nullptr)) {
        SetPropW(m.hwnd, MOVE_PENDING, reinterpret_cast<HANDLE>(1));
    }
    c.moveWindow = m.hwnd;
    c.moveTime = GetTickCount();
    ScreenToClient(m.hwnd, &m.pt);
    PostMessageW(m.hwnd, WM_MOUSEMOVE, m.keys, MAKELPARAM(m.pt.x, m.pt.y));
}

static void postNextMoveWhenConfirmed(const void* client) {
    auto it = s_clients.find(client);
    if (it == s_clients.end() || it->second.waiting) {
        return;
    }
    auto& c = it->second;
    if (!isMovePending(c)) {
        postNextMove(c);
    } else if (c.nextMove) {
        c.waiting = true;
        Timer::callAfterDelay(10, [client] {
            if (auto found = s_clients.find(client); found != s_clients.end()) {
                found->second.waiting = false;
                postNextMoveWhenConfirmed(client);
            }
        });
    }
}

// Another client drags something in this window
static bool isHeldByOther(const Client& c, HWND hwnd) {
    return std::any_of(s_clients.begin(), s_clients.end(), [&](auto& other) {
        return &other.second != &c && other.second.held != 0 &&
               GetAncestor(other.second.heldWindow, GA_ROOTOWNER) == GetAncestor(hwnd, GA_ROOTOWNER);
    });
}

void mouseEvent(const String& id, const void* client, MouseEvType t, Point<float> pos, uint64_t flags) {
    auto& c = s_clients[client];
    int button = 0;
    bool down = false, up = false;
    UINT message = WM_MOUSEMOVE;
    switch (t) {
        case MouseEvType::LEFT_DOWN:
        case MouseEvType::LEFT_UP:
            button = MK_LBUTTON;
            down = t == MouseEvType::LEFT_DOWN;
            message = down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
            break;
        case MouseEvType::RIGHT_DOWN:
        case MouseEvType::RIGHT_UP:
            button = MK_RBUTTON;
            down = t == MouseEvType::RIGHT_DOWN;
            message = down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
            break;
        case MouseEvType::OTHER_DOWN:
        case MouseEvType::OTHER_UP:
            button = MK_MBUTTON;
            down = t == MouseEvType::OTHER_DOWN;
            message = down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
            break;
        case MouseEvType::MOVE:
        case MouseEvType::LEFT_DRAG:
        case MouseEvType::RIGHT_DRAG:
        case MouseEvType::OTHER_DRAG:
            break;
        default:
            // a double click arrives as two clicks as well
            return;
    }
    up = button != 0 && !down;

    if (c.held != 0 && !IsWindow(c.heldWindow)) {
        c.held = 0;
    }
    if (up && (c.swallowUp & button)) {
        c.swallowUp &= ~button;
        return;
    }
    if (up && !(c.held & button)) {
        return;
    }

    auto* disp = findCached(id);
    POINT pt = {};
    bool inside = nullptr != disp && toPhysical(*disp, pos, pt);
    if (nullptr == disp && up) {
        // the monitor is gone, but the plugin still has to see the release
        GetCursorPos(&pt);
    } else if (nullptr == disp || (!inside && c.held == 0)) {
        return;
    }

    auto hwnd = c.held != 0 ? c.heldWindow : windowAt(pt);
    if (nullptr == hwnd) {
        return;
    }
    auto info = getThreadInfo(hwnd);
    if (info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) {
        if (down) {
            c.swallowUp |= button;
            clickMenu(hwnd, info, pt);
        } else if (up) {
            // the menu opened on the press
            c.held &= ~button;
        }
        return;
    }
    if (nullptr != info.hwndCapture && !isHeldByOther(c, info.hwndCapture)) {
        if (nullptr != disp && isOnDisplay(info.hwndCapture, *disp)) {
            hwnd = info.hwndCapture;
        } else if (!up && c.held == 0) {
            // the user of the server is dragging something in one of our own windows
            return;
        }
    }

    if (down) {
        // posted clicks never become double clicks on their own
        auto now = GetTickCount();
        if (message == c.lastMessage && hwnd == c.lastHwnd && now - c.lastTime <= GetDoubleClickTime() &&
            std::abs(pt.x - c.lastPt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
            std::abs(pt.y - c.lastPt.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2) {
            c.lastMessage = 0;
            if (GetClassLongPtrW(hwnd, GCL_STYLE) & CS_DBLCLKS) {
                message += WM_LBUTTONDBLCLK - WM_LBUTTONDOWN;
            }
        } else {
            c.lastMessage = message;
            c.lastHwnd = hwnd;
            c.lastPt = pt;
            c.lastTime = now;
        }
        if (c.held == 0) {
            c.heldWindow = hwnd;
        }
        c.held |= button;
        c.pressed = true;
        c.setKeyWindow(hwnd);
    } else if (up) {
        c.held &= ~button;
    }

    c.hover(hwnd);
    if (button == 0) {
        c.nextMove = Move{hwnd, getMouseKeys(c.held, flags), pt};
        postNextMoveWhenConfirmed(client);
        return;
    }
    postNextMove(c);
    ScreenToClient(hwnd, &pt);
    PostMessageW(hwnd, message, getMouseKeys(c.held, flags), MAKELPARAM(pt.x, pt.y));
}

void mouseScrollEvent(const String& id, const void* client, Point<float> pos, float deltaX, float deltaY,
                      uint64_t flags) {
    auto& c = s_clients[client];
    auto* disp = findCached(id);
    POINT pt;
    if (nullptr == disp || !toPhysical(*disp, pos, pt)) {
        return;
    }
    auto hwnd = windowAt(pt);
    if (nullptr == hwnd) {
        return;
    }
    c.hover(hwnd);
    postNextMove(c);
    auto post = [&](UINT message, float delta) {
        // same factor as KeyAndMouse.cpp
        auto d = (short)jlimit(-32767L, 32767L, lround(delta * 512));
        if (d != 0) {
            PostMessageW(hwnd, message, MAKEWPARAM(getMouseKeys(c.held, flags), d), MAKELPARAM(pt.x, pt.y));
        }
    };
    post(WM_MOUSEWHEEL, deltaY);
    post(WM_MOUSEHWHEEL, deltaX);
}

void keyEvent(const String& id, const void* client, uint16_t keyCode, uint64_t flags) {
    auto& c = s_clients[client];
    auto* disp = findCached(id);
    UINT vk = getVK(keyCode);
    if (nullptr == disp || vk == 0) {
        return;
    }
    // the focus is per thread, it can be in the editor of another client
    auto hwnd = getThreadInfo(c.keyRoot).hwndFocus;
    if (!isOnDisplay(hwnd, *disp) || GetAncestor(hwnd, GA_ROOTOWNER) != c.keyRoot) {
        // a popup that had the press may be gone
        hwnd = isOnDisplay(c.keyWindow, *disp) ? c.keyWindow : c.keyRoot;
        if (!isOnDisplay(hwnd, *disp)) {
            return;
        }
    }

    postNextMove(c);

    bool control = hasModifier(flags, setControlKey);
    bool alt = hasModifier(flags, setAltKey);
    LPARAM lParam = 1 | KEY_FAKE | ((LPARAM)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16);
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_INSERT:
        case VK_DELETE:
        case VK_DIVIDE:
            lParam |= KF_EXTENDED << 16;
            break;
        default:
            break;
    }
    if (hasModifier(flags, setShiftKey)) {
        lParam |= KEY_SHIFT;
    }
    if (control) {
        lParam |= KEY_CONTROL;
    }
    if (alt) {
        lParam |= KEY_ALT;
    }
    bool sys = alt && !control;
    if (sys) {
        lParam |= KF_ALTDOWN << 16;
    }
    PostMessageW(hwnd, sys ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, lParam);
    PostMessageW(hwnd, sys ? WM_SYSKEYUP : WM_KEYUP, vk, lParam | (LPARAM)0xC0000000);
}

#endif

}  // namespace e47::FakeDisplay
