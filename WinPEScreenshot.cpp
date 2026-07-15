// Jake Thygeson jrtiv.com
// WinPEScreenshot.cpp - WinPE-friendly screenshot utility
// Captures the primary display to an uncompressed 24-bit BMP using only
// GDI + user32/kernel32, so it runs in stock WinPE. Run with --help for usage.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_VERSION L"1.1.0"

// Exit codes (documented in README.md):
//   0  success
//   1  screen capture (BitBlt) failed
//   2  pixel readback (GetDIBits) failed
//   3  could not create/write output file
//   4  no writable output location found
//   5  bad arguments / hotkey registration failed

#pragma pack(push,1)
struct BMPFILEHEADER {
    WORD  bfType;
    DWORD bfSize;
    WORD  bfReserved1;
    WORD  bfReserved2;
    DWORD bfOffBits;
};
#pragma pack(pop)

static void PrintWinError(const wchar_t* what)
{
    DWORD err = GetLastError();
    wchar_t msg[512] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, err, 0, msg, 512, NULL);
    size_t len = wcslen(msg);
    while (len && (msg[len - 1] == L'\r' || msg[len - 1] == L'\n')) msg[--len] = 0;
    fwprintf(stderr, L"%ls failed - error %lu: %ls\n", what, (unsigned long)err, msg);
}

// Create any missing directories leading up to 'path' (the last component is
// treated as a filename unless the path ends with a slash). Understands drive
// roots (C:\) and UNC shares (\\server\share\) and skips past them.
static void EnsureParentDirs(const wchar_t* path)
{
    wchar_t buf[MAX_PATH];
    lstrcpynW(buf, path, MAX_PATH);
    for (wchar_t* q = buf; *q; q++)
        if (*q == L'/') *q = L'\\';

    wchar_t* p = buf;
    if (buf[0] == L'\\' && buf[1] == L'\\') {
        p = wcschr(buf + 2, L'\\');          // past \\server
        if (!p) return;
        p = wcschr(p + 1, L'\\');            // past \\server\share
        if (!p) return;
        p++;
    } else if (buf[0] && buf[1] == L':' && buf[2] == L'\\') {
        p = buf + 3;                         // past the C:\ drive prefix
    }

    for (; *p; p++) {
        if (*p == L'\\') {
            *p = 0;
            CreateDirectoryW(buf, NULL);
            *p = L'\\';
        }
    }
}

