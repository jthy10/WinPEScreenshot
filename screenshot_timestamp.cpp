// Jake Thygeson 7/13/2026 jrtiv.com
// screenshot.cpp - WinPE-friendly screenshot utility
// Saves a BMP with a timestamp to D:\Screenshots\ by default.
// Will not capture command line window when taking a screenshot.
// Usage:
//   screenshot.exe
//   screenshot.exe D:\myshot.bmp

#include <windows.h>
#include <stdio.h>

#pragma pack(push,1)
struct BMPFILEHEADER {
    WORD  bfType;
    DWORD bfSize;
    WORD  bfReserved1;
    WORD  bfReserved2;
    DWORD bfOffBits;
};
#pragma pack(pop)

int wmain(int argc, wchar_t* argv[])
{
    wchar_t out[MAX_PATH];

    if (argc > 1) {
        lstrcpynW(out, argv[1], MAX_PATH);
    } else {
        CreateDirectoryW(L"D:\\Screenshots", NULL);

        SYSTEMTIME st;
        GetLocalTime(&st);

        swprintf(
            out,
            MAX_PATH,
            L"D:\\Screenshots\\%04d%02d%02d_%02d%02d%02d.bmp",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond
        );
    }

    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);

    HDC screen = GetDC(NULL);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    SelectObject(mem, bmp);

    if (!BitBlt(mem,0,0,w,h,screen,0,0,SRCCOPY)) return 1;

    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = w;
    bi.biHeight = -h;
    bi.biPlanes = 1;
    bi.biBitCount = 24;
    bi.biCompression = BI_RGB;

    int stride = ((w * 3 + 3) & ~3);
    DWORD imgSize = stride * h;
    BYTE* pixels = new BYTE[imgSize];

    if (!GetDIBits(screen,bmp,0,h,pixels,(BITMAPINFO*)&bi,DIB_RGB_COLORS))
        return 2;

    HANDLE f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 3;

    BMPFILEHEADER bf = {};
    bf.bfType = 0x4D42;
    bf.bfOffBits = sizeof(BMPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bf.bfSize = bf.bfOffBits + imgSize;

    DWORD written;
    WriteFile(f, &bf, sizeof(bf), &written, NULL);
    WriteFile(f, &bi, sizeof(bi), &written, NULL);
    WriteFile(f, pixels, imgSize, &written, NULL);

    CloseHandle(f);

    delete[] pixels;
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);

    wprintf(L"Saved: %ls\n", out);
    return 0;
}
