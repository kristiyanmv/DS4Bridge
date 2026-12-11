#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <setupapi.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <share.h>
#include <strsafe.h>
#include <urlmon.h>
#include <mmsystem.h>
#include <bluetoothapis.h>

extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "ViGEm/Client.h"
#include "resource.h"
#include "../src/Crc32.h"
#include "../src/Ds4Descriptors.h"
#include "../src/Ds4Protocol.h"
#include "../src/AudioDsp.h"
#include "../src/SbcMini.h"
#include "../src/InputDebugger.h"
#include "../src/UsbipAudioServer.h"

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT ID_TRAY_STATUS = 1001;
constexpr UINT ID_TRAY_PING_ALL = 1002;
constexpr UINT ID_TRAY_RELEASE_ALL = 1003;
constexpr UINT ID_TRAY_RECONNECT = 1004;
constexpr UINT ID_TRAY_SCAN = 1005;
constexpr UINT ID_TRAY_AUTOSTART = 1006;
constexpr UINT ID_TRAY_DRIVERS = 1007;
constexpr UINT ID_TRAY_OPEN_LOG = 1008;
constexpr UINT ID_TRAY_EXIT = 1009;
constexpr UINT ID_TRAY_JITTER = 1010;
constexpr UINT ID_TRAY_DISCONNECT_ALL = 1011;
constexpr UINT ID_TRAY_DEBUGGER = 1012;
constexpr UINT ID_TRAY_ABOUT_VERSION = 1013;
constexpr UINT ID_TRAY_ABOUT_REPO = 1014;
constexpr UINT ID_TRAY_PING_ITEM_BASE = 2000;
constexpr UINT ID_TRAY_PING_ITEM_MAX = 2064;
constexpr UINT ID_TRAY_DISCONNECT_ITEM_BASE = 2100;
constexpr UINT ID_TRAY_DISCONNECT_ITEM_MAX = 2164;
constexpr UINT ID_TRAY_AUDIO_AUTO_BASE = 2200;
constexpr UINT ID_TRAY_AUDIO_AUTO_MAX = 2264;
constexpr UINT ID_TRAY_AUDIO_SPEAKER_BASE = 2300;
constexpr UINT ID_TRAY_AUDIO_SPEAKER_MAX = 2364;
constexpr UINT ID_TRAY_AUDIO_HEADSET_BASE = 2400;
constexpr UINT ID_TRAY_AUDIO_HEADSET_MAX = 2464;
constexpr UINT ID_TRAY_AUDIO_OFF_BASE = 2500;
constexpr UINT ID_TRAY_AUDIO_OFF_MAX = 2564;
constexpr UINT ID_TRAY_AUDIO_EQ_RAW_BASE = 2600;
constexpr UINT ID_TRAY_AUDIO_EQ_RAW_MAX = 2664;
constexpr UINT ID_TRAY_AUDIO_EQ_HIGH_BASE = 2700;
constexpr UINT ID_TRAY_AUDIO_EQ_HIGH_MAX = 2764;
constexpr UINT ID_TRAY_INSPECT_ITEM_BASE = 2800;
constexpr UINT ID_TRAY_INSPECT_ITEM_MAX = 2864;

enum class AudioRouteMode : int {
    Auto = 0,
    Speaker = 1,
    Headset = 2,
    Off = 3
};

enum class AudioEqMode : int {
    Raw = 0,
    IncreasedHighs = 1
};

UsbipAudioServer g_AudioServer;
std::atomic<bool> g_UsbipAttachElevDeclined{ false };

#define DS4_WIDE_LITERAL_IMPL(x) L## #x
#define DS4_WIDE_LITERAL(x) DS4_WIDE_LITERAL_IMPL(x)
#ifdef DS4BRIDGE_VERSION
constexpr wchar_t kAppVersion[] = DS4_WIDE_LITERAL(DS4BRIDGE_VERSION);
#else
constexpr wchar_t kAppVersion[] = L"1.4.1";
#endif
constexpr wchar_t kRepoUrl[] = L"https://github.com/kristiyanmv/DS4Bridge";

constexpr wchar_t kWindowClassName[] = L"DS4BridgeHiddenWindow";
constexpr wchar_t kMutexName[] = L"Local\\DS4BridgeApp_Singleton";

struct BtHidDeviceInfo {
    std::wstring path;
    std::wstring normalizedKey;
    std::wstring instanceId;
    std::wstring serialLabel;
    USHORT vendorId = 0;
    USHORT productId = 0;
    USHORT inputReportLen = 0;
    USHORT outputReportLen = 0;
};

std::wstring ToLower(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return s;
}

class Logger {
public:
    void Init(bool consoleMode) {
        std::lock_guard<std::mutex> lock(mu_);
        console_ = consoleMode;

        PWSTR localAppData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData))) {
            std::wstring dir = std::wstring(localAppData) + L"\\DS4Bridge";
            CoTaskMemFree(localAppData);
            CreateDirectoryW(dir.c_str(), nullptr);
            logPath_ = dir + L"\\ds4bridge.log";
            file_ = _wfsopen(logPath_.c_str(), L"a+, ccs=UTF-8", _SH_DENYNO);
        }
    }

    ~Logger() {
        std::lock_guard<std::mutex> lock(mu_);
        if (file_) {
            fclose(file_);
            file_ = nullptr;
        }
    }

    const std::wstring& Path() const { return logPath_; }

    void Log(const wchar_t* fmt, ...) {
        wchar_t msg[1024];
        va_list args;
        va_start(args, fmt);
        _vsnwprintf_s(msg, _countof(msg), _TRUNCATE, fmt, args);
        va_end(args);

        SYSTEMTIME st{};
        GetLocalTime(&st);

        wchar_t line[1152];
        swprintf_s(line, L"[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);

        std::lock_guard<std::mutex> lock(mu_);
        if (console_) {
            wprintf(L"%s", line);
            fflush(stdout);
        }
        if (file_) {
            fwprintf(file_, L"%s", line);
            fflush(file_);
        }
    }

private:
    std::mutex mu_;
    FILE* file_ = nullptr;
    std::wstring logPath_;
    bool console_ = false;
};

Logger g_Log;
std::atomic<bool> g_Quit{ false };
std::atomic<bool> g_Paused{ false };
std::atomic<bool> g_DeviceChangeSignal{ true };
std::atomic<bool> g_HidHideScanRequested{ true };
std::atomic<bool> g_ForceAppRegRetry{ true };
std::mutex g_StatusMu;
std::wstring g_StatusText = L"DS4Bridge: Searching for Bluetooth DualShock 4...";
HWND g_Hwnd = nullptr;
NOTIFYICONDATAW g_Nid{};

void UpdateTrayStatus(const std::wstring& text) {
    {
        std::lock_guard<std::mutex> lock(g_StatusMu);
        if (g_StatusText == text) {
            return;
        }
        g_StatusText = text;
    }
    if (g_Hwnd) {
        wcsncpy_s(g_Nid.szTip, text.c_str(), _TRUNCATE);
        g_Nid.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &g_Nid);
    }
}

std::wstring GetTrayStatus() {
    std::lock_guard<std::mutex> lock(g_StatusMu);
    return g_StatusText;
}

std::wstring FormatSerialLabel(const std::wstring& serial, const std::wstring& instanceId) {
    if (!serial.empty()) {
        return serial;
    }
    size_t lastSlash = instanceId.find_last_of(L'\\');
    if (lastSlash != std::wstring::npos && lastSlash + 1 < instanceId.size()) {
        std::wstring tail = instanceId.substr(lastSlash + 1);
        if (tail.size() > 14) {
            tail = tail.substr(0, 14);
        }
        return tail;
    }
    return L"BT";
}

std::vector<BtHidDeviceInfo> FindAllBluetoothDs4() {
    std::vector<BtHidDeviceInfo> results;
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devInfo = SetupDiGetClassDevsW(
        &hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return results;
    }

    SP_DEVICE_INTERFACE_DATA ifaceData{};
    ifaceData.cbSize = sizeof(ifaceData);

    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &hidGuid, idx, &ifaceData); ++idx) {
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifaceData, nullptr, 0, &reqSize, nullptr);
        if (reqSize == 0) {
            continue;
        }

        std::vector<uint8_t> detailBuf(reqSize);
        auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        SP_DEVINFO_DATA devInfoData{};
        devInfoData.cbSize = sizeof(devInfoData);

        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &ifaceData, detail, reqSize, nullptr, &devInfoData)) {
            continue;
        }

        std::wstring path(detail->DevicePath);
        std::wstring lower = ToLower(path);
        // Match only Bluetooth HID profile interfaces; ignore wired USB and ViGEm virtual DS4s.
        if (lower.find(L"00001124-0000-1000-8000-00805f9b34fb") == std::wstring::npos &&
            lower.find(L"bthenum") == std::wstring::npos) {
            continue;
        }

        wchar_t instBuf[512]{};
        std::wstring instanceId;
        if (SetupDiGetDeviceInstanceIdW(devInfo, &devInfoData, instBuf, _countof(instBuf), nullptr)) {
            instanceId = instBuf;
        }

        HANDLE h = CreateFileW(
            path.c_str(),
            0,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);

        if (h == INVALID_HANDLE_VALUE) {
            continue;
        }

        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (HidD_GetAttributes(h, &attrs) &&
            attrs.VendorID == DS4_VID &&
            (attrs.ProductID == DS4_PID_V2 || attrs.ProductID == DS4_PID_V1)) {
            PHIDP_PREPARSED_DATA preparsed = nullptr;
            HIDP_CAPS caps{};
            if (HidD_GetPreparsedData(h, &preparsed)) {
                if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS &&
                    caps.InputReportByteLength >= DS4_BT_INPUT_REPORT_SIZE) {
                    wchar_t serialBuf[128]{};
                    std::wstring serial;
                    if (HidD_GetSerialNumberString(h, serialBuf, sizeof(serialBuf))) {
                        serial = serialBuf;
                    }

                    BtHidDeviceInfo info{};
                    info.path = path;
                    info.normalizedKey = lower;
                    info.instanceId = instanceId;
                    info.serialLabel = FormatSerialLabel(serial, instanceId);
                    info.vendorId = attrs.VendorID;
                    info.productId = attrs.ProductID;
                    info.inputReportLen = caps.InputReportByteLength;
                    info.outputReportLen = caps.OutputReportByteLength;
                    results.push_back(std::move(info));
                }
                HidD_FreePreparsedData(preparsed);
            }
        }

        CloseHandle(h);
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return results;
}

std::wstring FindHidHideCliPath() {
    const wchar_t* candidates[] = {
        L"C:\\Program Files\\Nefarius Software Solutions\\HidHide\\x64\\HidHideCLI.exe",
        L"C:\\Program Files\\Nefarius Software Solutions\\HidHide\\HidHideCLI.exe",
    };
    for (const wchar_t* c : candidates) {
        if (GetFileAttributesW(c) != INVALID_FILE_ATTRIBUTES) {
            return c;
        }
    }
    return L"";
}

bool RunProcessCapture(const std::wstring& exe, const std::wstring& args, std::string& output, DWORD& exitCode) {
    output.clear();
    exitCode = static_cast<DWORD>(-1);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        return false;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE nulIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nulIn ? nulIn : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;

    std::wstring cmdLine = L"\"" + exe + L"\" " + args;
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(
        exe.c_str(),
        cmdBuf.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(writePipe);
    if (nulIn) {
        CloseHandle(nulIn);
    }

    if (!ok) {
        CloseHandle(readPipe);
        return false;
    }

    char buf[512];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        output.append(buf, bytesRead);
    }
    CloseHandle(readPipe);

    WaitForSingleObject(pi.hProcess, 5000);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

bool RunProcessElevated(const std::wstring& exe, const std::wstring& args) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        return false;
    }

    DWORD exitCode = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 10000);
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
    }
    return exitCode == 0;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return L"";
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        return L"";
    }
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len);
    return out;
}

std::wstring GetSelfExePath() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, _countof(buf));
    return buf;
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD cb = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &cb);
    CloseHandle(token);
    return ok && (elev.TokenIsElevated != 0);
}

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kAutoStartName[] = L"DS4BridgeApp";

std::wstring GetSelfDir() {
    std::wstring exe = GetSelfExePath();
    size_t pos = exe.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? exe.substr(0, pos) : L".";
}

bool HasRunKeyValue(HKEY root) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, kRunKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = 0;
    LSTATUS st = RegQueryValueExW(hKey, kAutoStartName, nullptr, &type, nullptr, &cb);
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS && cb > sizeof(wchar_t);
}

bool HasRunKeyAutoStart() {
    return HasRunKeyValue(HKEY_CURRENT_USER) || HasRunKeyValue(HKEY_LOCAL_MACHINE);
}

bool SetRunKeyValue(HKEY root, bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, kRunKeyPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring val = L"\"" + GetSelfExePath() + L"\"";
        st = RegSetValueExW(
            hKey,
            kAutoStartName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(val.c_str()),
            static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(hKey, kAutoStartName);
        if (st == ERROR_FILE_NOT_FOUND) {
            st = ERROR_SUCCESS;
        }
    }
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

bool SetRunKeyAutoStart(bool enable) {
    return SetRunKeyValue(HKEY_CURRENT_USER, enable);
}

bool HasScheduledTaskAutoStart() {
    std::string out;
    DWORD ec = 1;
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, _countof(sysDir));
    std::wstring schtasks = std::wstring(sysDir) + L"\\schtasks.exe";
    return RunProcessCapture(schtasks, L"/Query /TN DS4BridgeApp", out, ec) && ec == 0;
}

