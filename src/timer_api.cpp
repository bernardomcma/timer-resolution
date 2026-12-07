#include "timer_api.hpp"
#include <shellapi.h>
#include <cstdio>

namespace {
constexpr LONG kStatusSuccess = 0;

struct PowerThrottlingStateCompat {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};

constexpr ULONG kPowerThrottlingVersion = 1;
constexpr ULONG kIgnoreTimerResolutionFlag = 0x4;
constexpr PROCESS_INFORMATION_CLASS kProcessPowerThrottlingClass =
    static_cast<PROCESS_INFORMATION_CLASS>(4);

const wchar_t* kKernelRegPath =
    L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\kernel";
const wchar_t* kGlobalTimerValueName = L"GlobalTimerResolutionRequests";

const wchar_t* kRunRegPath =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValueName = L"TimerResolution";
} // namespace

TimerController::TimerController() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        ntQuery_ = reinterpret_cast<NtQueryTimerResolutionFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryTimerResolution")));
        ntSet_ = reinterpret_cast<NtSetTimerResolutionFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "NtSetTimerResolution")));
    }
    DisablePowerThrottlingIgnoreTimer();
}

TimerController::~TimerController() {
    if (active_) {
        RestoreDefault();
    }
}

bool TimerController::DisablePowerThrottlingIgnoreTimer() {
    // Windows 11 22H2+ may ignore timer resolution requests for minimized/occluded
    // processes unless PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION is explicitly disabled.
    using SetProcessInformationFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!kernel32) {
        return false;
    }
    auto setProcInfo = reinterpret_cast<SetProcessInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(kernel32, "SetProcessInformation")));
    if (!setProcInfo) {
        return false;
    }

    PowerThrottlingStateCompat state{};
    state.Version = kPowerThrottlingVersion;
    state.ControlMask = kIgnoreTimerResolutionFlag;
    state.StateMask = 0; // 0 = do NOT ignore our timer resolution request

    return setProcInfo(
        GetCurrentProcess(),
        4 /* ProcessPowerThrottling */,
        &state,
        sizeof(state)) != FALSE;
}

TimerInfo TimerController::Query() const {
    TimerInfo info{};
    if (!ntQuery_) {
        info.queryOk = false;
        return info;
    }

    ULONG minRes = 0, maxRes = 0, curRes = 0;
    LONG status = ntQuery_(&minRes, &maxRes, &curRes);
    info.queryOk = (status == kStatusSuccess);
    info.minResolution100ns = minRes;
    info.maxResolution100ns = maxRes;
    info.currentResolution100ns = curRes;
    return info;
}

bool TimerController::SetResolution100ns(ULONG desired100ns, ULONG* outCurrent100ns) {
    if (!ntSet_) {
        return false;
    }

    TimerInfo info = Query();
    if (info.queryOk) {
        if (desired100ns < info.maxResolution100ns) {
            desired100ns = info.maxResolution100ns;
        }
        if (desired100ns > info.minResolution100ns) {
            desired100ns = info.minResolution100ns;
        }
    }

    ULONG current = 0;
    LONG status = ntSet_(desired100ns, TRUE, &current);
    if (status == kStatusSuccess) {
        active_ = true;
        requested100ns_ = desired100ns;
        if (outCurrent100ns) {
            *outCurrent100ns = current;
        }
        return true;
    }
    return false;
}

bool TimerController::SetMaximum(ULONG* outCurrent100ns) {
    TimerInfo info = Query();
    if (!info.queryOk || info.maxResolution100ns == 0) {
        return SetResolution100ns(5000, outCurrent100ns);
    }
    return SetResolution100ns(info.maxResolution100ns, outCurrent100ns);
}

bool TimerController::RestoreDefault(ULONG* outCurrent100ns) {
    if (!ntSet_) {
        return false;
    }
    if (!active_) {
        TimerInfo info = Query();
        if (outCurrent100ns) {
            *outCurrent100ns = info.currentResolution100ns;
        }
        return true;
    }

    ULONG current = 0;
    LONG status = ntSet_(requested100ns_, FALSE, &current);
    if (status == kStatusSuccess) {
        active_ = false;
        requested100ns_ = 0;
        if (outCurrent100ns) {
            *outCurrent100ns = current;
        }
        return true;
    }
    return false;
}

