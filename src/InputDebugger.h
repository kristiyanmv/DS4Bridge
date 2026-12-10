#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

struct Ds4DebugSnapshot {
    uint8_t usbReport[64]{};
    uint8_t lastOutput[32]{};
    uint64_t packetCount = 0;
    int batteryPct = -1;
    bool charging = false;
    bool jackPlugged = false;
    int jitterHundredthsMs = -1;
    bool audioArmed = false;
    bool valid = false;
};

struct Ds4DebugSessionEntry {
    std::wstring key;
    std::wstring displayName;
    Ds4DebugSnapshot snapshot;
};

using Ds4DebugSnapshotProvider = std::function<std::vector<Ds4DebugSessionEntry>()>;
using Ds4DebugPingFn = std::function<void(const std::wstring& key)>;

// Opens (or brings to front) the lightweight live Input Debugger window.
void OpenInputDebuggerWindow(
    HINSTANCE hInst,
    HWND ownerHwnd,
    const std::wstring& preferredKey,
    Ds4DebugSnapshotProvider snapshotProvider,
    Ds4DebugPingFn pingFn);

// Closes the Input Debugger window cleanly during application shutdown.
void CloseInputDebuggerWindow();