bool IsAutoStartEnabled() {
    return HasRunKeyAutoStart() || HasScheduledTaskAutoStart();
}

void ToggleAutoStart() {
    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, _countof(sysDir));
    std::wstring schtasks = std::wstring(sysDir) + L"\\schtasks.exe";

    if (IsAutoStartEnabled()) {
        SetRunKeyValue(HKEY_CURRENT_USER, false);
        if (HasRunKeyValue(HKEY_LOCAL_MACHINE)) {
            if (!SetRunKeyValue(HKEY_LOCAL_MACHINE, false)) {
                std::wstring regExe = std::wstring(sysDir) + L"\\reg.exe";
                RunProcessElevated(regExe, L"delete \"HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\" /v DS4BridgeApp /f");
            }
        }
        if (HasScheduledTaskAutoStart()) {
            std::string out;
            DWORD ec = 1;
            if (!RunProcessCapture(schtasks, L"/Delete /TN DS4BridgeApp /F", out, ec) || ec != 0) {
                RunProcessElevated(schtasks, L"/Delete /TN DS4BridgeApp /F");
            }
        }
        g_Log.Log(L"Start with Windows disabled.");
    } else {
        if (IsProcessElevated()) {
            SetRunKeyValue(HKEY_CURRENT_USER, false);
            std::wstring args = L"/Create /TN DS4BridgeApp /TR \"\\\"" + GetSelfExePath() + L"\\\"\" /SC ONLOGON /RL HIGHEST /F";
            std::string out;
            DWORD ec = 1;
            if (RunProcessCapture(schtasks, args, out, ec) && ec == 0) {
                g_Log.Log(L"Start with Windows enabled (elevated scheduled task).");
                return;
            }
        }
        if (SetRunKeyAutoStart(true)) {
            g_Log.Log(L"Start with Windows enabled (HKCU Run key).");
        } else {
            g_Log.Log(L"Failed to enable Start with Windows.");
        }
    }
}

bool IsDriverServiceInstalled(const wchar_t* serviceName) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + serviceName;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return true;
        }
        return false;
    }

    SC_HANDLE svc = OpenServiceW(scm, serviceName, SERVICE_QUERY_STATUS);
    bool exists = (svc != nullptr);
    if (svc) {
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return exists;
}

bool IsViGEmBusInstalled() {
    return IsDriverServiceInstalled(L"ViGEmBus");
}

bool IsHidHideInstalled() {
    return IsDriverServiceInstalled(L"HidHide");
}

bool IsUsbipInstalled() {
    return IsDriverServiceInstalled(L"usbip2_ude");
}

std::wstring FindUsbipCliPath() {
    const wchar_t* candidates[] = {
        L"C:\\Program Files\\USBip\\usbip.exe",
        L"C:\\Program Files (x86)\\USBip\\usbip.exe",
    };
    for (const wchar_t* c : candidates) {
        if (GetFileAttributesW(c) != INVALID_FILE_ATTRIBUTES) {
            return c;
        }
    }
    return L"";
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) {
        return "";
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return "";
    }
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len, nullptr, nullptr);
    return out;
}

int ParseUsbipPortForBus(const std::wstring& usbipCli, const std::string& busId, uint16_t portNum) {
    std::string out;
    DWORD ec = 1;
    if (!RunProcessCapture(usbipCli, L"port", out, ec) || ec != 0) {
        return -1;
    }
    std::string needle = ":" + std::to_string(portNum) + "/" + busId;
    size_t matchPos = out.find(needle);
    if (matchPos == std::string::npos) {
        matchPos = out.find("/" + busId);
    }
    if (matchPos == std::string::npos) {
        return -1;
    }
    size_t portPos = out.rfind("Port ", matchPos);
    if (portPos == std::string::npos) {
        return -1;
    }
    int parsed = -1;
    if (sscanf_s(out.c_str() + portPos + 5, "%d", &parsed) == 1 && parsed > 0) {
        return parsed;
    }
    return -1;
}

bool AttachUsbipAudioEndpoint(const std::string& busId, uint16_t tcpPort, int& outUsbipPort) {
    outUsbipPort = -1;
    std::wstring cli = FindUsbipCliPath();
    if (cli.empty() || tcpPort == 0) {
        return false;
    }

    std::wstring busW(busId.begin(), busId.end());
    std::wstring args = L"--tcp-port " + std::to_wstring(tcpPort) +
        L" attach -r 127.0.0.1 -b " + busW + L" -t";

    std::string out;
    DWORD ec = 1;
    if (RunProcessCapture(cli, args, out, ec) && ec == 0) {
        int parsed = -1;
        if (sscanf_s(out.c_str(), "%d", &parsed) == 1 && parsed > 0) {
            outUsbipPort = parsed;
        } else {
            outUsbipPort = ParseUsbipPortForBus(cli, busId, tcpPort);
        }
        return true;
    }

    if (!IsProcessElevated() && !g_UsbipAttachElevDeclined.load()) {
        int choice = MessageBoxW(
            g_Hwnd,
            L"DS4Bridge needs Administrator permission to attach the virtual DualShock 4 USB Audio device "
            L"(USB/IP driver).\n\nClick OK to approve the UAC prompt so Windows Sound settings displays this controller.",
            L"DS4Bridge - Attach Virtual Controller Audio",
            MB_OKCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND);
        if (choice == IDOK && RunProcessElevated(cli, args)) {
            Sleep(250);
            outUsbipPort = ParseUsbipPortForBus(cli, busId, tcpPort);
            return true;
        }
        g_UsbipAttachElevDeclined.store(true);
    }
    return false;
}

void DetachUsbipAudioPort(int usbipPort) {
    if (usbipPort <= 0) {
        return;
    }
    std::wstring cli = FindUsbipCliPath();
    if (cli.empty()) {
        return;
    }
    std::wstring args = L"detach -p " + std::to_wstring(usbipPort);
    std::string out;
    DWORD ec = 1;
    if (!RunProcessCapture(cli, args, out, ec) || ec != 0) {
        if (!IsProcessElevated()) {
            RunProcessElevated(cli, args);
        }
    }
}

void WaitForWindowsInstallerIdle() {
    for (int i = 0; i < 60; ++i) {
        HANDLE hMsiMutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\_MSIExecute");
        if (!hMsiMutex) {
            break;
        }
        CloseHandle(hMsiMutex);
        Sleep(250);
    }
}