double TimerController::MeasureSleep1Ms() {
    LARGE_INTEGER freq{}, t1{}, t2{};
    QueryPerformanceFrequency(&freq);

    constexpr int kSamples = 3;
    double totalMs = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        QueryPerformanceCounter(&t1);
        Sleep(1);
        QueryPerformanceCounter(&t2);
        totalMs += static_cast<double>(t2.QuadPart - t1.QuadPart) * 1000.0 /
                   static_cast<double>(freq.QuadPart);
    }
    return totalMs / kSamples;
}

bool TimerController::IsGlobalTimerRequestsEnabled() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LSTATUS res = RegGetValueW(
        HKEY_LOCAL_MACHINE,
        kKernelRegPath,
        kGlobalTimerValueName,
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    return (res == ERROR_SUCCESS && value == 1);
}

bool TimerController::SetGlobalTimerRequestsElevated(bool enable, HWND parentHwnd) {
    // Try direct write first in case the app is already running elevated.
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKernelRegPath, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        LSTATUS res = ERROR_SUCCESS;
        if (enable) {
            DWORD val = 1;
            res = RegSetValueExW(hKey, kGlobalTimerValueName, 0, REG_DWORD,
                                 reinterpret_cast<const BYTE*>(&val), sizeof(val));
        } else {
            res = RegDeleteValueW(hKey, kGlobalTimerValueName);
            if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
        }
        RegCloseKey(hKey);
        if (res == ERROR_SUCCESS) {
            return true;
        }
    }

    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring regExe = std::wstring(sysDir) + L"\\reg.exe";

    std::wstring params;
    if (enable) {
        params = L"add \"HKLM\\" + std::wstring(kKernelRegPath) +
                 L"\" /v " + std::wstring(kGlobalTimerValueName) +
                 L" /t REG_DWORD /d 1 /f";
    } else {
        params = L"delete \"HKLM\\" + std::wstring(kKernelRegPath) +
                 L"\" /v " + std::wstring(kGlobalTimerValueName) + L" /f";
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = parentHwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = regExe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        return false;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        DWORD exitCode = 1;
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
        return exitCode == 0;
    }
    return false;
}

bool TimerController::IsAutoStartEnabled() {
    DWORD size = 0;
    LSTATUS res = RegGetValueW(
        HKEY_CURRENT_USER,
        kRunRegPath,
        kRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        nullptr,
        &size);
    if (res != ERROR_SUCCESS || size <= sizeof(wchar_t)) {
        return false;
    }

    std::wstring regCmd(size / sizeof(wchar_t), L'\0');
    res = RegGetValueW(
        HKEY_CURRENT_USER,
        kRunRegPath,
        kRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        &regCmd[0],
        &size);
    if (res != ERROR_SUCCESS) {
        return false;
    }
    while (!regCmd.empty() && regCmd.back() == L'\0') {
        regCmd.pop_back();
    }

    std::wstring regExe;
    if (!regCmd.empty() && regCmd.front() == L'"') {
        size_t closeQuote = regCmd.find(L'"', 1);
        if (closeQuote != std::wstring::npos) {
            regExe = regCmd.substr(1, closeQuote - 1);
        }
    } else {
        size_t space = regCmd.find(L' ');
        regExe = (space != std::wstring::npos) ? regCmd.substr(0, space) : regCmd;
    }

    wchar_t exePath[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return false;
    }

    return _wcsicmp(regExe.c_str(), exePath) == 0;
}

bool TimerController::SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    LSTATUS res = RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &hKey);
    if (res != ERROR_SUCCESS) {
        return false;
    }

    bool ok = false;
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --apply --minimized";
        DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        ok = (RegSetValueExW(hKey, kRunValueName, 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()), bytes) == ERROR_SUCCESS);
    } else {
        LSTATUS del = RegDeleteValueW(hKey, kRunValueName);
        ok = (del == ERROR_SUCCESS || del == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(hKey);
    return ok;
}

std::wstring TimerController::FormatMs(ULONG resolution100ns) {
    double ms = static_cast<double>(resolution100ns) / 10000.0;
    wchar_t buf[64];
    swprintf(buf, 64, L"%.4f ms", ms);
    return buf;
}
