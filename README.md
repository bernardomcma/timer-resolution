# Timer Resolution

A lightweight, zero-dependency Windows utility written in C++ (Win32 + GDI+) to lower the Windows system timer resolution down to `0.5000 ms` (`2000 Hz`) for reduced scheduling jitter, smoother frame pacing, and lower peripheral/timer latency.

Designed with a minimal matte-black and crimson UI.

## Features

- **Native NT Timer API (`ntdll.dll`)**: Uses `NtQueryTimerResolution` and `NtSetTimerResolution` directly to query hardware min/max limits and lock the timer to `0.5000 ms` (or any custom value).
- **Windows 11 Power Throttling Bypass**: Calls `SetProcessInformation` (`ProcessPowerThrottling`) to disable `PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION`, keeping the timer active even when minimized to the system tray.
- **Windows 11 Global Mode Toggle**: Detects and toggles `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\kernel\GlobalTimerResolutionRequests` (with UAC elevation) so `0.5 ms` applies globally across all games and processes after a reboot.
- **Built-in `Sleep(1)` Jitter Test**: Measures actual `Sleep(1)` elapsed time using `QueryPerformanceCounter` so you can verify the difference between default (`~13–15 ms`) and active (`~1.0–1.5 ms`).
- **System Tray & Auto-Start**: Minimize to tray with live status icon/tooltip, quick preset context menu, single-instance guard, and optional startup with Windows (`--apply --minimized`).
- **Zero Dependencies**: Compiles into a single static standalone `.exe` (~820 KB).

## Build from Source

Requires **MinGW-w64 (`g++`)** with C++17 support:

```bat
build.bat
```

Output: `build\TimerResolution.exe`

## CLI Flags

| Flag | Description |
| :--- | :--- |
| `--apply` | Automatically set Maximum timer resolution on launch |
| `--minimized` | Start hidden in the system tray |
| `--res <ms>` | Request a specific resolution in milliseconds (e.g. `--res 0.5`) |

## Project Structure

```text
timer-resolution/
├── src/
│   ├── main.cpp        # Win32 + GDI+ UI, system tray, CLI handling
│   ├── timer_api.hpp   # TimerController interface
│   └── timer_api.cpp   # ntdll.dll, PowerThrottling, QPC & Registry helpers
├── build.bat           # MinGW-w64 static build script
└── README.md
```

## License

MIT