bool InstallSingleDriverPackage(
    const std::wstring& friendlyName,
    const std::wstring& localExePath,
    const std::wstring& downloadUrl,
    const std::wstring& silentArgs,
    const std::wstring& wingetId)
{
    std::wstring installerPath;
    bool deleteTemp = false;

    if (GetFileAttributesW(localExePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        installerPath = localExePath;
    } else {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(_countof(tempDir), tempDir);
        size_t slash = localExePath.find_last_of(L"\\/");
        std::wstring fileName = (slash != std::wstring::npos) ? localExePath.substr(slash + 1) : (friendlyName + L".exe");
        installerPath = std::wstring(tempDir) + fileName;

        g_Log.Log(L"Downloading %s installer...", friendlyName.c_str());
        HRESULT hr = URLDownloadToFileW(nullptr, downloadUrl.c_str(), installerPath.c_str(), 0, nullptr);
        if (SUCCEEDED(hr) && GetFileAttributesW(installerPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            deleteTemp = true;
        } else {
            installerPath.clear();
        }
    }

    if (!installerPath.empty()) {
        g_Log.Log(L"Installing %s from %s...", friendlyName.c_str(), installerPath.c_str());
        for (int attempt = 0; attempt < 5; ++attempt) {
            std::string out;
            DWORD ec = 1;
            if (RunProcessCapture(installerPath, silentArgs, out, ec)) {
                if (ec == 0 || ec == 3010) {
                    if (deleteTemp) {
                        DeleteFileW(installerPath.c_str());
                    }
                    g_Log.Log(L"Installed %s (exit=%lu).", friendlyName.c_str(), ec);
                    return true;
                }
                if (ec == 1618) {
                    Sleep(1500);
                    continue;
                }
            }
            break;
        }
        if (deleteTemp) {
            DeleteFileW(installerPath.c_str());
        }
    }

    if (!wingetId.empty()) {
        std::string out;
        DWORD ec = 1;
        wchar_t localAppData[MAX_PATH]{};
        ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\winget.exe", localAppData, _countof(localAppData));
        std::wstring wingetExe = (GetFileAttributesW(localAppData) != INVALID_FILE_ATTRIBUTES) ? localAppData : L"winget.exe";
        std::wstring args = L"install --id " + wingetId + L" -e --silent --accept-source-agreements --accept-package-agreements";
        if (RunProcessCapture(wingetExe, args, out, ec) && (ec == 0 || ec == 3010)) {
            g_Log.Log(L"Installed %s via winget.", friendlyName.c_str());
            return true;
        }
    }

    g_Log.Log(L"Failed to install %s automatically.", friendlyName.c_str());
    return false;
}

static void CleanupRedistInstallers(const std::wstring& redistDir) {
    static const wchar_t* kFiles[] = {
        L"ViGEmBus_1.22.0_x64_x86_arm64.exe",
        L"HidHide_1.5.230_x64.exe",
        L"USBip-0.9.8.1-x64.exe"
    };
    bool removedAny = false;
    for (const wchar_t* name : kFiles) {
        std::wstring p = redistDir + L"\\" + name;
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (DeleteFileW(p.c_str())) {
                removedAny = true;
            }
        }
    }
    if (RemoveDirectoryW(redistDir.c_str())) {
        removedAny = true;
    }
    if (removedAny) {
        g_Log.Log(L"Cleaned up temporary driver installers from %s.", redistDir.c_str());
    }
}

bool EnsureHidHideCloaked(const std::vector<BtHidDeviceInfo>& devices, bool forceRetry = false);

bool EnsureRequiredDriversInteractive(bool waitMsi, bool interactiveDialogs) {
    if (waitMsi) {
        WaitForWindowsInstallerIdle();
    }

    bool hasVigem = IsViGEmBusInstalled();
    bool hasHidHide = IsHidHideInstalled();
    bool hasUsbip = IsUsbipInstalled();

    if (hasVigem && hasHidHide && hasUsbip) {
        if (waitMsi && IsProcessElevated()) {
            CleanupRedistInstallers(GetSelfDir() + L"\\redist");
        }
        if (interactiveDialogs) {
            MessageBoxW(
                g_Hwnd,
                L"All required drivers are already installed:\n\n"
                L"  - ViGEmBus: Installed\n"
                L"  - HidHide: Installed\n"
                L"  - USB/IP Audio Driver (usbip2): Installed",
                L"DS4Bridge - Driver Check",
                MB_OK | MB_ICONINFORMATION);
        }
        return true;
    }

    if (interactiveDialogs) {
        std::wstring msg = L"Required driver status:\n\n";
        msg += hasVigem ? L"  - ViGEmBus: Installed\n" : L"  - ViGEmBus: MISSING (required for virtual DualShock 4)\n";
        msg += hasHidHide ? L"  - HidHide: Installed\n" : L"  - HidHide: MISSING (prevents double-input in games)\n";
        msg += hasUsbip ? L"  - USB/IP Audio (usbip2): Installed\n\n" : L"  - USB/IP Audio (usbip2): MISSING (enables Windows Sound output device)\n\n";
        msg += L"Install the missing driver(s) now? (Administrator approval required)";

        if (MessageBoxW(g_Hwnd, msg.c_str(), L"DS4Bridge - Install Drivers", MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return false;
        }
    }

    if (!IsProcessElevated()) {
        std::wstring args = waitMsi ? L"--install-drivers --wait-msi" : L"--install-drivers";
        if (RunProcessElevated(GetSelfExePath(), args)) {
            g_DeviceChangeSignal.store(true);
            g_HidHideScanRequested.store(true);
            return IsViGEmBusInstalled();
        }
        return false;
    }

    std::wstring redistDir = GetSelfDir() + L"\\redist";
    bool ok = true;
    if (!hasVigem) {
        ok &= InstallSingleDriverPackage(
            L"ViGEmBus",
            redistDir + L"\\ViGEmBus_1.22.0_x64_x86_arm64.exe",
            L"https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe",
            L"/exenoui /qn /norestart",
            L"ViGEm.ViGEmBus");
    }
    if (!hasHidHide) {
        ok &= InstallSingleDriverPackage(
            L"HidHide",
            redistDir + L"\\HidHide_1.5.230_x64.exe",
            L"https://github.com/nefarius/HidHide/releases/download/v1.5.230.0/HidHide_1.5.230_x64.exe",
            L"/exenoui /qn /norestart",
            L"Nefarius.HidHide");
    }
    if (!hasUsbip) {
        ok &= InstallSingleDriverPackage(
            L"USBip-win2",
            redistDir + L"\\USBip-0.9.8.1-x64.exe",
            L"https://github.com/vadimgrn/usbip-win2/releases/download/v.0.9.8.1/USBip-0.9.8.1-x64.exe",
            L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART",
            L"");
    }

    if (IsViGEmBusInstalled() && IsHidHideInstalled() && IsUsbipInstalled()) {
        CleanupRedistInstallers(redistDir);
    }

    if (IsHidHideInstalled()) {
        EnsureHidHideCloaked({}, true);
    }
    g_ForceAppRegRetry.store(true);
    g_HidHideScanRequested.store(true);
    g_DeviceChangeSignal.store(true);

    if (interactiveDialogs) {
        bool nowVigem = IsViGEmBusInstalled();
        bool nowHidHide = IsHidHideInstalled();
        bool nowUsbip = IsUsbipInstalled();
        std::wstring summary = L"Driver installation finished:\n\n";
        summary += nowVigem ? L"  - ViGEmBus: Installed\n" : L"  - ViGEmBus: Failed\n";
        summary += nowHidHide ? L"  - HidHide: Installed\n" : L"  - HidHide: Failed\n";
        summary += nowUsbip ? L"  - USB/IP Audio (usbip2): Installed\n" : L"  - USB/IP Audio (usbip2): Failed\n";
        if (!hasHidHide && nowHidHide) {
            summary += L"\nNote: If games still detect the raw controller, reboot once so HidHide activates cleanly.";
        }
        MessageBoxW(g_Hwnd, summary.c_str(), L"DS4Bridge", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    }

    return IsViGEmBusInstalled();
}

bool EnsureHidHideCloaked(const std::vector<BtHidDeviceInfo>& devices, bool forceRetry) {
    static std::mutex s_hhMu;
    static std::set<std::wstring> s_declinedIds;
    static bool s_selfRegDeclined = false;

    std::lock_guard<std::mutex> lock(s_hhMu);
    if (forceRetry) {
        s_selfRegDeclined = false;
        s_declinedIds.clear();
    }

    std::wstring cli = FindHidHideCliPath();
    if (cli.empty()) {
        return false;
    }

    std::string devListUtf8;
    std::string appListUtf8;
    DWORD ec = 0;
    if (!RunProcessCapture(cli, L"--dev-list", devListUtf8, ec) || ec != 0) {
        return false;
    }
    if (!RunProcessCapture(cli, L"--app-list", appListUtf8, ec) || ec != 0) {
        return false;
    }

    wchar_t selfPathBuf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, selfPathBuf, _countof(selfPathBuf));
    std::wstring selfPath(selfPathBuf);

    std::wstring devListLower = ToLower(Utf8ToWide(devListUtf8));
    std::wstring appListLower = ToLower(Utf8ToWide(appListUtf8));

    bool needAppReg = (!selfPath.empty() && !s_selfRegDeclined &&
        appListLower.find(ToLower(selfPath)) == std::wstring::npos);
    std::vector<std::wstring> needHide;
    for (const auto& d : devices) {
        if (d.instanceId.empty()) {
            continue;
        }
        std::wstring instLower = ToLower(d.instanceId);
        if (s_declinedIds.find(instLower) != s_declinedIds.end()) {
            continue;
        }
        if (devListLower.find(instLower) == std::wstring::npos) {
            needHide.push_back(d.instanceId);
        }
    }

    if (!needAppReg && needHide.empty()) {
        return false;
    }

    auto applyHidHideCmd = [&](const std::wstring& args, const std::wstring& trackId) {
        std::string out;
        DWORD code = 0;
        if (RunProcessCapture(cli, args, out, code) && code == 0) {
            return true;
        }
        // Fallback to elevated run if DS4BridgeApp wasn't launched elevated.
        if (RunProcessElevated(cli, args)) {
            return true;
        }
        if (!trackId.empty()) {
            s_declinedIds.insert(ToLower(trackId));
        }
        return false;
    };

    bool registeredSelf = false;
    if (needAppReg) {
        if (applyHidHideCmd(L"--app-reg \"" + selfPath + L"\"", L"")) {
            g_Log.Log(L"HidHide: registered %s in whitelist.", selfPath.c_str());
            registeredSelf = true;
        } else {
            s_selfRegDeclined = true;
            g_Log.Log(L"HidHide: failed or skipped whitelisting %s (admin rights required).", selfPath.c_str());
        }
    }

    bool hidAny = false;
    for (const auto& instId : needHide) {
        if (applyHidHideCmd(L"--dev-hide \"" + instId + L"\"", instId)) {
            g_Log.Log(L"HidHide: auto-cloaked new Bluetooth DS4 %s", instId.c_str());
            hidAny = true;
        } else {
            g_Log.Log(L"HidHide: failed or skipped auto-cloaking %s (admin rights required).", instId.c_str());
        }
    }

    if (hidAny) {
        std::string cloakOut;
        if (RunProcessCapture(cli, L"--cloak-state", cloakOut, ec) &&
            cloakOut.find("--cloak-off") != std::string::npos) {
            applyHidHideCmd(L"--cloak-on", L"");
        }
    }

    return registeredSelf;
}

bool WriteBtReport(HANDLE hHid, USHORT outCapLen, const uint8_t* reportData, size_t reportLen) {
    if (!reportData || reportLen == 0) {
        return false;
    }

    DWORD writeLen = (outCapLen > reportLen) ? outCapLen : static_cast<DWORD>(reportLen);
    std::vector<uint8_t> buf(writeLen, 0);
    memcpy(buf.data(), reportData, reportLen);

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) {
        return false;
    }

    DWORD written = 0;
    BOOL ok = WriteFile(hHid, buf.data(), writeLen, &written, &ov);
    DWORD lastErr = ok ? 0 : GetLastError();
    if (!ok && lastErr == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(ov.hEvent, 1000);
        if (wait == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(hHid, &ov, &written, FALSE);
            lastErr = ok ? 0 : GetLastError();
        } else {
            CancelIoEx(hHid, &ov);
            ok = FALSE;
            lastErr = WAIT_TIMEOUT;
        }
    }
    CloseHandle(ov.hEvent);

    if (ok) {
        return true;
    }

    if (HidD_SetOutputReport(hHid, buf.data(), static_cast<ULONG>(reportLen))) {
        return true;
    }

    g_Log.Log(L"BT WriteBtReport(id=0x%02X, len=%zu, cap=%u) failed (err=%lu).",
        reportData[0], reportLen, static_cast<unsigned>(outCapLen), lastErr);
    return false;
}

bool WriteBtOutput(HANDLE hHid, USHORT outCapLen, const uint8_t* btOut78) {
    return WriteBtReport(hHid, outCapLen, btOut78, DS4_BT_OUTPUT_REPORT_SIZE);
}

class ControllerSession {
public:
    ControllerSession(PVIGEM_CLIENT vigem, BtHidDeviceInfo info)
        : vigem_(vigem), info_(std::move(info)) {
        memset(lastUsbOut_, 0, sizeof(lastUsbOut_));
        lastUsbOut_[0] = DS4_USB_OUTPUT_REPORT_ID;
        lastUsbOut_[1] = 0x07;
        lastUsbOut_[2] = 0x04;
        lastUsbOut_[8] = 0x40;
    }

    ~ControllerSession() {
        Stop();
    }

    const std::wstring& Key() const { return info_.normalizedKey; }
    const std::wstring& SerialLabel() const { return info_.serialLabel; }
    USHORT ProductId() const { return info_.productId; }
    bool IsAlive() const { return alive_.load(); }

    std::wstring DisplayName(size_t oneBasedIndex) const {
        const wchar_t* ver = (info_.productId == DS4_PID_V1) ? L"DS4 v1" : L"DS4 v2";
        int pct = batteryPct_.load();
        bool chg = charging_.load();
        wchar_t buf[160];
        if (pct >= 0) {
            swprintf_s(buf, L"#%zu: %s (%s) - %d%%%s",
                oneBasedIndex, ver, info_.serialLabel.c_str(), pct, chg ? L" Charging" : L"");
        } else {
            swprintf_s(buf, L"#%zu: %s (%s)", oneBasedIndex, ver, info_.serialLabel.c_str());
        }
        return buf;
    }

    int BatteryPercent() const { return batteryPct_.load(); }
    bool IsCharging() const { return charging_.load(); }
    int JitterHundredthsMs() const { return jitterHundredthsMs_.load(); }
    bool IsJackPlugged() const { return jackPlugged_.load(); }
    AudioRouteMode GetAudioRouteMode() const { return static_cast<AudioRouteMode>(audioRouteMode_.load()); }
    void SetAudioRouteMode(AudioRouteMode mode) { audioRouteMode_.store(static_cast<int>(mode)); }
    AudioEqMode GetAudioEqMode() const { return static_cast<AudioEqMode>(audioEqMode_.load()); }
    void SetAudioEqMode(AudioEqMode eq) { audioEqMode_.store(static_cast<int>(eq)); }

    Ds4DebugSnapshot GetDebugSnapshot() {
        Ds4DebugSnapshot snap{};
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            memcpy(snap.usbReport, lastUsbIn_, sizeof(snap.usbReport));
            memcpy(snap.lastOutput, lastUsbOut_, sizeof(snap.lastOutput));
            snap.packetCount = packetCount_;
            snap.valid = hasUsbIn_;
        }
        snap.batteryPct = batteryPct_.load();
        snap.charging = charging_.load();
        snap.jackPlugged = jackPlugged_.load();
        snap.jitterHundredthsMs = jitterHundredthsMs_.load();
        snap.audioArmed = audioArmed_.load();
        return snap;
    }

    bool Start() {
        hHid_ = CreateFileW(
            info_.path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr);

        if (hHid_ == INVALID_HANDLE_VALUE) {
            g_Log.Log(L"Failed to open BT DS4 (%lu): %s", GetLastError(), info_.path.c_str());
            return false;
        }

        UnlockBtExtendedMode();

        target_ = vigem_target_ds4_alloc();
        if (!target_) {
            g_Log.Log(L"vigem_target_ds4_alloc failed.");
            CloseHandle(hHid_);
            hHid_ = INVALID_HANDLE_VALUE;
            return false;
        }

        vigem_target_set_vid(target_, info_.vendorId);
        vigem_target_set_pid(target_, info_.productId);

        VIGEM_ERROR verr = vigem_target_add(vigem_, target_);
        if (!VIGEM_SUCCESS(verr)) {
            g_Log.Log(L"vigem_target_add failed (0x%08X).", static_cast<unsigned>(verr));
            vigem_target_free(target_);
            target_ = nullptr;
            CloseHandle(hHid_);
            hHid_ = INVALID_HANDLE_VALUE;
            return false;
        }

        alive_.store(true);
        stopRequested_.store(false);

        inputThread_ = std::thread(&ControllerSession::InputLoop, this);
        outputThread_ = std::thread(&ControllerSession::OutputLoop, this);

        if (IsUsbipInstalled()) {
            if (!g_AudioServer.IsRunning()) {
                g_AudioServer.Start();
            }
            if (g_AudioServer.IsRunning()) {
                std::string prod = "DS4Bridge DS4 (" + WideToUtf8(info_.serialLabel) + ")";
                std::string ser = "DS4B-" + WideToUtf8(info_.serialLabel);
                audioEp_ = g_AudioServer.AddEndpoint(prod, ser);
                audioThread_ = std::thread(&ControllerSession::AudioStreamLoop, this);
            }
        }

        g_Log.Log(L"Attached virtual DS4 (VID=0x%04X PID=0x%04X ID=%s) for %s",
            info_.vendorId, info_.productId, info_.serialLabel.c_str(), info_.path.c_str());
        return true;
    }

    void Stop() {
        stopRequested_.store(true);
        alive_.store(false);

        if (hHid_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(hHid_, nullptr);
        }

        if (target_) {
            vigem_target_remove(vigem_, target_);
        }

        if (inputThread_.joinable()) {
            inputThread_.join();
        }
        if (outputThread_.joinable()) {
            outputThread_.join();
        }
        if (audioThread_.joinable()) {
            audioThread_.join();
        }

        int portToDetach = usbipPort_.exchange(-1);
        if (audioEp_) {
            g_AudioServer.RemoveEndpoint(audioEp_);
            audioEp_.reset();
        }
        if (portToDetach > 0) {
            DetachUsbipAudioPort(portToDetach);
        }

        if (target_) {
            vigem_target_free(target_);
            target_ = nullptr;
        }

        if (hHid_ != INVALID_HANDLE_VALUE) {
            CloseHandle(hHid_);
            hHid_ = INVALID_HANDLE_VALUE;
        }
    }

    void Ping() {
        if (!alive_.load() || hHid_ == INVALID_HANDLE_VALUE) {
            return;
        }

        bool expected = false;
        if (!pinging_.compare_exchange_strong(expected, true)) {
            return;
        }

        uint8_t btCtrl[DS4_BT_OUTPUT_REPORT_SIZE]{};
        auto sbcEnc = std::make_unique<SbcMiniEncoder>();
        SbcMiniInit(sbcEnc.get());

        // Pre-encode the entire chime sequence before streaming so audio pacing has zero CPU jitter:
        // 3 silent pre-roll (48 ms) + 5 pulses (12 tone = 192 ms, 9 silence = 144 ms) + 2 silent tail (32 ms)
        constexpr int kPreRollPkts = 3;
        constexpr int kTonePkts = 12;
        constexpr int kGapPkts = 9;
        constexpr int kTailPkts = 2;
        constexpr int kPulseStride = kTonePkts + kGapPkts;
        constexpr int kTotalPkts = kPreRollPkts + (5 * kTonePkts) + (4 * kGapPkts) + kTailPkts;

        const size_t reportBytes = (info_.outputReportLen > DS4_BT_AUDIO_STREAM_REPORT_SIZE)
            ? info_.outputReportLen
            : DS4_BT_AUDIO_STREAM_REPORT_SIZE;
        std::vector<std::vector<uint8_t>> audioPackets(
            kTotalPkts, std::vector<uint8_t>(reportBytes, 0));

        uint8_t sbcFrames[DS4_BT_AUDIO_FRAMES_PER_REPORT * DS4_BT_AUDIO_SBC_FRAME_SIZE]{};
        int16_t pcm[SBC_MINI_SAMPLES_PER_FRAME]{};
        uint16_t audioFrameCounter = 0;
        constexpr double kTwoPi = 6.28318530717958647692;

        for (int pkt = 0; pkt < kTotalPkts; ++pkt) {
            bool isTone = false;
            int pulseIdx = 0;
            int localPkt = 0;
            if (pkt >= kPreRollPkts && pkt < kTotalPkts - kTailPkts) {
                int rel = pkt - kPreRollPkts;
                pulseIdx = rel / kPulseStride;
                localPkt = rel % kPulseStride;
                isTone = (pulseIdx < 5 && localPkt < kTonePkts);
            }

            const double baseFreq = (pulseIdx % 2 == 0) ? 880.0 : 1174.66;
            const int totalToneSamples = kTonePkts * DS4_BT_AUDIO_FRAMES_PER_REPORT * SBC_MINI_SAMPLES_PER_FRAME;
            int samplePos = localPkt * DS4_BT_AUDIO_FRAMES_PER_REPORT * SBC_MINI_SAMPLES_PER_FRAME;

            for (int f = 0; f < DS4_BT_AUDIO_FRAMES_PER_REPORT; ++f) {
                if (isTone) {
                    for (int s = 0; s < SBC_MINI_SAMPLES_PER_FRAME; ++s, ++samplePos) {
                        double normPos = static_cast<double>(samplePos) / static_cast<double>(totalToneSamples);
                        double env = 1.0;
                        if (normPos < 0.08) {
                            env = normPos / 0.08;
                        } else if (normPos > 0.45) {
                            env = (1.0 - normPos) / 0.55;
                            env *= env;
                        }
                        double t = static_cast<double>(samplePos) / static_cast<double>(SBC_MINI_SAMPLE_RATE);
                        double wave = 0.72 * std::sin(kTwoPi * baseFreq * t)
                                    + 0.28 * std::sin(kTwoPi * (baseFreq * 2.0) * t);
                        pcm[s] = static_cast<int16_t>(16000.0 * env * wave);
                    }
                } else {
                    memset(pcm, 0, sizeof(pcm));
                }

                SbcMiniEncodeMonoFrame(
                    sbcEnc.get(),
                    pcm,
                    sbcFrames + (f * DS4_BT_AUDIO_SBC_FRAME_SIZE),
                    DS4_BT_AUDIO_SBC_FRAME_SIZE);
            }

            Ds4BuildBtAudioStream0x17(
                audioPackets[pkt].data(),
                DS4_BT_AUDIO_STREAM_REPORT_SIZE,
                audioFrameCounter,
                sbcFrames,
                sizeof(sbcFrames),
                DS4_FALSE,
                0x04);
            audioFrameCounter = static_cast<uint16_t>(audioFrameCounter + DS4_BT_AUDIO_FRAMES_PER_REPORT);
        }

        // Request 1 ms Windows timer resolution during Ping playback.
        struct TimerPeriodGuard {
            bool active = false;
            TimerPeriodGuard() { active = (timeBeginPeriod(1) == TIMERR_NOERROR); }
            ~TimerPeriodGuard() { if (active) timeEndPeriod(1); }
        } timerGuard;

        // Arm the DS4 speaker DAC ONCE before starting the continuous 16 ms stream.
        if (Ds4BuildBtAudioControl0x11(
                btCtrl, sizeof(btCtrl), 0x00, 0x00, 0x00, 0x00, 0x00,
                0x00, 0x45, DS4_TRUE, DS4_TRUE, 0x04)) {
            std::lock_guard<std::mutex> lock(writeMu_);
            if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
            }
        }

        // Double-buffered OVERLAPPED I/O for smooth 16.0 ms audio writes without blocking on BT ACK.
        OVERLAPPED ovSlots[2]{};
        HANDLE evSlots[2]{
            CreateEventW(nullptr, TRUE, FALSE, nullptr),
            CreateEventW(nullptr, TRUE, FALSE, nullptr)
        };
        bool pendingSlots[2]{ false, false };

        auto waitSlot = [&](int slot) {
            if (!pendingSlots[slot]) {
                return;
            }
            if (WaitForSingleObject(evSlots[slot], 200) != WAIT_OBJECT_0) {
                CancelIoEx(hHid_, &ovSlots[slot]);
            } else {
                DWORD dummy = 0;
                GetOverlappedResult(hHid_, &ovSlots[slot], &dummy, FALSE);
            }
            pendingSlots[slot] = false;
        };

        LARGE_INTEGER qpcFreq{};
        QueryPerformanceFrequency(&qpcFreq);
        LARGE_INTEGER startTick{};
        QueryPerformanceCounter(&startTick);

        for (int pkt = 0; pkt < kTotalPkts && alive_.load() && !stopRequested_.load() && !g_Quit.load(); ++pkt) {
            // Update flash + rumble cleanly at pulse edges without re-latching DAC volume registers.
            if (pkt >= kPreRollPkts && pkt < kTotalPkts - kTailPkts) {
                int rel = pkt - kPreRollPkts;
                int pulseIdx = rel / kPulseStride;
                int localPkt = rel % kPulseStride;
                if (pulseIdx < 5 && localPkt == 0) {
                    if (Ds4BuildBtAudioControl0x11(
                            btCtrl, sizeof(btCtrl), 0xC8, 0xC8, 0xFF, 0xFF, 0xFF,
                            0x00, 0x45, DS4_TRUE, DS4_FALSE, 0x04)) {
                        std::lock_guard<std::mutex> lock(writeMu_);
                        if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                            WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
                        }
                    }
                } else if (pulseIdx < 5 && localPkt == kTonePkts) {
                    if (Ds4BuildBtAudioControl0x11(
                            btCtrl, sizeof(btCtrl), 0x00, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x45, DS4_TRUE, DS4_FALSE, 0x04)) {
                        std::lock_guard<std::mutex> lock(writeMu_);
                        if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                            WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
                        }
                    }
                }
            }

            const int slot = pkt & 1;
            waitSlot(slot);

            {
                std::lock_guard<std::mutex> lock(writeMu_);
                if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE && evSlots[slot]) {
                    ResetEvent(evSlots[slot]);
                    memset(&ovSlots[slot], 0, sizeof(ovSlots[slot]));
                    ovSlots[slot].hEvent = evSlots[slot];
                    DWORD written = 0;
                    BOOL ok = WriteFile(
                        hHid_,
                        audioPackets[pkt].data(),
                        static_cast<DWORD>(reportBytes),
                        &written,
                        &ovSlots[slot]);
                    if (!ok && GetLastError() == ERROR_IO_PENDING) {
                        pendingSlots[slot] = true;
                    }
                }
            }

            if (qpcFreq.QuadPart > 0) {
                const double targetSec = static_cast<double>(pkt + 1) * 0.016;
                const LONGLONG targetTick = startTick.QuadPart +
                    static_cast<LONGLONG>(targetSec * static_cast<double>(qpcFreq.QuadPart));
                LARGE_INTEGER nowTick{};
                QueryPerformanceCounter(&nowTick);
                double remainMs = static_cast<double>(targetTick - nowTick.QuadPart) * 1000.0 /
                    static_cast<double>(qpcFreq.QuadPart);
                if (remainMs >= 2.0) {
                    Sleep(static_cast<DWORD>(remainMs - 1.0));
                }
                while (alive_.load() && !stopRequested_.load() && !g_Quit.load()) {
                    QueryPerformanceCounter(&nowTick);
                    if (nowTick.QuadPart >= targetTick) {
                        break;
                    }
                    Sleep(0);
                }
            } else {
                Sleep(16);
            }
        }

        waitSlot(0);
        waitSlot(1);
        if (evSlots[0]) CloseHandle(evSlots[0]);
        if (evSlots[1]) CloseHandle(evSlots[1]);

        if (alive_.load() && !stopRequested_.load() && hHid_ != INVALID_HANDLE_VALUE) {
            uint8_t restoreUsb[DS4_USB_OUTPUT_REPORT_SIZE]{};
            {
                std::lock_guard<std::mutex> lock(stateMu_);
                memcpy(restoreUsb, lastUsbOut_, sizeof(restoreUsb));
            }
            if (Ds4BuildBtAudioControl0x11(
                    btCtrl, sizeof(btCtrl),
                    0x00, 0x00,
                    restoreUsb[6], restoreUsb[7], restoreUsb[8],
                    0x00, 0x00, DS4_FALSE, DS4_TRUE, 0x04)) {
                std::lock_guard<std::mutex> lock(writeMu_);
                if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                    WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
                }
            }

            restoreUsb[0] = DS4_USB_OUTPUT_REPORT_ID;
            restoreUsb[1] |= 0x07;
            restoreUsb[4] = 0x00;
            restoreUsb[5] = 0x00;

            if (Ds4TranslateUsbOutput0x05ToBt0x11(restoreUsb, sizeof(restoreUsb), btCtrl, sizeof(btCtrl), 0x04)) {
                std::lock_guard<std::mutex> lock(writeMu_);
                if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                    WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
                }
            }
        }

        pinging_.store(false);
    }

