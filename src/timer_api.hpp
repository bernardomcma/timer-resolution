#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

struct TimerInfo {
    ULONG minResolution100ns;     // Slowest/highest period (e.g. 156250 = 15.625 ms)
    ULONG maxResolution100ns;     // Fastest/lowest period (e.g. 5000 = 0.500 ms)
    ULONG currentResolution100ns; // Current system timer resolution
    bool queryOk;
};

class TimerController {
public:
    TimerController();
    ~TimerController();

    TimerController(const TimerController&) = delete;
    TimerController& operator=(const TimerController&) = delete;

    // Prevents Windows 11 from throttling timer resolution when minimized/backgrounded.
    bool DisablePowerThrottlingIgnoreTimer();

    TimerInfo Query() const;
    bool SetResolution100ns(ULONG desired100ns, ULONG* outCurrent100ns = nullptr);
    bool SetMaximum(ULONG* outCurrent100ns = nullptr);
    bool RestoreDefault(ULONG* outCurrent100ns = nullptr);

    bool IsActive() const { return active_; }
    ULONG Requested100ns() const { return requested100ns_; }

    // Measures actual elapsed time of Sleep(1) in milliseconds using QPC.
    static double MeasureSleep1Ms();

    // Windows 10 2004+ / Windows 11 global timer resolution registry check.
    static bool IsGlobalTimerRequestsEnabled();
    static bool SetGlobalTimerRequestsElevated(bool enable, HWND parentHwnd = nullptr);

    // Run at Windows startup (HKCU\...\Run) with --apply --minimized.
    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);

    static std::wstring FormatMs(ULONG resolution100ns);

private:
    using NtQueryTimerResolutionFn = LONG(NTAPI*)(PULONG, PULONG, PULONG);
    using NtSetTimerResolutionFn = LONG(NTAPI*)(ULONG, BOOLEAN, PULONG);

    NtQueryTimerResolutionFn ntQuery_ = nullptr;
    NtSetTimerResolutionFn ntSet_ = nullptr;
    bool active_ = false;
    ULONG requested100ns_ = 0;
};