// True if dir exists (created here if needed) and a file can be created in it.
static bool EnsureWritableDir(const wchar_t* dir)
{
    CreateDirectoryW(dir, NULL);             // fine if it already exists
    DWORD attrs = GetFileAttributesW(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        return false;

    wchar_t probe[MAX_PATH];
    swprintf(probe, MAX_PATH, L"%ls\\.wpess_probe", dir);
    HANDLE h = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

// Pick where screenshots go when no path is given:
//   1. Screenshots\ next to this .exe (usually the USB stick it ran from)
//   2. <letter>:\Screenshots on the first writable fixed/removable volume
//   3. X:\Screenshots (the WinPE RAM disk - contents are lost on reboot)
static bool ResolveDefaultDir(wchar_t* dir)
{
    wchar_t exe[MAX_PATH];
    if (GetModuleFileNameW(NULL, exe, MAX_PATH)) {
        wchar_t* slash = wcsrchr(exe, L'\\');
        if (slash) {
            *slash = 0;
            swprintf(dir, MAX_PATH, L"%ls\\Screenshots", exe);
            if (EnsureWritableDir(dir)) return true;
        }
    }

    DWORD drives = GetLogicalDrives();
    for (int i = 2; i < 26; i++) {           // skip A: and B:
        if (i == L'X' - L'A') continue;      // X: is the last resort below
        if (!(drives & (1u << i))) continue;
        wchar_t root[] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        UINT type = GetDriveTypeW(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        swprintf(dir, MAX_PATH, L"%lc:\\Screenshots", (wchar_t)(L'A' + i));
        if (EnsureWritableDir(dir)) return true;
    }

    swprintf(dir, MAX_PATH, L"X:\\Screenshots");
    return EnsureWritableDir(dir);
}

// Build "<dir>\YYYYMMDD_HHMMSS.bmp", appending _2, _3, ... if it already
// exists (hotkey mode can capture more than once per second).
static void TimestampedPath(const wchar_t* dir, wchar_t* out, size_t cch)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    swprintf(out, cch, L"%ls\\%04u%02u%02u_%02u%02u%02u.bmp",
             dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    for (int n = 2; GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES && n < 100; n++) {
        swprintf(out, cch, L"%ls\\%04u%02u%02u_%02u%02u%02u_%d.bmp",
                 dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, n);
    }
}

// Hide our console window so it stays out of the shot; returns the window to
// restore, or NULL. Under ConPTY hosts on full Windows (Windows Terminal,
// VS Code) GetConsoleWindow() returns a hidden pseudo-window, so this is a
// harmless no-op there; in WinPE the console is classic conhost and this works.
static HWND HideConsole()
{
    HWND con = GetConsoleWindow();
    if (con && IsWindowVisible(con)) {
        ShowWindow(con, SW_HIDE);
        Sleep(250);                          // let the desktop repaint underneath
        return con;
    }
    return NULL;
}

static void RestoreConsole(HWND con)
{
    if (con) ShowWindow(con, SW_SHOWNA);
}

// Capture the primary display into a 24-bit BMP at 'out'.
static int CaptureToFile(const wchar_t* out)
{
    int rc = 0;
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);

    HDC screen = GetDC(NULL);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);

    BOOL blitted = BitBlt(mem, 0, 0, w, h, screen, 0, 0, SRCCOPY);

    // GetDIBits requires that the bitmap is not selected into a DC.
    SelectObject(mem, old);

    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = w;
    bi.biHeight = -h;                        // top-down rows
    bi.biPlanes = 1;
    bi.biBitCount = 24;
    bi.biCompression = BI_RGB;

    int stride = ((w * 3 + 3) & ~3);
    DWORD imgSize = (DWORD)stride * (DWORD)h;
    BYTE* pixels = NULL;

    if (!blitted) {
        PrintWinError(L"BitBlt (screen capture)");
        rc = 1;
    } else {
        pixels = new BYTE[imgSize];
        if (!GetDIBits(screen, bmp, 0, h, pixels, (BITMAPINFO*)&bi, DIB_RGB_COLORS)) {
            PrintWinError(L"GetDIBits (pixel readback)");
            rc = 2;
        }
    }

    if (rc == 0) {
        EnsureParentDirs(out);
        HANDLE f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            PrintWinError(L"Creating output file");
            fwprintf(stderr, L"  path: %ls\n", out);
            rc = 3;
        } else {
            BMPFILEHEADER bf = {};
            bf.bfType = 0x4D42;
            bf.bfOffBits = sizeof(BMPFILEHEADER) + sizeof(BITMAPINFOHEADER);
            bf.bfSize = bf.bfOffBits + imgSize;

            DWORD written;
            BOOL okW = WriteFile(f, &bf, sizeof(bf), &written, NULL)
                    && WriteFile(f, &bi, sizeof(bi), &written, NULL)
                    && WriteFile(f, pixels, imgSize, &written, NULL);
            if (!okW) {
                PrintWinError(L"Writing output file");
                rc = 3;
            }
            CloseHandle(f);
        }
    }

    delete[] pixels;
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);

    if (rc == 0) wprintf(L"Saved: %ls\n", out);
    return rc;
}

// In WinPE plain PrintScreen is free to use. On full Windows 11 the key is
// bound to Snipping Tool unless explicitly disabled - a low-level hook eats
// the key before registered hotkeys ever see it, even though RegisterHotKey
// succeeds - so Ctrl+PrintScreen is the reliable choice there.
static bool PlainPrintScreenAvailable()
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\MiniNT", 0,
                      KEY_READ, &k) == ERROR_SUCCESS) {
        RegCloseKey(k);
        return true;                         // running in WinPE
    }
    DWORD val = 0, cb = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard",
                     L"PrintScreenKeyForSnippingEnabled", RRF_RT_REG_DWORD,
                     NULL, &val, &cb) == ERROR_SUCCESS && val == 0)
        return true;                         // snipping binding explicitly off
    return false;                            // absent means ON in recent Win11
}

// Stay resident and capture on PrintScreen (Ctrl+PrintScreen where plain
// PrintScreen is taken by the OS or another program).
static int HotkeyLoop(const wchar_t* dir)
{
    UINT mods = PlainPrintScreenAvailable() ? 0 : MOD_CONTROL;
    if (!RegisterHotKey(NULL, 1, mods, VK_SNAPSHOT)) {
        mods = mods ? 0 : MOD_CONTROL;       // try the other combination
        if (!RegisterHotKey(NULL, 1, mods, VK_SNAPSHOT)) {
            PrintWinError(L"RegisterHotKey (PrintScreen)");
            return 5;
        }
    }
    wprintf(L"Hotkey mode: press %lsPrintScreen to capture, Ctrl+C to quit.\n",
            mods ? L"Ctrl+" : L"");
    wprintf(L"Saving to: %ls\n", dir);
    fflush(stdout);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_HOTKEY) {
            wchar_t out[MAX_PATH];
            TimestampedPath(dir, out, MAX_PATH);
            HWND con = HideConsole();
            CaptureToFile(out);              // keep running even if one shot fails
            RestoreConsole(con);
            fflush(stdout);
        }
    }
    UnregisterHotKey(NULL, 1);
    return 0;
}