private:
    void UnlockBtExtendedMode() {
        uint8_t calib[DS4_BT_CALIB_REPORT_SIZE]{};
        for (int i = 0; i < 3; ++i) {
            memset(calib, 0, sizeof(calib));
            calib[0] = DS4_BT_CALIB_REPORT_ID;
            if (HidD_GetFeature(hHid_, calib, sizeof(calib))) {
                break;
            }
            Sleep(25);
        }

        uint8_t btInit[DS4_BT_OUTPUT_REPORT_SIZE]{};
        Ds4BuildInitialBtOutput0x11(btInit, sizeof(btInit), 0x00, 0x00, 0x40);
        std::lock_guard<std::mutex> lock(writeMu_);
        WriteBtOutput(hHid_, info_.outputReportLen, btInit);
    }

    void InputLoop() {
        const DWORD readBufLen = info_.inputReportLen > DS4_BT_INPUT_REPORT_SIZE
            ? info_.inputReportLen
            : DS4_BT_INPUT_REPORT_SIZE;
        std::vector<uint8_t> readBuf(readBufLen, 0);
        uint8_t usbReport[DS4_USB_INPUT_REPORT_SIZE]{};
        int crcFailures = 0;

        LARGE_INTEGER qpcFreq{};
        QueryPerformanceFrequency(&qpcFreq);
        const double ticksToMs = (qpcFreq.QuadPart > 0)
            ? (1000.0 / static_cast<double>(qpcFreq.QuadPart))
            : 0.0;
        LONGLONG prevTick = 0;
        LONGLONG windowStartTick = 0;
        double avgIntervalMs = 0.0;
        bool hasAvgInterval = false;
        double sumDevMs = 0.0;
        int sampleCount = 0;

        HANDLE readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        while (!g_Quit.load() && !stopRequested_.load() && alive_.load()) {
            OVERLAPPED ov{};
            ov.hEvent = readEvent;
            ResetEvent(readEvent);

            DWORD bytesRead = 0;
            BOOL ok = ReadFile(hHid_, readBuf.data(), readBufLen, &bytesRead, &ov);
            if (!ok) {
                DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING) {
                    while (!g_Quit.load() && !stopRequested_.load() && alive_.load()) {
                        DWORD wait = WaitForSingleObject(readEvent, 200);
                        if (wait == WAIT_OBJECT_0) {
                            ok = GetOverlappedResult(hHid_, &ov, &bytesRead, FALSE);
                            break;
                        }
                        if (wait != WAIT_TIMEOUT) {
                            ok = FALSE;
                            break;
                        }
                    }
                    if (g_Quit.load() || stopRequested_.load()) {
                        CancelIoEx(hHid_, &ov);
                        break;
                    }
                } else {
                    g_Log.Log(L"BT ReadFile error (%lu) on %s", err, info_.path.c_str());
                    break;
                }
            }

            if (!ok || bytesRead == 0) {
                break;
            }

            if (Ds4TranslateBtInputToUsb(readBuf.data(), bytesRead, usbReport, sizeof(usbReport), DS4_TRUE)) {
                crcFailures = 0;
                if (ticksToMs > 0.0) {
                    LARGE_INTEGER nowTick{};
                    QueryPerformanceCounter(&nowTick);
                    if (prevTick != 0) {
                        const double dtMs = static_cast<double>(nowTick.QuadPart - prevTick) * ticksToMs;
                        if (dtMs > 0.0 && dtMs <= 500.0) {
                            if (!hasAvgInterval) {
                                avgIntervalMs = dtMs;
                                hasAvgInterval = true;
                                windowStartTick = nowTick.QuadPart;
                            } else {
                                avgIntervalMs += (dtMs - avgIntervalMs) * 0.02;
                                sumDevMs += std::fabs(dtMs - avgIntervalMs);
                                ++sampleCount;

                                const double windowMs =
                                    static_cast<double>(nowTick.QuadPart - windowStartTick) * ticksToMs;
                                if ((sampleCount >= 20 && jitterHundredthsMs_.load() < 0) || windowMs >= 500.0) {
                                    const double meanDevMs = sumDevMs / static_cast<double>(sampleCount);
                                    int hundredths = static_cast<int>(meanDevMs * 100.0 + 0.5);
                                    if (hundredths < 0) {
                                        hundredths = 0;
                                    }
                                    jitterHundredthsMs_.store(hundredths);
                                    windowStartTick = nowTick.QuadPart;
                                    sumDevMs = 0.0;
                                    sampleCount = 0;
                                }
                            }
                        } else if (dtMs > 500.0) {
                            hasAvgInterval = false;
                            sumDevMs = 0.0;
                            sampleCount = 0;
                            windowStartTick = nowTick.QuadPart;
                        }
                    }
                    prevTick = nowTick.QuadPart;
                }
                if (readBuf[0] == DS4_BT_INPUT_REPORT_ID || bytesRead >= DS4_USB_INPUT_REPORT_SIZE) {
                    uint8_t powerByte = usbReport[30];
                    bool isCharging = (powerByte & 0x10) != 0;
                    bool isJack = (powerByte & 0x20) != 0;
                    int maxVal = isCharging ? 11 : 8;
                    int pct = ((powerByte & 0x0F) * 100) / maxVal;
                    if (pct > 100) {
                        pct = 100;
                    }
                    batteryPct_.store(pct);
                    charging_.store(isCharging);
                    bool prevJack = jackPlugged_.exchange(isJack);
                    if (prevJack != isJack) {
                        g_Log.Log(L"Controller %s 3.5mm jack %s.",
                            info_.serialLabel.c_str(), isJack ? L"plugged in" : L"unplugged");
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(stateMu_);
                    memcpy(lastUsbIn_, usbReport, sizeof(lastUsbIn_));
                    ++packetCount_;
                    hasUsbIn_ = true;
                }

                DS4_REPORT_EX reportEx{};
                memcpy(reportEx.ReportBuffer, usbReport + 1, sizeof(reportEx.ReportBuffer));
                vigem_target_ds4_update_ex(vigem_, target_, reportEx);
            } else if (readBuf[0] == DS4_BT_INPUT_REPORT_ID) {
                ++crcFailures;
                if (crcFailures == 1 || (crcFailures % 100) == 0) {
                    g_Log.Log(L"Warning: CRC mismatch on BT 0x11 report (count=%d).", crcFailures);
                }
            }
        }

        if (readEvent) {
            CloseHandle(readEvent);
        }
        jitterHundredthsMs_.store(-1);
        alive_.store(false);
        g_DeviceChangeSignal.store(true);
    }

    void OutputLoop() {
        DS4_OUTPUT_BUFFER outBuf{};
        uint8_t btOut[DS4_BT_OUTPUT_REPORT_SIZE]{};

        while (!g_Quit.load() && !stopRequested_.load() && alive_.load()) {
            VIGEM_ERROR r = vigem_target_ds4_await_output_report_timeout(vigem_, target_, 200, &outBuf);
            if (r == VIGEM_ERROR_TIMED_OUT) {
                continue;
            }
            if (!VIGEM_SUCCESS(r)) {
                break;
            }

            {
                std::lock_guard<std::mutex> lock(stateMu_);
                memcpy(lastUsbOut_, outBuf.Buffer, sizeof(lastUsbOut_));
            }

            if (pinging_.load()) {
                continue;
            }

            if (audioArmed_.load()) {
                uint8_t btAudioCtrl[DS4_BT_OUTPUT_REPORT_SIZE]{};
                if (Ds4BuildBtAudioControl0x11(
                        btAudioCtrl, sizeof(btAudioCtrl),
                        outBuf.Buffer[4], outBuf.Buffer[5],
                        outBuf.Buffer[6], outBuf.Buffer[7], outBuf.Buffer[8],
                        0x00, 0x00, DS4_TRUE, DS4_FALSE, 0x04)) {
                    std::lock_guard<std::mutex> lock(writeMu_);
                    if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                        WriteBtOutput(hHid_, info_.outputReportLen, btAudioCtrl);
                    }
                }
                continue;
            }

            if (Ds4TranslateUsbOutput0x05ToBt0x11(
                    outBuf.Buffer, sizeof(outBuf.Buffer), btOut, sizeof(btOut), 0x04)) {
                std::lock_guard<std::mutex> lock(writeMu_);
                if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                    WriteBtOutput(hHid_, info_.outputReportLen, btOut);
                }
            }
        }
    }

    void AudioStreamLoop() {
        auto ep = audioEp_;
        if (!ep) {
            return;
        }

        int portNum = -1;
        if (AttachUsbipAudioEndpoint(ep->BusId(), g_AudioServer.Port(), portNum)) {
            usbipPort_.store(portNum);
            g_Log.Log(L"Attached virtual USB audio device (%S, usbip port %d) for %s.",
                ep->BusId().c_str(), portNum, info_.serialLabel.c_str());
        } else {
            g_Log.Log(L"Failed to attach virtual USB audio device for %s.", info_.serialLabel.c_str());
            return;
        }

        constexpr size_t kChunkInSamples = AUDIO_DSP_IN_CHUNK_SAMPLES;   // 768 samples (16 ms @ 48 kHz)
        constexpr size_t kChunkSamples = DS4_BT_AUDIO_FRAMES_PER_REPORT * SBC_MINI_SAMPLES_PER_FRAME; // 512 samples (16 ms @ 32 kHz)
        auto dsp = std::make_unique<AudioDspState>();
        AudioDspInit(dsp.get());
        auto sbcEnc = std::make_unique<SbcMiniEncoder>();
        SbcMiniInit(sbcEnc.get());

        int16_t inL48[kChunkInSamples]{};
        int16_t inR48[kChunkInSamples]{};
        int16_t left[kChunkSamples]{};
        int16_t right[kChunkSamples]{};
        int16_t mono[SBC_MINI_SAMPLES_PER_FRAME]{};
        uint8_t sbcFrames[DS4_BT_AUDIO_FRAMES_PER_REPORT * DS4_BT_AUDIO_SBC_FRAME_SIZE]{};

        const size_t reportBytes = (info_.outputReportLen > DS4_BT_AUDIO_STREAM_REPORT_SIZE)
            ? info_.outputReportLen
            : DS4_BT_AUDIO_STREAM_REPORT_SIZE;
        std::vector<uint8_t> streamBufs[2]{
            std::vector<uint8_t>(reportBytes, 0),
            std::vector<uint8_t>(reportBytes, 0)
        };
        OVERLAPPED ovSlots[2]{};
        HANDLE evSlots[2]{
            CreateEventW(nullptr, TRUE, FALSE, nullptr),
            CreateEventW(nullptr, TRUE, FALSE, nullptr)
        };
        bool pendingSlots[2]{ false, false };

        auto waitSlot = [&](int slot) {
            if (!pendingSlots[slot]) {
                return;
            }
            if (WaitForSingleObject(evSlots[slot], 200) != WAIT_OBJECT_0) {
                CancelIoEx(hHid_, &ovSlots[slot]);
            } else {
                DWORD dummy = 0;
                GetOverlappedResult(hHid_, &ovSlots[slot], &dummy, FALSE);
            }
            pendingSlots[slot] = false;
        };

        auto sendControlState = [&](bool enable, bool headsetTarget, uint8_t dacVol) {
            uint8_t usbCopy[DS4_USB_OUTPUT_REPORT_SIZE]{};
            {
                std::lock_guard<std::mutex> lock(stateMu_);
                memcpy(usbCopy, lastUsbOut_, sizeof(usbCopy));
            }
            uint8_t btCtrl[DS4_BT_OUTPUT_REPORT_SIZE]{};
            uint8_t clampedVol = (dacVol > DS4_BT_AUDIO_VOLUME_MAX) ? DS4_BT_AUDIO_VOLUME_MAX : dacVol;
            uint8_t hpVol = (enable && headsetTarget) ? clampedVol : 0x00;
            uint8_t spkVol = (enable && !headsetTarget) ? clampedVol : 0x00;
            if (Ds4BuildBtAudioControl0x11(
                    btCtrl, sizeof(btCtrl),
                    usbCopy[4], usbCopy[5],
                    usbCopy[6], usbCopy[7], usbCopy[8],
                    hpVol, spkVol,
                    enable ? DS4_TRUE : DS4_FALSE, DS4_TRUE, 0x04)) {
                std::lock_guard<std::mutex> lock(writeMu_);
                if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE) {
                    WriteBtOutput(hHid_, info_.outputReportLen, btCtrl);
                }
            }
            audioArmed_.store(enable);
        };

        LARGE_INTEGER qpcFreq{};
        QueryPerformanceFrequency(&qpcFreq);
        LONGLONG nextDeadlineTick = 0;
        bool timerActive = false;
        auto setTimer1ms = [&](bool on) {
            if (on && !timerActive) {
                timerActive = (timeBeginPeriod(1) == TIMERR_NOERROR);
            } else if (!on && timerActive) {
                timeEndPeriod(1);
                timerActive = false;
            }
        };

        bool armed = false;
        bool armedHeadset = false;
        uint8_t armedDacVol = 0x4F;
        AudioEqMode lastEqMode = GetAudioEqMode();
        uint16_t frameCounter = 0;
        int silentPkts = 0;
        int underrunLoops = 0;
        int slotIdx = 0;

        auto sendPacket = [&](bool headsetTarget, bool encodeSilence) {
            for (int f = 0; f < DS4_BT_AUDIO_FRAMES_PER_REPORT; ++f) {
                if (encodeSilence) {
                    memset(mono, 0, sizeof(mono));
                    SbcMiniEncodeMonoFrame(
                        sbcEnc.get(), mono,
                        sbcFrames + (f * DS4_BT_AUDIO_SBC_FRAME_SIZE),
                        DS4_BT_AUDIO_SBC_FRAME_SIZE);
                } else if (headsetTarget) {
                    SbcMiniEncodeFrame(
                        sbcEnc.get(),
                        left + (f * SBC_MINI_SAMPLES_PER_FRAME),
                        right + (f * SBC_MINI_SAMPLES_PER_FRAME),
                        sbcFrames + (f * DS4_BT_AUDIO_SBC_FRAME_SIZE),
                        DS4_BT_AUDIO_SBC_FRAME_SIZE);
                } else {
                    const int16_t* l = left + (f * SBC_MINI_SAMPLES_PER_FRAME);
                    const int16_t* r = right + (f * SBC_MINI_SAMPLES_PER_FRAME);
                    for (size_t s = 0; s < SBC_MINI_SAMPLES_PER_FRAME; ++s) {
                        mono[s] = static_cast<int16_t>((static_cast<int32_t>(l[s]) + static_cast<int32_t>(r[s])) / 2);
                    }
                    SbcMiniEncodeMonoFrame(
                        sbcEnc.get(), mono,
                        sbcFrames + (f * DS4_BT_AUDIO_SBC_FRAME_SIZE),
                        DS4_BT_AUDIO_SBC_FRAME_SIZE);
                }
            }

            waitSlot(slotIdx);
            memset(streamBufs[slotIdx].data(), 0, streamBufs[slotIdx].size());
            Ds4BuildBtAudioStream0x17(
                streamBufs[slotIdx].data(), DS4_BT_AUDIO_STREAM_REPORT_SIZE,
                frameCounter, sbcFrames, sizeof(sbcFrames),
                headsetTarget ? DS4_TRUE : DS4_FALSE, 0x04);
            frameCounter = static_cast<uint16_t>(frameCounter + DS4_BT_AUDIO_FRAMES_PER_REPORT);

            std::lock_guard<std::mutex> lock(writeMu_);
            if (alive_.load() && hHid_ != INVALID_HANDLE_VALUE && evSlots[slotIdx]) {
                ResetEvent(evSlots[slotIdx]);
                memset(&ovSlots[slotIdx], 0, sizeof(ovSlots[slotIdx]));
                ovSlots[slotIdx].hEvent = evSlots[slotIdx];
                DWORD written = 0;
                BOOL ok = WriteFile(
                    hHid_,
                    streamBufs[slotIdx].data(),
                    static_cast<DWORD>(reportBytes),
                    &written,
                    &ovSlots[slotIdx]);
                if (!ok && GetLastError() == ERROR_IO_PENDING) {
                    pendingSlots[slotIdx] = true;
                }
            }
            slotIdx ^= 1;
        };

        auto disarmNow = [&]() {
            if (!armed) {
                return;
            }
            waitSlot(0);
            waitSlot(1);
            sendControlState(false, armedHeadset, 0x00);
            armed = false;
            nextDeadlineTick = 0;
            setTimer1ms(false);
        };

        while (!g_Quit.load() && !stopRequested_.load() && alive_.load()) {
            if (pinging_.load()) {
                armed = false;
                audioArmed_.store(false);
                nextDeadlineTick = 0;
                setTimer1ms(false);
                Sleep(25);
                continue;
            }

            AudioRouteMode mode = static_cast<AudioRouteMode>(audioRouteMode_.load());
            if (mode == AudioRouteMode::Off) {
                disarmNow();
                bool dummyActive = false;
                ep->ReadPlaybackStereo(inL48, inR48, kChunkInSamples, dummyActive);
                Sleep(25);
                continue;
            }

            if (!ep->IsPlaybackActive()) {
                silentPkts = 0;
                underrunLoops = 0;
                if (armed) {
                    sendPacket(armedHeadset, true);
                    disarmNow();
                }
                Sleep(20);
                continue;
            }

            uint32_t activeRate = ep->GetSampleRate();
            size_t needInSamples = (activeRate == UAC1_SAMPLE_RATE_ALT) ? kChunkSamples : kChunkInSamples;

            size_t avail = ep->AvailableSamplePairs();
            if (!armed) {
                // Build a 48 ms pre-buffer cushion before arming so USB 10 ms URBs never starve BT 16 ms frames.
                if (avail < (needInSamples * 3)) {
                    Sleep(4);
                    continue;
                }
            } else if (avail < needInSamples) {
                // Never zero-pad mid-waveform! Wait briefly for the next 10 ms USB ISOCH URB.
                ++underrunLoops;
                if (underrunLoops >= 40) { // ~80 ms without USB data -> go idle cleanly
                    disarmNow();
                    underrunLoops = 0;
                    Sleep(15);
                } else {
                    Sleep(2);
                }
                continue;
            }
            underrunLoops = 0;

            // Keep ring latency bounded under ~112 ms if Windows bursts ahead.
            if (avail > (needInSamples * 7)) {
                ep->DiscardOldestSamplePairs(avail - (needInSamples * 3));
            }

            bool playbackActive = false;
            size_t got = ep->ReadPlaybackStereo(inL48, inR48, needInSamples, playbackActive);
            if (!playbackActive || got < needInSamples) {
                continue;
            }

            bool hasSignal = false;
            for (size_t s = 0; s < got; ++s) {
                if (inL48[s] != 0 || inR48[s] != 0) {
                    hasSignal = true;
                    break;
                }
            }

            if (hasSignal) {
                silentPkts = 0;
            } else {
                ++silentPkts;
            }

            if (!armed && !hasSignal) {
                Sleep(10);
                continue;
            }
            if (armed && silentPkts >= 95) {
                disarmNow();
                Sleep(20);
                continue;
            }

            AudioEqMode curEqMode = GetAudioEqMode();
            if (!armed) {
                AudioDspReset(dsp.get());
                lastEqMode = curEqMode;
            } else if (curEqMode != lastEqMode) {
                AudioDspResetEqState(dsp.get());
                lastEqMode = curEqMode;
            }

            AudioDspEqPreset eqPreset = (curEqMode == AudioEqMode::IncreasedHighs)
                ? AUDIO_DSP_EQ_INCREASED_HIGHS
                : AUDIO_DSP_EQ_RAW;
            if (activeRate == UAC1_SAMPLE_RATE_ALT) {
                AudioDspProcess32k(dsp.get(), inL48, inR48, kChunkSamples, left, right, eqPreset);
            } else if (AudioDspProcess48kTo32k(dsp.get(), inL48, inR48, kChunkInSamples, left, right, eqPreset) != kChunkSamples) {
                continue;
            }

            bool targetHeadset = (mode == AudioRouteMode::Headset) ||
                                 (mode == AudioRouteMode::Auto && jackPlugged_.load());
            uint8_t wantDacVol = ep->GetDs4DacVolume();

            if (!armed || armedHeadset != targetHeadset || armedDacVol != wantDacVol) {
                bool wasArmed = armed;
                setTimer1ms(true);
                if (!wasArmed) {
                    SbcMiniReset(sbcEnc.get());
                    g_Log.Log(L"Audio stream started (%u Hz -> 32 kHz SBC, %s, EQ=%s) for %s.",
                        activeRate,
                        targetHeadset ? L"3.5mm Jack" : L"Speaker",
                        (curEqMode == AudioEqMode::IncreasedHighs) ? L"Increased Highs" : L"Raw",
                        info_.serialLabel.c_str());
                }
                sendControlState(true, targetHeadset, wantDacVol);
                armed = true;
                armedHeadset = targetHeadset;
                armedDacVol = wantDacVol;
                if (!wasArmed) {
                    sendPacket(armedHeadset, true);
                    if (qpcFreq.QuadPart > 0) {
                        LARGE_INTEGER now{};
                        QueryPerformanceCounter(&now);
                        nextDeadlineTick = now.QuadPart + (qpcFreq.QuadPart * 16LL) / 1000LL;
                    }
                }
            }

            sendPacket(armedHeadset, false);

            if (qpcFreq.QuadPart > 0) {
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                // Anchor clock if OS scheduling paused too long, never accumulate negative bursts.
                if (nextDeadlineTick < now.QuadPart - (qpcFreq.QuadPart / 20)) {
                    nextDeadlineTick = now.QuadPart;
                }
                double remainMs = static_cast<double>(nextDeadlineTick - now.QuadPart) * 1000.0 /
                    static_cast<double>(qpcFreq.QuadPart);
                if (remainMs >= 2.0) {
                    Sleep(static_cast<DWORD>(remainMs - 1.0));
                }
                while (alive_.load() && !stopRequested_.load() && !g_Quit.load() && !pinging_.load()) {
                    QueryPerformanceCounter(&now);
                    if (now.QuadPart >= nextDeadlineTick) {
                        break;
                    }
                    Sleep(0);
                }

                // Smooth PLL rate nudge (+-0.8 ms around 16.0 ms) keeps ring centered without burst/stall jitter.
                size_t rem = ep->AvailableSamplePairs();
                double targetPairs = static_cast<double>(needInSamples * 3);
                double errSamples = static_cast<double>(rem) - targetPairs;
                double samplesPerMs = (activeRate == UAC1_SAMPLE_RATE_ALT) ? 32.0 : 48.0;
                double nudgeMs = (errSamples / samplesPerMs) * 0.04;
                if (nudgeMs > 0.8) nudgeMs = 0.8;
                if (nudgeMs < -0.8) nudgeMs = -0.8;
                double stepMs = 16.0 - nudgeMs;
                LONGLONG stepTicks = static_cast<LONGLONG>((stepMs * static_cast<double>(qpcFreq.QuadPart)) / 1000.0 + 0.5);
                nextDeadlineTick = now.QuadPart + stepTicks;
            } else {
                Sleep(16);
            }
        }

        if (armed && alive_.load() && !stopRequested_.load()) {
            disarmNow();
        } else {
            waitSlot(0);
            waitSlot(1);
            setTimer1ms(false);
        }
        if (evSlots[0]) CloseHandle(evSlots[0]);
        if (evSlots[1]) CloseHandle(evSlots[1]);
    }

    PVIGEM_CLIENT vigem_ = nullptr;
    BtHidDeviceInfo info_;
    HANDLE hHid_ = INVALID_HANDLE_VALUE;
    PVIGEM_TARGET target_ = nullptr;

    std::atomic<bool> alive_{ false };
    std::atomic<bool> stopRequested_{ false };
    std::atomic<bool> pinging_{ false };
    std::atomic<bool> audioArmed_{ false };
    std::atomic<bool> jackPlugged_{ false };
    std::atomic<int> audioRouteMode_{ static_cast<int>(AudioRouteMode::Auto) };
    std::atomic<int> audioEqMode_{ static_cast<int>(AudioEqMode::Raw) };
    std::atomic<int> batteryPct_{ -1 };
    std::atomic<bool> charging_{ false };
    std::atomic<int> jitterHundredthsMs_{ -1 };
    std::atomic<int> usbipPort_{ -1 };
    std::mutex writeMu_;
    std::mutex stateMu_;
    uint8_t lastUsbIn_[DS4_USB_INPUT_REPORT_SIZE]{};
    uint8_t lastUsbOut_[DS4_USB_OUTPUT_REPORT_SIZE]{};
    uint64_t packetCount_ = 0;
    bool hasUsbIn_ = false;

    std::shared_ptr<VirtualAudioEndpoint> audioEp_;
    std::thread inputThread_;
    std::thread outputThread_;
    std::thread audioThread_;
};

