#include <windows.h>
#include <cstdio>
#include <fstream>
#include <vector>
#include <string>
#include "libdwgr.h"
#include "tests/fuzz/fuzz_null_interface.h"

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    FuzzNullInterface iface;
    dwgRW r("");
    bool ok = r.readBuffer(data.data(), data.size(), &iface, true);
    const auto d = r.getLastDiagnostic();
    std::printf("ok=%d err=%d diag_failed=%d phase=%d cause=%d code=%s msg=%s offset=%llu hasOffset=%d\n",
                ok ? 1 : 0, (int)r.getError(), d.failed() ? 1 : 0, (int)d.phase, (int)d.cause,
                d.code.c_str(), d.message.c_str(), (unsigned long long)d.offset, d.hasOffset ? 1 : 0);
    return 0;
}