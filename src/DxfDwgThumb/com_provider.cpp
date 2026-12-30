// SPDX-License-Identifier: GPL-2.0-or-later
// COM thumbnail handler for .dxf / .dwg / .stl / .step / .stp files (per-user registration).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <propsys.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <new>
#include <string>
#include <vector>

#include "cad_document.h"
#include "cad_render.h"
#include "model_document.h"
#include "model_render.h"

HINSTANCE g_hInst = nullptr;

namespace {

const wchar_t* const kClsidStr = L"{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}";
const wchar_t* const kThumbShellEx = L"{E357FCCD-A995-4576-B01F-234630154E96}";
const wchar_t* const kCacheVersion = L"v3";
const wchar_t* const kBackupKey = L"Software\\DxfDwgThumb\\Backup";
const wchar_t* const kClsidKey = L"Software\\Classes\\CLSID\\{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}";
const wchar_t* const kClsidInprocKey =
    L"Software\\Classes\\CLSID\\{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}\\InprocServer32";

const GUID kCLSID_Thumb = {
    0x5da52d20, 0xc3b3, 0x4bb5, {0x8b, 0x04, 0xaf, 0xf5, 0xc1, 0x7f, 0xe3, 0x15}};
const GUID kIID_ThumbProvider = {
    0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
const GUID kIID_InitStream = {
    0xb824b49d, 0x22ac, 0x4161, {0xac, 0x8a, 0x99, 0x16, 0xe8, 0xfa, 0x3f, 0x7f}};
const GUID kIID_InitFile = {
    0xb7d14566, 0x0509, 0x4cce, {0xa7, 0x1f, 0x0a, 0x55, 0x42, 0x33, 0xbd, 0x9b}};
const GUID kIID_InitItem = {
    0x7f73be3f, 0xfb79, 0x493c, {0xa6, 0xc7, 0x7e, 0xe1, 0x4e, 0x24, 0x58, 0x41}};

constexpr std::uint64_t kMaxFileBytes = 128ull * 1024ull * 1024ull;

volatile LONG g_cDllRefs = 0;

void LockModule() { InterlockedIncrement(&g_cDllRefs); }
void UnlockModule() { InterlockedDecrement(&g_cDllRefs); }

// ----------------------------- small helpers -------------------------------

inline std::uint64_t FnvUpdate(std::uint64_t h, const void* data, std::size_t len) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::wstring LowerAscii(std::wstring s) {
    for (wchar_t& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::wstring ModulePath() {
    wchar_t buf[4096];
    const DWORD n = GetModuleFileNameW(g_hInst, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return std::wstring();
    return std::wstring(buf, n);
}

bool ReadWholeFile(const std::wstring& path, std::vector<std::uint8_t>& out,
                   std::uint64_t* mtime, std::uint64_t* fsize) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0 ||
        static_cast<std::uint64_t>(li.QuadPart) > kMaxFileBytes) {
        CloseHandle(h);
        return false;
    }
    FILETIME ft{};
    GetFileTime(h, nullptr, nullptr, &ft);
    out.resize(static_cast<std::size_t>(li.QuadPart));
    std::size_t done = 0;
    bool ok = true;
    while (done < out.size()) {
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(out.size() - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, out.data() + done, want, &got, nullptr)) {
            ok = false;
            break;
        }
        if (got == 0) {
            ok = false;
            break;
        }
        done += got;
    }
    CloseHandle(h);
    if (!ok) {
        out.clear();
        return false;
    }
    out.resize(done);
    if (mtime) {
        *mtime = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    }
    if (fsize) *fsize = static_cast<std::uint64_t>(done);
    return true;
}

bool IsDwgExtension(const std::wstring& path) {
    if (path.size() < 4) return false;
    std::wstring ext = LowerAscii(path.substr(path.size() - 4));
    return ext == L".dwg";
}

enum class ModelKind { None, Stl, Step };

ModelKind ModelKindForPath(const std::wstring& path) {
    const std::size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return ModelKind::None;
    const std::wstring ext = LowerAscii(path.substr(dot));
    if (ext == L".stl") return ModelKind::Stl;
    if (ext == L".step" || ext == L".stp") return ModelKind::Step;
    return ModelKind::None;
}

// ----------------------------- registry utils ------------------------------

bool RegGetString(HKEY root, const wchar_t* subkey, const wchar_t* valueName,
                  std::wstring* out, DWORD* typeOut, bool* existsOut) {
    if (existsOut) *existsOut = false;
    if (typeOut) *typeOut = REG_NONE;
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    LONG rc = RegQueryValueExW(hk, valueName, nullptr, &type, nullptr, &size);
    if (rc != ERROR_SUCCESS) {
        RegCloseKey(hk);
        return false;
    }
    if (existsOut) *existsOut = true;
    if (typeOut) *typeOut = type;
    if ((type == REG_SZ || type == REG_EXPAND_SZ) && size >= sizeof(wchar_t)) {
        std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, L'\0');
        DWORD cb = size;
        if (RegQueryValueExW(hk, valueName, nullptr, &type,
                             reinterpret_cast<BYTE*>(buf.data()), &cb) == ERROR_SUCCESS) {
            if (out) out->assign(buf.data());
        }
    }
    RegCloseKey(hk);
    return true;
}

bool RegSetString(HKEY root, const wchar_t* subkey, const wchar_t* valueName,
                  const std::wstring& value, DWORD type = REG_SZ) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD cb = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LONG rc = RegSetValueExW(hk, valueName, 0, type,
                                   reinterpret_cast<const BYTE*>(value.c_str()), cb);
    RegCloseKey(hk);
    return rc == ERROR_SUCCESS;
}