std::mutex g_SessionsMu;
std::map<std::wstring, std::shared_ptr<ControllerSession>> g_Sessions;
std::vector<std::wstring> g_MenuSessionKeys;

std::vector<std::shared_ptr<ControllerSession>> GetActiveSessionsSnapshot() {
    std::lock_guard<std::mutex> lock(g_SessionsMu);
    std::vector<std::shared_ptr<ControllerSession>> list;
    for (const auto& kv : g_Sessions) {
        if (kv.second && kv.second->IsAlive()) {
            list.push_back(kv.second);
        }
    }
    return list;
}

void RefreshStatusLabel() {
    if (g_Paused.load()) {
        UpdateTrayStatus(L"DS4Bridge: Released (paused)");
        return;
    }

    auto sessions = GetActiveSessionsSnapshot();
    if (sessions.empty()) {
        UpdateTrayStatus(L"DS4Bridge: Searching for Bluetooth DualShock 4...");
    } else if (sessions.size() == 1 && sessions[0]->BatteryPercent() >= 0) {
        wchar_t buf[128];
        swprintf_s(buf, L"DS4Bridge: 1 controller active (%d%%%s)",
            sessions[0]->BatteryPercent(),
            sessions[0]->IsCharging() ? L" Charging" : L"");
        UpdateTrayStatus(buf);
    } else {
        wchar_t buf[128];
        swprintf_s(buf, L"DS4Bridge: %zu controller(s) active", sessions.size());
        UpdateTrayStatus(buf);
    }
}