static void PrintHelp()
{
    wprintf(
L"WinPEScreenshot " APP_VERSION L" - screenshot utility for Windows PE\n"
L"\n"
L"Usage:\n"
L"  WinPEScreenshot.exe [options] [outfile.bmp | outdir]\n"
L"\n"
L"With no path, saves a timestamped .bmp to the first writable location:\n"
L"  1. Screenshots\\ next to WinPEScreenshot.exe\n"
L"  2. <drive>:\\Screenshots on the first writable volume\n"
L"  3. X:\\Screenshots (WinPE RAM disk - lost on reboot)\n"
L"\n"
L"Options:\n"
L"  -d, --delay <sec>   Wait <sec> seconds before capturing\n"
L"  -k, --hotkey        Stay resident; capture on PrintScreen, Ctrl+C quits\n"
L"  -h, -?, --help      Show this help\n"
L"      --version       Show version\n"
L"\n"
L"Paths may be UNC (e.g. \\\\server\\logs$\\pe.bmp). Missing directories are\n"
L"created automatically. If the path is an existing directory (or ends with\n"
L"a backslash), a timestamped file is written inside it.\n"
L"\n"
L"The console window is hidden while the shot is taken, so it does not\n"
L"appear in the capture.\n"
L"\n"
L"Examples:\n"
L"  WinPEScreenshot.exe\n"
L"  WinPEScreenshot.exe D:\\myshot.bmp\n"
L"  WinPEScreenshot.exe -d 5 \\\\server\\logs$\\setup.bmp\n"
L"  WinPEScreenshot.exe -k E:\\Screenshots\\\n");
}

int wmain(int argc, wchar_t* argv[])
{
    SetProcessDPIAware();                    // capture native resolution on scaled displays

    int delay = 0;
    bool hotkey = false;
    const wchar_t* target = NULL;

    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"-h") || !wcscmp(argv[i], L"-?") || !wcscmp(argv[i], L"--help")) {
            PrintHelp();
            return 0;
        }
        if (!wcscmp(argv[i], L"--version")) {
            wprintf(L"WinPEScreenshot " APP_VERSION L"\n");
            return 0;
        }
        if (!wcscmp(argv[i], L"-d") || !wcscmp(argv[i], L"--delay")) {
            if (i + 1 >= argc) {
                fwprintf(stderr, L"%ls needs a number of seconds (see --help)\n", argv[i]);
                return 5;
            }
            delay = _wtoi(argv[++i]);
            if (delay < 0) delay = 0;
            continue;
        }
        if (!wcscmp(argv[i], L"-k") || !wcscmp(argv[i], L"--hotkey")) {
            hotkey = true;
            continue;
        }
        if (argv[i][0] == L'-') {
            fwprintf(stderr, L"Unknown option: %ls (see --help)\n", argv[i]);
            return 5;
        }
        target = argv[i];
    }

    bool targetIsDir = false;
    if (target) {
        size_t len = wcslen(target);
        DWORD attrs = GetFileAttributesW(target);
        targetIsDir = (len && (target[len - 1] == L'\\' || target[len - 1] == L'/')) ||
                      (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY));
    }

    if (hotkey && target && !targetIsDir) {
        fwprintf(stderr, L"Hotkey mode takes an output directory, not a file (see --help)\n");
        return 5;
    }

    wchar_t dir[MAX_PATH];
    if (target && targetIsDir) {
        lstrcpynW(dir, target, MAX_PATH);
        size_t len = wcslen(dir);
        while (len && (dir[len - 1] == L'\\' || dir[len - 1] == L'/')) dir[--len] = 0;
        wchar_t withSlash[MAX_PATH];
        swprintf(withSlash, MAX_PATH, L"%ls\\", dir);
        EnsureParentDirs(withSlash);
        if (!EnsureWritableDir(dir)) {
            PrintWinError(L"Opening output directory");
            fwprintf(stderr, L"  path: %ls\n", dir);
            return 4;
        }
    } else if (!target) {
        if (!ResolveDefaultDir(dir)) {
            fwprintf(stderr, L"No writable location for screenshots was found.\n"
                             L"Pass an output path explicitly (see --help).\n");
            return 4;
        }
    }

    if (hotkey) return HotkeyLoop(dir);

    wchar_t out[MAX_PATH];
    if (target && !targetIsDir) {
        lstrcpynW(out, target, MAX_PATH);
    } else {
        TimestampedPath(dir, out, MAX_PATH);
    }

    if (delay > 0) {
        wprintf(L"Capturing in %d second(s)...\n", delay);
        fflush(stdout);
        Sleep((DWORD)delay * 1000);
    }

    HWND con = HideConsole();
    int rc = CaptureToFile(out);
    RestoreConsole(con);
    return rc;
}