bool RegSetDword(HKEY root, const wchar_t* subkey, const wchar_t* valueName, DWORD value) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const LONG rc = RegSetValueExW(hk, valueName, 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(hk);
    return rc == ERROR_SUCCESS;
}

bool RegGetDword(HKEY root, const wchar_t* subkey, const wchar_t* valueName, DWORD* out) {
    DWORD type = 0, value = 0, cb = sizeof(value);
    if (RegGetValueW(root, subkey, valueName, RRF_RT_REG_DWORD, &type, &value, &cb) !=
        ERROR_SUCCESS) {
        return false;
    }
    if (out) *out = value;
    return true;
}

void DeleteSubKeys(HKEY hk) {
    for (;;) {
        wchar_t name[512];
        DWORD len = static_cast<DWORD>(std::size(name));
        const LONG rc = RegEnumKeyExW(hk, 0, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (rc != ERROR_SUCCESS) break;
        HKEY child = nullptr;
        if (RegOpenKeyExW(hk, name, 0, KEY_ALL_ACCESS, &child) != ERROR_SUCCESS) break;
        DeleteSubKeys(child);
        RegCloseKey(child);
        if (RegDeleteKeyW(hk, name) != ERROR_SUCCESS) break;
    }
}

void DeleteTree(HKEY root, const wchar_t* subkey) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_ALL_ACCESS, &hk) != ERROR_SUCCESS) return;
    DeleteSubKeys(hk);
    RegCloseKey(hk);
    RegDeleteKeyW(root, subkey);
}

std::wstring ExtShellExKey(const wchar_t* ext) {
    return std::wstring(L"Software\\Classes\\") + ext + L"\\ShellEx\\" + kThumbShellEx;
}

void BackupExistingHandler(const wchar_t* ext, const wchar_t* prefix) {
    const std::wstring key = ExtShellExKey(ext);
    std::wstring prev;
    DWORD type = 0;
    bool exists = false;
    RegGetString(HKEY_CURRENT_USER, key.c_str(), nullptr, &prev, &type, &exists);
    const bool usable = exists && (type == REG_SZ || type == REG_EXPAND_SZ);
    RegSetDword(HKEY_CURRENT_USER, kBackupKey, (std::wstring(prefix) + L"_had").c_str(),
                usable ? 1u : 0u);
    RegSetDword(HKEY_CURRENT_USER, kBackupKey, (std::wstring(prefix) + L"_type").c_str(),
                type);
    RegSetString(HKEY_CURRENT_USER, kBackupKey, (std::wstring(prefix) + L"_prev").c_str(),
                 usable ? prev : std::wstring(), type == REG_EXPAND_SZ ? REG_EXPAND_SZ : REG_SZ);
}