void ReleaseAllControllers() {
    g_Paused.store(true);
    std::vector<std::shared_ptr<ControllerSession>> toStop;
    {
        std::lock_guard<std::mutex> lock(g_SessionsMu);
        for (auto& kv : g_Sessions) {
            toStop.push_back(std::move(kv.second));
        }
        g_Sessions.clear();
    }

    for (auto& s : toStop) {
        s->Stop();
    }

    g_Log.Log(L"Released all controllers (%zu).", toStop.size());
    RefreshStatusLabel();
}

bool TryParseBluetoothAddress(const std::wstring& text, ULONGLONG& outAddr, std::wstring& outHex12) {
    outAddr = 0;
    outHex12.clear();
    for (wchar_t ch : text) {
        if (ch == L':' || ch == L'-' || ch == L' ') {
            continue;
        }
        wchar_t lower = ch;
        if (lower >= L'A' && lower <= L'F') {
            lower = static_cast<wchar_t>(lower - L'A' + L'a');
        }
        if ((lower >= L'0' && lower <= L'9') || (lower >= L'a' && lower <= L'f')) {
            outHex12.push_back(lower);
        } else {
            return false;
        }
    }
    if (outHex12.size() != 12) {
        outHex12.clear();
        return false;
    }

    ULONGLONG addr = 0;
    for (wchar_t ch : outHex12) {
        ULONGLONG nib = (ch <= L'9') ? static_cast<ULONGLONG>(ch - L'0') : static_cast<ULONGLONG>(10 + (ch - L'a'));
        addr = (addr << 4) | nib;
    }
    outAddr = addr;
    return true;
}

bool DisconnectBluetoothDevice(ULONGLONG btAddr, DWORD& outError) {
    constexpr DWORD kIoctlBthDisconnectDevice = 0x0041000C; // IOCTL_BTH_DISCONNECT_DEVICE
    outError = ERROR_SUCCESS;

    BLUETOOTH_FIND_RADIO_PARAMS params{};
    params.dwSize = sizeof(params);
    HANDLE hRadio = nullptr;
    HBLUETOOTH_RADIO_FIND hFind = BluetoothFindFirstRadio(&params, &hRadio);
    if (!hFind) {
        outError = GetLastError();
        if (outError == ERROR_SUCCESS) {
            outError = ERROR_DEVICE_NOT_CONNECTED;
        }
        return false;
    }

    bool disconnected = false;
    DWORD lastErr = ERROR_GEN_FAILURE;

    do {
        if (hRadio && hRadio != INVALID_HANDLE_VALUE) {
            DWORD bytesReturned = 0;
            if (DeviceIoControl(
                    hRadio,
                    kIoctlBthDisconnectDevice,
                    &btAddr,
                    sizeof(btAddr),
                    nullptr,
                    0,
                    &bytesReturned,
                    nullptr)) {
                disconnected = true;
            } else {
                DWORD err = GetLastError();
                if (lastErr != ERROR_ACCESS_DENIED) {
                    lastErr = err;
                }
            }
            CloseHandle(hRadio);
            hRadio = nullptr;
        }
    } while (!disconnected && BluetoothFindNextRadio(hFind, &hRadio));

    BluetoothFindRadioClose(hFind);
    if (!disconnected) {
        outError = lastErr;
    }
    return disconnected;
}

void StopSessionByKey(const std::wstring& key) {
    std::shared_ptr<ControllerSession> target;
    {
        std::lock_guard<std::mutex> lock(g_SessionsMu);
        auto it = g_Sessions.find(key);
        if (it != g_Sessions.end()) {
            target = std::move(it->second);
            g_Sessions.erase(it);
        }
    }
    if (target) {
        target->Stop();
    }
    RefreshStatusLabel();
    g_DeviceChangeSignal.store(true);
}

