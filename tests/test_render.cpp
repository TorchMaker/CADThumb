// Development harness: parse a DXF/DWG file and render it to PNG.
#include <windows.h>

#include <cstdio>
#include <cwctype>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "cad_document.h"
#include "cad_render.h"

static bool ReadAll(const wchar_t* path, std::vector<std::uint8_t>& out) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0 || li.QuadPart > 128LL * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<std::size_t>(li.QuadPart));
    DWORD read = 0;
    const BOOL ok = out.empty() || ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
    CloseHandle(h);
    return ok && read == out.size();
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: test_render <input.dxf|dwg> <out.png> [size]\n");
        return 2;
    }
    const int size = argc >= 4 ? _wtoi(argv[3]) : 256;
    std::vector<std::uint8_t> data;
    if (!ReadAll(argv[1], data)) {
        std::fwprintf(stderr, L"cannot read input\n");
        return 3;
    }
    std::wstring ws(argv[1]);
    bool preferDwg = ws.size() >= 4;
    if (preferDwg) {
        std::wstring ext = ws.substr(ws.size() - 4);
        for (auto& c : ext) c = static_cast<wchar_t>(towlower(c));
        preferDwg = ext == L".dwg";
    }
    LARGE_INTEGER t0{}, t1{}, t2{};
    QueryPerformanceCounter(&t0);
    cad::Document doc;
    const bool ok = cad::ParseCad(data.data(), data.size(), preferDwg, doc);
    QueryPerformanceCounter(&t1);
    const bool rendered = ok && cad::RenderThumbnailPng(doc, size, argv[2]);
    QueryPerformanceCounter(&t2);
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    auto ms = [&](LARGE_INTEGER a, LARGE_INTEGER b) {
        return 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(freq.QuadPart);
    };
    std::printf("parse=%d ok=%d format=%s version=%s model=%zu paper=%zu blocks=%zu layers=%zu truncated=%d render=%d size=%d parse_ms=%.1f render_ms=%.1f\n",
                ok ? 1 : 0, doc.parseOk ? 1 : 0, doc.format.c_str(), doc.version.c_str(),
                doc.model.size(), doc.paper.size(), doc.blocks.size(), doc.layers.size(),
                doc.truncated ? 1 : 0, rendered ? 1 : 0, size, ms(t0, t1), ms(t1, t2));
    return rendered ? 0 : 1;
}