void RestoreExistingHandler(const wchar_t* ext, const wchar_t* prefix) {
    const std::wstring key = ExtShellExKey(ext);
    std::wstring current;
    DWORD curType = 0;
    bool curExists = false;
    RegGetString(HKEY_CURRENT_USER, key.c_str(), nullptr, &current, &curType, &curExists);
    // Only touch the value if it is still ours; never overwrite a handler that
    // the user installed after us.
    if (!curExists || _wcsicmp(current.c_str(), kClsidStr) != 0) return;

    DWORD had = 0;
    const std::wstring hadName = std::wstring(prefix) + L"_had";
    RegGetDword(HKEY_CURRENT_USER, kBackupKey, hadName.c_str(), &had);
    if (had) {
        std::wstring prev;
        DWORD prevType = REG_SZ;
        bool exists = false;
        RegGetString(HKEY_CURRENT_USER, kBackupKey,
                     (std::wstring(prefix) + L"_prev").c_str(), &prev, &prevType, &exists);
        RegGetDword(HKEY_CURRENT_USER, kBackupKey,
                    (std::wstring(prefix) + L"_type").c_str(), &prevType);
        if (prevType != REG_SZ && prevType != REG_EXPAND_SZ) prevType = REG_SZ;
        RegSetString(HKEY_CURRENT_USER, key.c_str(), nullptr, prev, prevType);
    } else {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &hk) ==
            ERROR_SUCCESS) {
            RegDeleteValueW(hk, nullptr);
            RegCloseKey(hk);
        }
        RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
    }
}

// ------------------------------ cache helpers ------------------------------

std::wstring CacheDir() {
    wchar_t buf[2048];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
    std::wstring base;
    if (n > 0 && n < std::size(buf)) {
        base.assign(buf, n);
    } else {
        n = GetTempPathW(static_cast<DWORD>(std::size(buf)), buf);
        if (n == 0 || n >= std::size(buf)) return std::wstring();
        base.assign(buf, n);
    }
    if (base.empty()) return std::wstring();
    if (base.back() != L'\\') base.push_back(L'\\');
    base += L"DxfDwgThumb\\cache";
    const int rc = SHCreateDirectoryExW(nullptr, base.c_str(), nullptr);
    if (rc != ERROR_SUCCESS && rc != ERROR_ALREADY_EXISTS && rc != ERROR_FILE_EXISTS) {
        return std::wstring();
    }
    return base;
}

void MaybePruneCache(const std::wstring& dir) {
    static std::atomic<ULONGLONG> lastPrune{0};
    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = lastPrune.load(std::memory_order_relaxed);
    if (prev != 0 && now - prev < 30ull * 60ull * 1000ull) return;
    if (!lastPrune.compare_exchange_strong(prev, now)) return;

    struct Entry {
        FILETIME ft;
        std::wstring name;
    };
    std::vector<Entry> files;
    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = dir + L"\\*.png";
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            files.push_back(Entry{fd.ftLastWriteTime, fd.cFileName});
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (files.empty()) return;

    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER nowU, ftU;
    nowU.LowPart = nowFt.dwLowDateTime;
    nowU.HighPart = nowFt.dwHighDateTime;

    auto ageDays = [&](const FILETIME& ft) -> ULONGLONG {
        ftU.LowPart = ft.dwLowDateTime;
        ftU.HighPart = ft.dwHighDateTime;
        if (ftU.QuadPart >= nowU.QuadPart) return 0;
        return (nowU.QuadPart - ftU.QuadPart) / (10000ull * 60ull * 60ull * 24ull);
    };
    auto erase = [&](const Entry& e) {
        DeleteFileW((dir + L"\\" + e.name).c_str());
    };

    if (files.size() > 4000) {
        std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) {
            return CompareFileTime(&a.ft, &b.ft) < 0;
        });
        const std::size_t drop = files.size() - 3000;
        for (std::size_t i = 0; i < drop; ++i) erase(files[i]);
        files.erase(files.begin(), files.begin() + static_cast<std::ptrdiff_t>(drop));
    }
    for (const auto& e : files) {
        if (ageDays(e.ft) > 75) erase(e);
    }
}

}  // namespace