void DisconnectSessionsAsync(std::vector<std::shared_ptr<ControllerSession>> targets) {
    if (targets.empty()) {
        return;
    }

    std::thread([targets = std::move(targets)]() {
        struct PendingItem {
            std::shared_ptr<ControllerSession> session;
            std::wstring hex12;
            DWORD directErr = ERROR_SUCCESS;
        };

        std::vector<PendingItem> needElevation;
        for (const auto& session : targets) {
            if (!session || !session->IsAlive()) {
                continue;
            }
            ULONGLONG btAddr = 0;
            std::wstring hex12;
            if (!TryParseBluetoothAddress(session->SerialLabel(), btAddr, hex12)) {
                g_Log.Log(L"Disconnect failed: cannot resolve Bluetooth MAC for '%s'.",
                    session->SerialLabel().c_str());
                continue;
            }

            DWORD directErr = ERROR_SUCCESS;
            if (DisconnectBluetoothDevice(btAddr, directErr)) {
                g_Log.Log(L"Disconnected Bluetooth controller %s directly.", hex12.c_str());
                StopSessionByKey(session->Key());
            } else {
                g_Log.Log(L"Direct Bluetooth disconnect for %s returned error %lu.", hex12.c_str(), directErr);
                needElevation.push_back(PendingItem{ session, hex12, directErr });
            }
        }

        if (needElevation.empty()) {
            return;
        }

        if (!IsProcessElevated()) {
            std::wstring infoMsg;
            if (needElevation.size() == 1) {
                infoMsg =
                    L"DS4Bridge could not disconnect controller \"" + needElevation[0].session->SerialLabel() +
                    L"\" directly because your Windows Bluetooth driver requires Administrator permissions "
                    L"to drop a Bluetooth connection (error " + std::to_wstring(needElevation[0].directErr) + L").\n\n"
                    L"Click OK to approve the Administrator (UAC) prompt so DS4Bridge can disconnect "
                    L"and power off the controller.";
            } else {
                infoMsg =
                    L"DS4Bridge could not disconnect " + std::to_wstring(needElevation.size()) +
                    L" controller(s) directly because your Windows Bluetooth driver requires Administrator permissions "
                    L"to drop Bluetooth connections (error " + std::to_wstring(needElevation[0].directErr) + L").\n\n"
                    L"Click OK to approve the Administrator (UAC) prompt so DS4Bridge can disconnect "
                    L"and power off all of them.";
            }

            int choice = MessageBoxW(
                g_Hwnd,
                infoMsg.c_str(),
                L"DS4Bridge - Administrator Permission Needed",
                MB_OKCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND);
            if (choice != IDOK) {
                g_Log.Log(L"Bluetooth disconnect cancelled by user.");
                return;
            }

            std::wstring macList;
            for (size_t i = 0; i < needElevation.size(); ++i) {
                if (i > 0) {
                    macList.push_back(L',');
                }
                macList += needElevation[i].hex12;
            }

            if (RunProcessElevated(GetSelfExePath(), L"--disconnect " + macList)) {
                g_Log.Log(L"Disconnected %zu Bluetooth controller(s) (elevated).", needElevation.size());
                for (const auto& item : needElevation) {
                    StopSessionByKey(item.session->Key());
                }
                return;
            }

            g_Log.Log(L"Elevated Bluetooth disconnect for %s failed or was declined.", macList.c_str());
            MessageBoxW(
                g_Hwnd,
                L"Could not disconnect controller(s). Ensure Administrator approval was granted and try again.",
                L"DS4Bridge - Disconnect",
                MB_OK | MB_ICONWARNING);
            return;
        }

        wchar_t errBuf[192];
        swprintf_s(errBuf,
            L"Could not disconnect %zu controller(s) over Bluetooth (Win32 error %lu).",
            needElevation.size(), needElevation[0].directErr);
        MessageBoxW(g_Hwnd, errBuf, L"DS4Bridge - Disconnect", MB_OK | MB_ICONWARNING);
    }).detach();
}

void DisconnectSessionAsync(const std::shared_ptr<ControllerSession>& session) {
    if (!session || !session->IsAlive()) {
        return;
    }
    DisconnectSessionsAsync({ session });
}

void DisconnectAllControllersAsync() {
    auto targets = GetActiveSessionsSnapshot();
    if (targets.empty()) {
        return;
    }
    DisconnectSessionsAsync(std::move(targets));
}

void PingSessionAsync(const std::shared_ptr<ControllerSession>& session) {
    if (!session || !session->IsAlive()) {
        return;
    }
    g_Log.Log(L"Pinging controller %s (5 flashes + rumbles)...", session->SerialLabel().c_str());
    std::thread([session]() { session->Ping(); }).detach();
}

void PingAllControllersAsync() {
    auto targets = GetActiveSessionsSnapshot();
    if (targets.empty()) {
        g_Log.Log(L"Ping requested with 0 active controllers.");
        return;
    }

    g_Log.Log(L"Pinging %zu controller(s) (5 flashes + rumbles)...", targets.size());
    std::thread([targets = std::move(targets)]() {
        std::vector<std::thread> workers;
        workers.reserve(targets.size());
        for (const auto& s : targets) {
            workers.emplace_back([s]() { s->Ping(); });
        }
        for (auto& w : workers) {
            if (w.joinable()) {
                w.join();
            }
        }
    }).detach();
}

