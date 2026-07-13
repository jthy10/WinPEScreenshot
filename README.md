# WinPEScreenshot

A tiny, dependency-free command-line utility for capturing a screenshot of the current display while running inside **Windows PE (Preinstallation Environment)**.

## Why

Windows PE is a minimal boot environment used for OS deployment, imaging, and repair — it doesn't include the Snipping Tool, Print Screen clipboard support, or any of the usual Windows screenshot tooling. When you're debugging a boot script, an unattended install sequence, or a driver issue that only shows up in PE, there's normally no easy way to capture what's on screen.

WinPEScreenshot fills that gap: a single small `.exe` that can be dropped into a WinPE image (or run from a USB stick) to grab the full screen and save it as a `.bmp` file, with no external dependencies beyond what PE already ships.

## Features

- Captures the full screen via the Win32 GDI API (`BitBlt` / `GetDIBits`)
- Writes a standard, uncompressed 24-bit BMP file — viewable anywhere, no codecs required
- Auto-generates a timestamped filename (`YYYYMMDD_HHMMSS.bmp`) and default output folder (`D:\Screenshots\`) so repeated captures never overwrite each other
- Optional explicit output path if you want to control where the file goes
- Does not capture the console/command window it was launched from
- Single static executable — no runtime, no installer, easy to add to a PE boot image

## Usage

```
WinPEScreenshot.exe
```
Saves a timestamped screenshot to `D:\Screenshots\` (the folder is created automatically if it doesn't exist).

```
WinPEScreenshot.exe D:\myshot.bmp
```
Saves the screenshot to the given path instead.

## Building

The utility is a single C++ source file (`WinPEScreenshot.cpp`) using only the Win32 API, so it can be compiled with the standard tools available in the Windows SDK / WDK (which are typically already on hand when building or customizing a WinPE image):

```
cl /EHsc WinPEScreenshot.cpp /link user32.lib gdi32.lib
```

A prebuilt `WinPEScreenshot.exe` is also available on the [Releases](../../releases) page if you'd rather not compile it yourself.

Copy the resulting `.exe` into your WinPE image (e.g. under `Windows\System32` or alongside your boot scripts) using DISM, or run it directly from removable media while booted into PE.

## Exit codes

| Code | Meaning                          |
|------|-----------------------------------|
| 0    | Success                           |
| 1    | Screen capture (`BitBlt`) failed  |
| 2    | Pixel readback (`GetDIBits`) failed |
| 3    | Could not create/open output file |

## License

MIT