// ----------------------------- thumbnail object ----------------------------

namespace {

class ThumbProvider final : public IThumbnailProvider,
                            public IInitializeWithStream,
                            public IInitializeWithFile,
                            public IInitializeWithItem {
public:
    ThumbProvider() { LockModule(); }
    ~ThumbProvider() { UnlockModule(); }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown)) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, kIID_ThumbProvider)) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, kIID_InitStream)) {
            *ppv = static_cast<IInitializeWithStream*>(this);
        } else if (IsEqualIID(riid, kIID_InitFile)) {
            *ppv = static_cast<IInitializeWithFile*>(this);
        } else if (IsEqualIID(riid, kIID_InitItem)) {
            *ppv = static_cast<IInitializeWithItem*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    // IInitializeWithStream
    HRESULT STDMETHODCALLTYPE Initialize(IStream* pStream, DWORD /*grfMode*/) override {
        if (!pStream) return E_INVALIDARG;
        streamBytes_.clear();
        hasStream_ = false;
        path_.clear();
        initialized_ = false;

        STATSTG st{};
        const bool haveStat = SUCCEEDED(pStream->Stat(&st, STATFLAG_DEFAULT));
        if (haveStat) {
            if (st.pwcsName && st.pwcsName[0]) {
                path_.assign(st.pwcsName);
            }
            if (st.cbSize.QuadPart > static_cast<ULONGLONG>(kMaxFileBytes)) {
                if (st.pwcsName) CoTaskMemFree(st.pwcsName);
                return E_FAIL;
            }
            if (st.cbSize.QuadPart > 0 && st.cbSize.QuadPart < kMaxFileBytes) {
                streamBytes_.reserve(static_cast<std::size_t>(st.cbSize.QuadPart));
            }
        }
        if (haveStat && st.pwcsName) CoTaskMemFree(st.pwcsName);

        std::uint8_t chunk[64 * 1024];
        for (;;) {
            ULONG got = 0;
            const HRESULT hr = pStream->Read(chunk, sizeof(chunk), &got);
            if (FAILED(hr)) {
                streamBytes_.clear();
                return hr;
            }
            if (got == 0) break;
            if (streamBytes_.size() + got > kMaxFileBytes) {
                streamBytes_.clear();
                return E_FAIL;
            }
            streamBytes_.insert(streamBytes_.end(), chunk, chunk + got);
            if (got < sizeof(chunk)) {
                if (hr == S_FALSE) break;
            }
        }
        if (streamBytes_.empty()) return E_FAIL;
        hasStream_ = true;
        initialized_ = true;
        return S_OK;
    }

    // IInitializeWithFile
    HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR pszFilePath, DWORD /*grfMode*/) override {
        if (!pszFilePath || !pszFilePath[0]) return E_INVALIDARG;
        streamBytes_.clear();
        hasStream_ = false;
        path_.assign(pszFilePath);
        initialized_ = true;
        return S_OK;
    }

    // IInitializeWithItem
    HRESULT STDMETHODCALLTYPE Initialize(IShellItem* psi, DWORD /*grfMode*/) override {
        if (!psi) return E_INVALIDARG;
        PWSTR psz = nullptr;
        const HRESULT hr = psi->GetDisplayName(SIGDN_FILESYSPATH, &psz);
        if (FAILED(hr)) return hr;
        if (!psz || !psz[0]) {
            if (psz) CoTaskMemFree(psz);
            return E_FAIL;
        }
        streamBytes_.clear();
        hasStream_ = false;
        path_.assign(psz);
        CoTaskMemFree(psz);
        initialized_ = true;
        return S_OK;
    }

    // IThumbnailProvider
    HRESULT STDMETHODCALLTYPE GetThumbnail(UINT cx, HBITMAP* phbmp,
                                           WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_POINTER;
        *phbmp = nullptr;
        *pdwAlpha = WTSAT_RGB;
        if (!initialized_) return E_FAIL;
        const int size = static_cast<int>(
            std::clamp<UINT>(cx == 0 ? 256u : cx, 16u, 1024u));
        if (!cad::InitGraphics()) return E_FAIL;

        std::vector<std::uint8_t> bytes;
        std::wstring path = path_;
        std::uint64_t mtime = 0, fsize = 0;
        bool haveFileMeta = false;
        if (hasStream_) {
            bytes = std::move(streamBytes_);
            streamBytes_.clear();
            hasStream_ = false;
            if (!path.empty()) {
                WIN32_FILE_ATTRIBUTE_DATA fad{};
                if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
                    fsize = (static_cast<std::uint64_t>(fad.nFileSizeHigh) << 32) |
                            fad.nFileSizeLow;
                    mtime = (static_cast<std::uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                            fad.ftLastWriteTime.dwLowDateTime;
                    haveFileMeta = true;
                }
            }
        } else if (!path.empty()) {
            if (!ReadWholeFile(path, bytes, &mtime, &fsize)) return E_FAIL;
            haveFileMeta = true;
        } else {
            return E_FAIL;
        }
        if (bytes.size() < 16) return E_FAIL;

        // Build a cache key (128 bits) from the file identity or content.
        std::uint64_t h1 = 1469598103934665603ull;
        std::uint64_t h2 = 0xcbf29ce484222325ull ^ 0x9e3779b97f4a7c15ull;
        auto feed = [&](const void* data, std::size_t len) {
            h1 = FnvUpdate(h1, data, len);
            h2 = FnvUpdate(h2, data, len);
            h2 ^= (h2 >> 29);
            h2 *= 0xbf58476d1ce4e5b9ull;
        };
        const wchar_t* ver = kCacheVersion;
        feed(ver, (std::wcslen(ver) + 1) * sizeof(wchar_t));
        const std::uint32_t sizeU = static_cast<std::uint32_t>(size);
        feed(&sizeU, sizeof(sizeU));
        const std::wstring lowerPath = LowerAscii(path);
        if (haveFileMeta && !lowerPath.empty()) {
            feed(lowerPath.data(), lowerPath.size() * sizeof(wchar_t));
            feed(&fsize, sizeof(fsize));
            feed(&mtime, sizeof(mtime));
        } else {
            feed(bytes.data(), bytes.size());
            if (!lowerPath.empty()) {
                feed(lowerPath.data(), lowerPath.size() * sizeof(wchar_t));
            }
        }
        std::wstring cacheDir = CacheDir();
        std::wstring cacheFile;
        if (!cacheDir.empty()) {
            wchar_t name[64];
            std::swprintf(name, std::size(name), L"\\%016llX%016llX.png",
                          static_cast<unsigned long long>(h1),
                          static_cast<unsigned long long>(h2));
            cacheFile = cacheDir + name;
            if (cad::LoadThumbnailFromPng(cacheFile.c_str(), size, phbmp)) {
                *pdwAlpha = WTSAT_RGB;
                return S_OK;
            }
            DeleteFileW(cacheFile.c_str());  // stale or corrupt cache entry
        }

        HBITMAP hbm = nullptr;
        auto renderAndMaybeCache = [&](auto&& render, auto&& renderAndSave) -> bool {
            if (cacheFile.empty()) return render(size, &hbm);
            wchar_t suffix[64];
            std::swprintf(suffix, std::size(suffix), L".tmp_%lu_%llu",
                          static_cast<unsigned long>(GetCurrentProcessId()),
                          static_cast<unsigned long long>(GetTickCount64()));
            const std::wstring tmp = cacheFile + suffix;
            if (!renderAndSave(size, tmp.c_str(), &hbm)) {
                DeleteFileW(tmp.c_str());
                return false;
            }
            if (!MoveFileExW(tmp.c_str(), cacheFile.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(tmp.c_str());
                return false;
            }
            MaybePruneCache(cacheDir);
            return true;
        };

        const ModelKind modelKind = ModelKindForPath(path);
        if (modelKind != ModelKind::None) {
            cad::ModelDocument mdoc;
            const bool parsed = modelKind == ModelKind::Stl
                                    ? cad::ParseStl(bytes.data(), bytes.size(), mdoc)
                                    : cad::ParseStep(bytes.data(), bytes.size(), mdoc);
            if (!parsed) return E_FAIL;
            const bool ok = renderAndMaybeCache(
                [&](int s, HBITMAP* out) { return cad::RenderModelThumbnail(mdoc, s, out); },
                [&](int s, const wchar_t* p, HBITMAP* out) {
                    return cad::RenderModelThumbnailAndSave(mdoc, s, p, out);
                });
            if (!ok) return E_FAIL;
        } else {
            cad::Document doc;
            const bool preferDwg = IsDwgExtension(path);
            if (!cad::ParseCad(bytes.data(), bytes.size(), preferDwg, doc)) {
                return E_FAIL;
            }
            const bool ok = renderAndMaybeCache(
                [&](int s, HBITMAP* out) { return cad::RenderThumbnail(doc, s, out); },
                [&](int s, const wchar_t* p, HBITMAP* out) {
                    return cad::RenderThumbnailAndSave(doc, s, p, out);
                });
            if (!ok) return E_FAIL;
        }
        if (!hbm) return E_FAIL;
        *phbmp = hbm;
        *pdwAlpha = WTSAT_RGB;
        return S_OK;
    }

private:
    LONG ref_ = 1;
    std::vector<std::uint8_t> streamBytes_;
    std::wstring path_;
    bool hasStream_ = false;
    bool initialized_ = false;
};

