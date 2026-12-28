// End-to-end test: ask the Windows Shell for a thumbnail of a .dxf/.dwg file.
#include <windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <propsys.h>
#include <commctrl.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static bool SaveHBitmapBmp(HBITMAP hbm, const wchar_t* path) {
    if (!hbm) return false;
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm)) return false;
    const int w = bm.bmWidth, h = bm.bmHeight;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
    HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, hbm, 0, static_cast<UINT>(h), pixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines == 0) return false;

    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(bfh) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + static_cast<DWORD>(pixels.size());
    BITMAPINFOHEADER bih = bmi.bmiHeader;
    bih.biHeight = h;  // bottom-up for BMP file
    std::vector<std::uint8_t> bottomUp(pixels.size());
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::copy(pixels.begin() + static_cast<std::ptrdiff_t>((h - 1 - y) * stride),
                  pixels.begin() + static_cast<std::ptrdiff_t>((h - y) * stride),
                  bottomUp.begin() + static_cast<std::ptrdiff_t>(y * stride));
    }
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(f, &bfh, sizeof(bfh), &written, nullptr);
    WriteFile(f, &bih, sizeof(bih), &written, nullptr);
    WriteFile(f, bottomUp.data(), static_cast<DWORD>(bottomUp.size()), &written, nullptr);
    CloseHandle(f);
    return true;
}

static const CLSID kThumbClsid = {
    0x5da52d20, 0xc3b3, 0x4bb5, {0x8b, 0x04, 0xaf, 0xf5, 0xc1, 0x7f, 0xe3, 0x15}};
static const IID kIID_ThumbProvider = {
    0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
static const IID kIID_InitFile = {
    0xb7d14566, 0x0509, 0x4cce, {0xa7, 0x1f, 0x0a, 0x55, 0x42, 0x33, 0xbd, 0x9b}};

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: test_shell <file> <out.bmp> [size] [--direct] [--stream]\n");
        return 2;
    }
    const bool direct = (argc >= 5 && wcscmp(argv[4], L"--direct") == 0) ||
                        (argc >= 6 && wcscmp(argv[5], L"--direct") == 0);
    const int size = argc >= 4 ? _wtoi(argv[3]) : 256;
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const ULONGLONG t0 = GetTickCount64();
    HBITMAP hbm = nullptr;
    HRESULT hr = E_FAIL;

    if (direct) {
        IThumbnailProvider* tp = nullptr;
        hr = CoCreateInstance(kThumbClsid, nullptr, CLSCTX_INPROC_SERVER, kIID_ThumbProvider,
                              reinterpret_cast<void**>(&tp));
        std::printf("CoCreateInstance hr=0x%08lX\n", static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr) && tp) {
            IInitializeWithFile* iwf = nullptr;
            HRESULT hri = tp->QueryInterface(kIID_InitFile, reinterpret_cast<void**>(&iwf));
            std::printf("QI IInitializeWithFile hr=0x%08lX\n", static_cast<unsigned long>(hri));
            if (SUCCEEDED(hri) && iwf) {
                hri = iwf->Initialize(argv[1], STGM_READ);
                std::printf("Initialize(file) hr=0x%08lX\n", static_cast<unsigned long>(hri));
                iwf->Release();
                if (SUCCEEDED(hri)) {
                    WTS_ALPHATYPE at = WTSAT_UNKNOWN;
                    hr = tp->GetThumbnail(static_cast<UINT>(size), &hbm, &at);
                    std::printf("GetThumbnail hr=0x%08lX hbm=%p alpha=%d\n",
                                static_cast<unsigned long>(hr), reinterpret_cast<void*>(hbm),
                                static_cast<int>(at));
                }
            }
            tp->Release();
        }
    } else {
        IShellItemImageFactory* factory = nullptr;
        hr = SHCreateItemFromParsingName(argv[1], nullptr, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr) && factory) {
            SIZE sz{size, size};
            hr = factory->GetImage(sz, SIIGBF_THUMBNAILONLY, &hbm);
            factory->Release();
        }
    }
    const ULONGLONG dt = GetTickCount64() - t0;
    std::printf("mode=%s hr=0x%08lX elapsed_ms=%llu bitmap=%dx%d\n",
                direct ? "direct" : "shell", static_cast<unsigned long>(hr),
                static_cast<unsigned long long>(dt), hbm ? 1 : 0, hbm ? 1 : 0);
    int rc = 1;
    if (SUCCEEDED(hr) && hbm) {
        BITMAP bm{};
        GetObjectW(hbm, sizeof(bm), &bm);
        std::printf("hbm=%dx%d bpp=%d saved=%d\n", bm.bmWidth, bm.bmHeight, bm.bmBitsPixel,
                    SaveHBitmapBmp(hbm, argv[2]) ? 1 : 0);
        DeleteObject(hbm);
        rc = 0;
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return rc;
}