void BridgeWorker() {
    while (!g_Quit.load()) {
        PVIGEM_CLIENT vigem = vigem_alloc();
        if (!vigem) {
            g_Log.Log(L"vigem_alloc failed; retrying...");
            Sleep(2000);
            continue;
        }

        VIGEM_ERROR verr = vigem_connect(vigem);
        if (!VIGEM_SUCCESS(verr)) {
            UpdateTrayStatus(L"DS4Bridge: ViGEmBus driver not found");
            g_Log.Log(L"vigem_connect failed (0x%08X). Is ViGEmBus installed?", static_cast<unsigned>(verr));
            vigem_free(vigem);
            for (int i = 0; i < 30 && !g_Quit.load(); ++i) {
                Sleep(100);
            }
            continue;
        }

        if (IsUsbipInstalled()) {
            if (g_AudioServer.Start()) {
                g_Log.Log(L"USB/IP UAC 1.0 audio server listening on 127.0.0.1:%u.",
                    static_cast<unsigned>(g_AudioServer.Port()));
            } else {
                g_Log.Log(L"Warning: USB/IP audio server failed to start.");
            }
        }

        g_Log.Log(L"Connected to ViGEmBus (multi-controller monitor ready).");
        RefreshStatusLabel();

        while (!g_Quit.load()) {
            // Reap disconnected sessions first.
            std::vector<std::shared_ptr<ControllerSession>> dead;
            {
                std::lock_guard<std::mutex> lock(g_SessionsMu);
                for (auto it = g_Sessions.begin(); it != g_Sessions.end();) {
                    if (!it->second->IsAlive()) {
                        dead.push_back(std::move(it->second));
                        it = g_Sessions.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            for (auto& s : dead) {
                s->Stop();
                g_Log.Log(L"Controller disconnected: %s", s->Key().c_str());
            }

            if (!g_Paused.load()) {
                auto devices = FindAllBluetoothDs4();
                bool needHidHideCheck = g_HidHideScanRequested.exchange(false);
                bool forceRetry = g_ForceAppRegRetry.exchange(false);
                if (!needHidHideCheck) {
                    std::lock_guard<std::mutex> lock(g_SessionsMu);
                    for (const auto& info : devices) {
                        if (g_Sessions.find(info.normalizedKey) == g_Sessions.end()) {
                            needHidHideCheck = true;
                            break;
                        }
                    }
                }

                if (needHidHideCheck) {
                    if (EnsureHidHideCloaked(devices, forceRetry)) {
                        devices = FindAllBluetoothDs4();
                    }
                }

                for (const auto& info : devices) {
                    bool alreadyMapped = false;
                    {
                        std::lock_guard<std::mutex> lock(g_SessionsMu);
                        alreadyMapped = (g_Sessions.find(info.normalizedKey) != g_Sessions.end());
                    }

                    if (!alreadyMapped) {
                        auto session = std::make_shared<ControllerSession>(vigem, info);
                        if (session->Start()) {
                            std::lock_guard<std::mutex> lock(g_SessionsMu);
                            g_Sessions[info.normalizedKey] = std::move(session);
                        }
                    }
                }
            }

            RefreshStatusLabel();

            g_DeviceChangeSignal.store(false);
            for (int i = 0; i < 10 && !g_Quit.load() && !g_DeviceChangeSignal.load(); ++i) {
                Sleep(100);
            }
        }

        std::vector<std::shared_ptr<ControllerSession>> remaining;
        {
            std::lock_guard<std::mutex> lock(g_SessionsMu);
            for (auto& kv : g_Sessions) {
                remaining.push_back(std::move(kv.second));
            }
            g_Sessions.clear();
        }
        for (auto& s : remaining) {
            s->Stop();
        }
        g_AudioServer.Stop();

        vigem_disconnect(vigem);
        vigem_free(vigem);
    }
}

void ShowTrayMenu(HWND hwnd) {
    POINT pt{};
    GetCursorPos(&pt);

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    auto sessions = GetActiveSessionsSnapshot();
    const bool paused = g_Paused.load();
    std::wstring status = GetTrayStatus();

    g_MenuSessionKeys.clear();

    AppendMenuW(menu, MF_STRING | MF_GRAYED, ID_TRAY_STATUS, status.c_str());
    std::wstring jitterInfo = L"BT Jitter: --";
    if (!paused && !sessions.empty()) {
        if (sessions.size() == 1) {
            int jitterH = sessions[0]->JitterHundredthsMs();
            if (jitterH >= 0) {
                wchar_t jbuf[64];
                swprintf_s(jbuf, L"BT Jitter: %.1f ms", static_cast<double>(jitterH) / 100.0);
                jitterInfo = jbuf;
            } else {
                jitterInfo = L"BT Jitter: measuring...";
            }
        } else {
            jitterInfo = L"BT Jitter:";
            for (size_t i = 0; i < sessions.size(); ++i) {
                int jitterH = sessions[i]->JitterHundredthsMs();
                wchar_t jbuf[48];
                if (jitterH >= 0) {
                    swprintf_s(jbuf, L"%s #%zu %.1f ms",
                        (i > 0) ? L" |" : L"", i + 1, static_cast<double>(jitterH) / 100.0);
                } else {
                    swprintf_s(jbuf, L"%s #%zu --", (i > 0) ? L" |" : L"", i + 1);
                }
                jitterInfo += jbuf;
            }
        }
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, ID_TRAY_JITTER, jitterInfo.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (!sessions.empty() ? MF_ENABLED : MF_GRAYED),
        ID_TRAY_PING_ALL, L"Ping All Controllers");

    if (!sessions.empty()) {
        for (size_t i = 0; i < sessions.size() && (ID_TRAY_PING_ITEM_BASE + i) < ID_TRAY_PING_ITEM_MAX; ++i) {
            g_MenuSessionKeys.push_back(sessions[i]->Key());
            HMENU sub = CreatePopupMenu();
            if (sub) {
                AppendMenuW(sub, MF_STRING | MF_ENABLED,
                    static_cast<UINT_PTR>(ID_TRAY_PING_ITEM_BASE + i),
                    L"Ping (Flash, Rumble && Chime)");

                HMENU audioSub = CreatePopupMenu();
                if (audioSub) {
                    AudioRouteMode mode = sessions[i]->GetAudioRouteMode();
                    bool jack = sessions[i]->IsJackPlugged();
                    std::wstring autoLabel = jack
                        ? L"Auto (Active: 3.5mm Jack)"
                        : L"Auto (Active: Speaker)";
                    AppendMenuW(audioSub,
                        MF_STRING | (mode == AudioRouteMode::Auto ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_AUTO_BASE + i),
                        autoLabel.c_str());
                    AppendMenuW(audioSub,
                        MF_STRING | (mode == AudioRouteMode::Speaker ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_SPEAKER_BASE + i),
                        L"Controller Speaker");
                    AppendMenuW(audioSub,
                        MF_STRING | (mode == AudioRouteMode::Headset ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_HEADSET_BASE + i),
                        L"3.5mm Headphone Jack");
                    AppendMenuW(audioSub,
                        MF_STRING | (mode == AudioRouteMode::Off ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_OFF_BASE + i),
                        L"Audio Off");
                    if (!IsUsbipInstalled()) {
                        AppendMenuW(audioSub, MF_SEPARATOR, 0, nullptr);
                        AppendMenuW(audioSub, MF_STRING | MF_GRAYED, 0,
                            L"(Install USB/IP driver to enable)");
                    }
                    AppendMenuW(sub, MF_POPUP, reinterpret_cast<UINT_PTR>(audioSub), L"Audio Output");
                }

                HMENU eqSub = CreatePopupMenu();
                if (eqSub) {
                    AudioEqMode eq = sessions[i]->GetAudioEqMode();
                    AppendMenuW(eqSub,
                        MF_STRING | (eq == AudioEqMode::Raw ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_EQ_RAW_BASE + i),
                        L"Raw (Flat)");
                    AppendMenuW(eqSub,
                        MF_STRING | (eq == AudioEqMode::IncreasedHighs ? MF_CHECKED : MF_UNCHECKED),
                        static_cast<UINT_PTR>(ID_TRAY_AUDIO_EQ_HIGH_BASE + i),
                        L"Increased Highs");
                    AppendMenuW(sub, MF_POPUP, reinterpret_cast<UINT_PTR>(eqSub), L"Audio EQ");
                }

                AppendMenuW(sub, MF_STRING | MF_ENABLED,
                    static_cast<UINT_PTR>(ID_TRAY_INSPECT_ITEM_BASE + i),
                    L"Inspect Inputs...");
                AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(sub, MF_STRING | MF_ENABLED,
                    static_cast<UINT_PTR>(ID_TRAY_DISCONNECT_ITEM_BASE + i),
                    L"Disconnect Bluetooth (Power Off)");
                AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub),
                    sessions[i]->DisplayName(i + 1).c_str());
            } else {
                std::wstring label = L"Ping " + sessions[i]->DisplayName(i + 1);
                AppendMenuW(menu, MF_STRING | MF_ENABLED,
                    static_cast<UINT_PTR>(ID_TRAY_PING_ITEM_BASE + i), label.c_str());
            }
        }
    } else {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"  (No controllers connected)");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    if (paused) {
        AppendMenuW(menu, MF_STRING, ID_TRAY_RECONNECT, L"Reconnect & Scan Controllers");
    } else {
        AppendMenuW(menu, MF_STRING | (!sessions.empty() ? MF_ENABLED : MF_GRAYED),
            ID_TRAY_RELEASE_ALL, L"Release All Controllers");
        AppendMenuW(menu, MF_STRING | (!sessions.empty() ? MF_ENABLED : MF_GRAYED),
            ID_TRAY_DISCONNECT_ALL, L"Disconnect All Controllers");
        AppendMenuW(menu, MF_STRING, ID_TRAY_SCAN, L"Scan for New Controllers");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_DEBUGGER, L"Input Debugger...");
    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : MF_UNCHECKED),
        ID_TRAY_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, ID_TRAY_DRIVERS,
        (IsViGEmBusInstalled() && IsHidHideInstalled() && IsUsbipInstalled())
            ? L"Check Required Drivers (OK)"
            : L"Install Missing Drivers...");
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_LOG, L"Open Log");

    HMENU aboutSub = CreatePopupMenu();
    if (aboutSub) {
        std::wstring verLabel = std::wstring(L"Version: v") + kAppVersion;
        std::wstring repoLabel = std::wstring(L"GitHub: ") + kRepoUrl + L"  (Copy)";
        AppendMenuW(aboutSub, MF_STRING | MF_GRAYED, ID_TRAY_ABOUT_VERSION, verLabel.c_str());
        AppendMenuW(aboutSub, MF_STRING | MF_ENABLED, ID_TRAY_ABOUT_REPO, repoLabel.c_str());
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(aboutSub), L"About");
    }

    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");

    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_TRAYICON:
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU || LOWORD(lParam) == WM_LBUTTONDBLCLK) {
            ShowTrayMenu(hwnd);
        }
        return 0;

    case WM_COMMAND: {
        UINT cmdId = LOWORD(wParam);
        auto findMenuSession = [&](UINT base, UINT maxId) -> std::shared_ptr<ControllerSession> {
            if (cmdId < base || cmdId >= maxId) {
                return nullptr;
            }
            size_t idx = static_cast<size_t>(cmdId - base);
            if (idx >= g_MenuSessionKeys.size()) {
                return nullptr;
            }
            std::lock_guard<std::mutex> lock(g_SessionsMu);
            auto it = g_Sessions.find(g_MenuSessionKeys[idx]);
            return (it != g_Sessions.end()) ? it->second : nullptr;
        };

        if (auto target = findMenuSession(ID_TRAY_PING_ITEM_BASE, ID_TRAY_PING_ITEM_MAX)) {
            PingSessionAsync(target);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_DISCONNECT_ITEM_BASE, ID_TRAY_DISCONNECT_ITEM_MAX)) {
            DisconnectSessionAsync(target);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_AUTO_BASE, ID_TRAY_AUDIO_AUTO_MAX)) {
            target->SetAudioRouteMode(AudioRouteMode::Auto);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_SPEAKER_BASE, ID_TRAY_AUDIO_SPEAKER_MAX)) {
            target->SetAudioRouteMode(AudioRouteMode::Speaker);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_HEADSET_BASE, ID_TRAY_AUDIO_HEADSET_MAX)) {
            target->SetAudioRouteMode(AudioRouteMode::Headset);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_OFF_BASE, ID_TRAY_AUDIO_OFF_MAX)) {
            target->SetAudioRouteMode(AudioRouteMode::Off);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_EQ_RAW_BASE, ID_TRAY_AUDIO_EQ_RAW_MAX)) {
            target->SetAudioEqMode(AudioEqMode::Raw);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_AUDIO_EQ_HIGH_BASE, ID_TRAY_AUDIO_EQ_HIGH_MAX)) {
            target->SetAudioEqMode(AudioEqMode::IncreasedHighs);
            return 0;
        }
        if (auto target = findMenuSession(ID_TRAY_INSPECT_ITEM_BASE, ID_TRAY_INSPECT_ITEM_MAX)) {
            OpenInputDebuggerWindow(
                GetModuleHandleW(nullptr),
                hwnd,
                target->Key(),
                []() {
                    auto list = GetActiveSessionsSnapshot();
                    std::vector<Ds4DebugSessionEntry> out;
                    out.reserve(list.size());
                    for (size_t idx = 0; idx < list.size(); ++idx) {
                        Ds4DebugSessionEntry e;
                        e.key = list[idx]->Key();
                        e.displayName = list[idx]->DisplayName(idx + 1);
                        e.snapshot = list[idx]->GetDebugSnapshot();
                        out.push_back(std::move(e));
                    }
                    return out;
                },
                [](const std::wstring& key) {
                    auto list = GetActiveSessionsSnapshot();
                    for (const auto& s : list) {
                        if (s->Key() == key) {
                            PingSessionAsync(s);
                            break;
                        }
                    }
                });
            return 0;
        }

        switch (cmdId) {
        case ID_TRAY_DEBUGGER:
            OpenInputDebuggerWindow(
                GetModuleHandleW(nullptr),
                hwnd,
                L"",
                []() {
                    auto list = GetActiveSessionsSnapshot();
                    std::vector<Ds4DebugSessionEntry> out;
                    out.reserve(list.size());
                    for (size_t idx = 0; idx < list.size(); ++idx) {
                        Ds4DebugSessionEntry e;
                        e.key = list[idx]->Key();
                        e.displayName = list[idx]->DisplayName(idx + 1);
                        e.snapshot = list[idx]->GetDebugSnapshot();
                        out.push_back(std::move(e));
                    }
                    return out;
                },
                [](const std::wstring& key) {
                    auto list = GetActiveSessionsSnapshot();
                    for (const auto& s : list) {
                        if (s->Key() == key) {
                            PingSessionAsync(s);
                            break;
                        }
                    }
                });
            break;
        case ID_TRAY_PING_ALL:
            PingAllControllersAsync();
            break;
        case ID_TRAY_RELEASE_ALL:
            ReleaseAllControllers();
            break;
        case ID_TRAY_DISCONNECT_ALL:
            DisconnectAllControllersAsync();
            break;
        case ID_TRAY_RECONNECT:
        case ID_TRAY_SCAN:
            g_Paused.store(false);
            g_ForceAppRegRetry.store(true);
            g_HidHideScanRequested.store(true);
            g_DeviceChangeSignal.store(true);
            RefreshStatusLabel();
            g_Log.Log(L"Scanning for Bluetooth DS4 controllers and verifying HidHide cloaking...");
            break;
        case ID_TRAY_AUTOSTART:
            ToggleAutoStart();
            break;
        case ID_TRAY_DRIVERS:
            std::thread([]() { EnsureRequiredDriversInteractive(false, true); }).detach();
            break;
        case ID_TRAY_OPEN_LOG:
            if (!g_Log.Path().empty()) {
                ShellExecuteW(hwnd, L"open", g_Log.Path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            break;
        case ID_TRAY_ABOUT_REPO:
            if (OpenClipboard(hwnd)) {
                EmptyClipboard();
                const size_t bytes = (wcslen(kRepoUrl) + 1) * sizeof(wchar_t);
                HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (hMem) {
                    void* ptr = GlobalLock(hMem);
                    if (ptr) {
                        memcpy(ptr, kRepoUrl, bytes);
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
                NOTIFYICONDATAW tip = g_Nid;
                tip.uFlags = NIF_INFO;
                tip.dwInfoFlags = NIIF_INFO;
                wcsncpy_s(tip.szInfoTitle, L"DS4Bridge", _TRUNCATE);
                wcsncpy_s(tip.szInfo, L"Copied GitHub repository URL to clipboard.", _TRUNCATE);
                Shell_NotifyIconW(NIM_MODIFY, &tip);
                g_Log.Log(L"Copied repository URL to clipboard: %s", kRepoUrl);
            }
            break;
        case ID_TRAY_EXIT:
            CloseInputDebuggerWindow();
            g_Quit.store(true);
            g_DeviceChangeSignal.store(true);
            PostQuitMessage(0);
            break;
        default:
            break;
        }
        return 0;
    }

    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVNODES_CHANGED) {
            g_DeviceChangeSignal.store(true);
        }
        return TRUE;

    case WM_DESTROY:
        CloseInputDebuggerWindow();
        Shell_NotifyIconW(NIM_DELETE, &g_Nid);
        g_Quit.store(true);
        g_DeviceChangeSignal.store(true);
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_BREAK_EVENT) {
        g_Quit.store(true);
        g_DeviceChangeSignal.store(true);
        if (g_Hwnd) {
            PostMessageW(g_Hwnd, WM_CLOSE, 0, 0);
        }
        return TRUE;
    }
    return FALSE;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    bool consoleMode = (lpCmdLine && wcsstr(lpCmdLine, L"--console") != nullptr);
    bool installDriversMode = (lpCmdLine && wcsstr(lpCmdLine, L"--install-drivers") != nullptr);
    bool registerHidHideMode = (lpCmdLine && wcsstr(lpCmdLine, L"--register-hidhide") != nullptr);
    bool waitMsiMode = (lpCmdLine && wcsstr(lpCmdLine, L"--wait-msi") != nullptr);

    if (lpCmdLine) {
        const wchar_t* discArg = wcsstr(lpCmdLine, L"--disconnect");
        if (discArg) {
            g_Log.Init(consoleMode);
            const wchar_t* p = discArg + wcslen(L"--disconnect");
            while (*p == L' ' || *p == L'\t' || *p == L'"') {
                ++p;
            }
            std::wstring macArg;
            while (*p && *p != L' ' && *p != L'\t' && *p != L'"') {
                macArg.push_back(*p++);
            }
            bool allOk = true;
            bool anyAttempted = false;
            size_t startPos = 0;
            while (startPos < macArg.size()) {
                size_t comma = macArg.find(L',', startPos);
                std::wstring token = (comma == std::wstring::npos)
                    ? macArg.substr(startPos)
                    : macArg.substr(startPos, comma - startPos);
                startPos = (comma == std::wstring::npos) ? macArg.size() : (comma + 1);
                if (token.empty()) {
                    continue;
                }
                anyAttempted = true;
                ULONGLONG btAddr = 0;
                std::wstring hex12;
                if (!TryParseBluetoothAddress(token, btAddr, hex12)) {
                    g_Log.Log(L"--disconnect invalid MAC argument: %s", token.c_str());
                    allOk = false;
                    continue;
                }
                DWORD err = ERROR_SUCCESS;
                if (DisconnectBluetoothDevice(btAddr, err)) {
                    g_Log.Log(L"--disconnect succeeded for %s.", hex12.c_str());
                } else {
                    g_Log.Log(L"--disconnect failed for %s (err=%lu).", hex12.c_str(), err);
                    allOk = false;
                }
            }
            return (anyAttempted && allOk) ? 0 : 1;
        }
    }

    if (registerHidHideMode) {
        g_Log.Init(consoleMode);
        EnsureHidHideCloaked({}, true);
        return 0;
    }

    if (installDriversMode) {
        g_Log.Init(consoleMode);
        bool ok = EnsureRequiredDriversInteractive(waitMsiMode, false);
        return ok ? 0 : 1;
    }

    if (consoleMode) {
        if (AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole()) {
            FILE* dummy = nullptr;
            freopen_s(&dummy, "CONOUT$", "w", stdout);
            freopen_s(&dummy, "CONOUT$", "w", stderr);
        }
        SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
    }

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) {
            CloseHandle(hMutex);
        }
        return 0;
    }

    g_Log.Init(consoleMode);
    g_Log.Log(L"DS4BridgeApp starting (multi-controller mode).");

    if (!IsViGEmBusInstalled()) {
        std::thread([]() {
            Sleep(400);
            if (!g_Quit.load() && !IsViGEmBusInstalled()) {
                EnsureRequiredDriversInteractive(false, true);
            }
        }).detach();
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInstance,
        MAKEINTRESOURCEW(IDI_APP_ICON),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR));
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    g_Hwnd = CreateWindowExW(
        0, kWindowClassName, L"DS4Bridge", 0,
        0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);

    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    DEV_BROADCAST_DEVICEINTERFACE_W dbi{};
    dbi.dbcc_size = sizeof(dbi);
    dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    dbi.dbcc_classguid = hidGuid;
    HDEVNOTIFY hNotify = RegisterDeviceNotificationW(g_Hwnd, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);

    HICON trayIcon = wc.hIconSm ? wc.hIconSm : LoadIconW(nullptr, IDI_APPLICATION);
    g_Nid.cbSize = sizeof(g_Nid);
    g_Nid.hWnd = g_Hwnd;
    g_Nid.uID = 1;
    g_Nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_Nid.uCallbackMessage = WM_TRAYICON;
    g_Nid.hIcon = trayIcon;
    wcsncpy_s(g_Nid.szTip, GetTrayStatus().c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &g_Nid);

    std::thread worker(BridgeWorker);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_Quit.store(true);
    g_DeviceChangeSignal.store(true);
    if (worker.joinable()) {
        worker.join();
    }

    if (hNotify) {
        UnregisterDeviceNotification(hNotify);
    }
    Shell_NotifyIconW(NIM_DELETE, &g_Nid);
    CloseHandle(hMutex);

    g_Log.Log(L"DS4BridgeApp exited cleanly.");
    return 0;
}