// ------------------------------ class factory ------------------------------

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid,
                                             void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        auto* obj = new (std::nothrow) ThumbProvider();
        if (!obj) return E_OUTOFMEMORY;
        const HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) LockModule();
        else UnlockModule();
        return S_OK;
    }

private:
    ~ClassFactory() = default;
    LONG ref_ = 1;
};

}  // namespace

// --------------------------------- exports ---------------------------------

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid,
                                                    LPVOID* ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, kCLSID_Thumb)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) ClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow() {
    return g_cDllRefs == 0 ? S_OK : S_FALSE;
}

const wchar_t* const kExts[] = {L".dxf", L".dwg", L".stl", L".step", L".stp"};
const wchar_t* const kBackupPrefixes[] = {L"dxf", L"dwg", L"stl", L"step", L"stp"};

extern "C" HRESULT STDAPICALLTYPE DllRegisterServer() {
    const std::wstring module = ModulePath();
    if (module.empty()) return E_FAIL;

    // Backup any pre-existing per-user thumbnail handler once per extension.
    // Older installs only have backup values for .dxf/.dwg, so check each
    // extension individually instead of assuming the backup key is complete.
    HKEY backup = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kBackupKey, 0, nullptr, 0, KEY_WRITE, nullptr,
                        &backup, nullptr) != ERROR_SUCCESS) {
        return E_FAIL;
    }
    RegCloseKey(backup);
    for (std::size_t i = 0; i < std::size(kExts); ++i) {
        DWORD dummy = 0;
        const std::wstring hadName = std::wstring(kBackupPrefixes[i]) + L"_had";
        if (!RegGetDword(HKEY_CURRENT_USER, kBackupKey, hadName.c_str(), &dummy)) {
            BackupExistingHandler(kExts[i], kBackupPrefixes[i]);
        }
    }

    if (!RegSetString(HKEY_CURRENT_USER, kClsidKey, nullptr,
                      L"DXF/DWG/STL/STEP Thumbnail Provider")) {
        return E_FAIL;
    }
    if (!RegSetString(HKEY_CURRENT_USER, kClsidInprocKey, nullptr, module)) return E_FAIL;
    RegSetString(HKEY_CURRENT_USER, kClsidInprocKey, L"ThreadingModel", L"Apartment");

    for (const wchar_t* ext : kExts) {
        const std::wstring key = ExtShellExKey(ext);
        if (!RegSetString(HKEY_CURRENT_USER, key.c_str(), nullptr, kClsidStr)) {
            return E_FAIL;
        }
    }
    RegSetString(HKEY_CURRENT_USER, L"Software\\DxfDwgThumb", L"InstallPath", module);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer() {
    for (std::size_t i = 0; i < std::size(kExts); ++i) {
        RestoreExistingHandler(kExts[i], kBackupPrefixes[i]);
    }
    DeleteTree(HKEY_CURRENT_USER, kClsidKey);
    DeleteTree(HKEY_CURRENT_USER, L"Software\\DxfDwgThumb");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}