// SPDX-License-Identifier: GPL-2.0-or-later
#include "model_render.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include <objidl.h>
#include <gdiplus.h>

#include "cad_render.h"

namespace cad {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct V3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline V3 operator+(const V3& a, const V3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(const V3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline bool Normalize(V3& a) {
    const double len = std::sqrt(Dot(a, a));
    if (!std::isfinite(len) || len < 1e-14) return false;
    a = a * (1.0 / len);
    return true;
}

struct Box3 {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = std::numeric_limits<double>::infinity();
    double z0 = std::numeric_limits<double>::infinity();
    double x1 = -std::numeric_limits<double>::infinity();
    double y1 = -std::numeric_limits<double>::infinity();
    double z1 = -std::numeric_limits<double>::infinity();

    void Add(const V3& p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return;
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        z0 = std::min(z0, p.z);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
        z1 = std::max(z1, p.z);
    }
    bool Valid() const {
        return std::isfinite(x0) && std::isfinite(y0) && std::isfinite(z0) &&
               std::isfinite(x1) && std::isfinite(y1) && std::isfinite(z1) &&
               x1 >= x0 && y1 >= y0 && z1 >= z0;
    }
    double MaxExtent() const { return std::max({x1 - x0, y1 - y0, z1 - z0}); }
    V3 Center() const { return {(x0 + x1) * 0.5, (y0 + y1) * 0.5, (z0 + z1) * 0.5}; }
};

struct Camera {
    V3 right{1, 0, 0};
    V3 up{0, 1, 0};
    V3 forward{0, 0, -1};
};

int GetEncoderClsid(const wchar_t* mime, CLSID* clsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    std::vector<std::uint8_t> buf(size);
    auto* info = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, info) != Gdiplus::Ok) return -1;
    for (UINT i = 0; i < num; ++i) {
        if (info[i].MimeType && wcscmp(info[i].MimeType, mime) == 0) {
            *clsid = info[i].Clsid;
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::unique_ptr<Gdiplus::Bitmap> BitmapFromBgra(int size, const std::vector<std::uint8_t>& bgra) {
    auto bmp = std::make_unique<Gdiplus::Bitmap>(size, size, PixelFormat32bppARGB);
    if (bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Rect rect(0, 0, size, size);
    Gdiplus::BitmapData bd{};
    if (bmp->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bd) !=
        Gdiplus::Ok) {
        return nullptr;
    }
    const std::size_t rowBytes = static_cast<std::size_t>(size) * 4u;
    for (int y = 0; y < size; ++y) {
        std::memcpy(static_cast<std::uint8_t*>(bd.Scan0) + static_cast<std::ptrdiff_t>(y) * bd.Stride,
                    bgra.data() + static_cast<std::size_t>(y) * rowBytes, rowBytes);
    }
    bmp->UnlockBits(&bd);
    return bmp;
}

inline void PaperAt(double t, std::uint8_t& r, std::uint8_t& g, std::uint8_t& b) {
    t = std::clamp(t, 0.0, 1.0);
    r = static_cast<std::uint8_t>(std::lround(254.0 + (245.0 - 254.0) * t));
    g = static_cast<std::uint8_t>(std::lround(253.0 + (242.0 - 253.0) * t));
    b = static_cast<std::uint8_t>(std::lround(249.0 + (234.0 - 249.0) * t));
}

void FillPaper(std::vector<std::uint8_t>& buf, int w, int h) {
    for (int y = 0; y < h; ++y) {
        const double t = h > 1 ? static_cast<double>(y) / (h - 1) : 0.0;
        std::uint8_t r = 0, g = 0, b = 0;
        PaperAt(t, r, g, b);
        std::uint8_t* row = buf.data() + static_cast<std::size_t>(y) * w * 4u;
        for (int x = 0; x < w; ++x) {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = 255;
        }
    }
}

void DrawBorder(std::vector<std::uint8_t>& buf, int size) {
    const int bw = std::max(1, size / 256);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            if (x < bw || y < bw || x >= size - bw || y >= size - bw) {
                std::uint8_t* p = buf.data() + (static_cast<std::size_t>(y) * size + x) * 4u;
                p[0] = 199;
                p[1] = 211;
                p[2] = 216;
                p[3] = 255;
            }
        }
    }
}

// ------------------------------- STL --------------------------------------

std::unique_ptr<Gdiplus::Bitmap> RenderStlBitmap(const ModelDocument& doc, int size) {
    if (doc.triangles.empty() || size < 8) return nullptr;
    Box3 box;
    for (const ModelTri& t : doc.triangles) {
        box.Add(V3{t.a.x, t.a.y, t.a.z});
        box.Add(V3{t.b.x, t.b.y, t.b.z});
        box.Add(V3{t.c.x, t.c.y, t.c.z});
    }
    if (!box.Valid() || box.MaxExtent() < 1e-12) return nullptr;
    const V3 center = box.Center();

    // Standard isometric view: camera at (+1, -1, +1) looking at the center.
    Camera cam;
    const double inv3 = 1.0 / std::sqrt(3.0);
    cam.forward = V3{-inv3, inv3, -inv3};
    cam.right = Cross(cam.forward, V3{0, 0, 1});
    if (!Normalize(cam.right)) return nullptr;
    cam.up = Cross(cam.right, cam.forward);
    if (!Normalize(cam.up)) return nullptr;

    double u0 = std::numeric_limits<double>::infinity();
    double u1 = -std::numeric_limits<double>::infinity();
    double v0 = std::numeric_limits<double>::infinity();
    double v1 = -std::numeric_limits<double>::infinity();
    for (const ModelTri& t : doc.triangles) {
        const V3 pts[3] = {V3{t.a.x, t.a.y, t.a.z}, V3{t.b.x, t.b.y, t.b.z},
                           V3{t.c.x, t.c.y, t.c.z}};
        for (const V3& p : pts) {
            const V3 d = p - center;
            const double u = Dot(d, cam.right);
            const double v = Dot(d, cam.up);
            u0 = std::min(u0, u);
            u1 = std::max(u1, u);
            v0 = std::min(v0, v);
            v1 = std::max(v1, v);
        }
    }
    if (!(u1 > u0) && !(v1 > v0)) return nullptr;

    const double margin = std::max(8.0, size * 0.07);
    const double avail = std::max(1.0, size - 2.0 * margin);
    const double bw = std::max(u1 - u0, 1e-12);
    const double bh = std::max(v1 - v0, 1e-12);
    const double scale = std::min(avail / bw, avail / bh);
    if (!std::isfinite(scale) || scale <= 0.0) return nullptr;
    const double uc = (u0 + u1) * 0.5;
    const double vc = (v0 + v1) * 0.5;

    const int ss = 2;
    const int W = size * ss;
    const int H = size * ss;
    std::vector<std::uint8_t> color(static_cast<std::size_t>(W) * H * 4u);
    FillPaper(color, W, H);
    std::vector<float> zbuf(static_cast<std::size_t>(W) * H,
                            std::numeric_limits<float>::infinity());

    // Camera-space key/fill lights and half vector for subtle specular.
    V3 key{-0.45, 0.62, -0.64};
    V3 fill{0.72, -0.18, -0.60};
    if (!Normalize(key)) key = V3{0, 0, -1};
    if (!Normalize(fill)) fill = V3{0.7, 0, -0.7};
    V3 half = key + V3{0, 0, -1};
    if (!Normalize(half)) half = V3{0, 0, -1};

    const double pxScale = scale * ss;
    const double cx = static_cast<double>(W) * 0.5;
    const double cy = static_cast<double>(H) * 0.5;
    const double baseR = 146.0, baseG = 165.0, baseB = 190.0;

    for (const ModelTri& t : doc.triangles) {
        const V3 pts[3] = {V3{t.a.x, t.a.y, t.a.z}, V3{t.b.x, t.b.y, t.b.z},
                           V3{t.c.x, t.c.y, t.c.z}};
        double sx[3], sy[3], cz[3];
        for (int i = 0; i < 3; ++i) {
            const V3 d = pts[i] - center;
            const double u = Dot(d, cam.right);
            const double v = Dot(d, cam.up);
            sx[i] = cx + (u - uc) * pxScale;
            sy[i] = cy - (v - vc) * pxScale;
            cz[i] = Dot(d, cam.forward);
        }
        const V3 e1 = pts[1] - pts[0];
        const V3 e2 = pts[2] - pts[0];
        V3 n = Cross(e1, e2);
        if (!Normalize(n)) continue;
        const V3 nc{Dot(n, cam.right), Dot(n, cam.up), Dot(n, cam.forward)};
        V3 nv = nc;
        if (nv.z > 0.0) nv = nv * -1.0;  // two-sided shading toward the camera
        if (!Normalize(nv)) continue;
        const double d1 = std::max(0.0, Dot(nv, key));
        const double d2 = std::max(0.0, Dot(nv, fill));
        const double spec = std::pow(std::max(0.0, Dot(nv, half)), 26.0);
        const double lum = 0.36 + 0.62 * d1 + 0.15 * d2;
        const double sr = std::clamp(baseR * lum + 62.0 * spec, 0.0, 255.0);
        const double sg = std::clamp(baseG * lum + 68.0 * spec, 0.0, 255.0);
        const double sb = std::clamp(baseB * lum + 78.0 * spec, 0.0, 255.0);
        const std::uint8_t cb = static_cast<std::uint8_t>(std::lround(sb));
        const std::uint8_t cg = static_cast<std::uint8_t>(std::lround(sg));
        const std::uint8_t cr = static_cast<std::uint8_t>(std::lround(sr));

        const double area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
                            (sx[2] - sx[0]) * (sy[1] - sy[0]);
        if (!std::isfinite(area) || std::fabs(area) < 1e-9) continue;
        int minx = static_cast<int>(std::floor(std::min({sx[0], sx[1], sx[2]})));
        int maxx = static_cast<int>(std::ceil(std::max({sx[0], sx[1], sx[2]})));
        int miny = static_cast<int>(std::floor(std::min({sy[0], sy[1], sy[2]})));
        int maxy = static_cast<int>(std::ceil(std::max({sy[0], sy[1], sy[2]})));
        minx = std::max(0, minx);
        miny = std::max(0, miny);
        maxx = std::min(W - 1, maxx);
        maxy = std::min(H - 1, maxy);
        if (minx > maxx || miny > maxy) continue;

        const double invArea = 1.0 / area;
        const double x0 = sx[0], x1 = sx[1], x2 = sx[2];
        const double y0 = sy[0], y1 = sy[1], y2 = sy[2];
        for (int y = miny; y <= maxy; ++y) {
            const double py = static_cast<double>(y) + 0.5;
            const std::size_t row = static_cast<std::size_t>(y) * W;
            for (int x = minx; x <= maxx; ++x) {
                const double px = static_cast<double>(x) + 0.5;
                const double b0 = ((x1 - px) * (y2 - py) - (y1 - py) * (x2 - px)) * invArea;
                const double b1 = ((x2 - px) * (y0 - py) - (y2 - py) * (x0 - px)) * invArea;
                const double b2 = 1.0 - b0 - b1;
                if (b0 < -1e-6 || b1 < -1e-6 || b2 < -1e-6) continue;
                const double z = b0 * cz[0] + b1 * cz[1] + b2 * cz[2];
                const std::size_t idx = row + static_cast<std::size_t>(x);
                if (static_cast<float>(z) >= zbuf[idx]) continue;
                zbuf[idx] = static_cast<float>(z);
                std::uint8_t* p = color.data() + idx * 4u;
                p[0] = cb;
                p[1] = cg;
                p[2] = cr;
                p[3] = 255;
            }
        }
    }

    // Box-filter the 2x supersampled buffer down to the requested size.
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size) * size * 4u);
    const double invN = 1.0 / static_cast<double>(ss * ss);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int sum[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < ss; ++dy) {
                for (int dx = 0; dx < ss; ++dx) {
                    const std::uint8_t* p =
                        color.data() +
                        (static_cast<std::size_t>(y * ss + dy) * W + (x * ss + dx)) * 4u;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    sum[3] += p[3];
                }
            }
            std::uint8_t* q = out.data() + (static_cast<std::size_t>(y) * size + x) * 4u;
            for (int c = 0; c < 4; ++c) {
                q[c] = static_cast<std::uint8_t>(std::lround(sum[c] * invN));
            }
            q[3] = 255;
        }
    }
    DrawBorder(out, size);
    return BitmapFromBgra(size, out);
}

// ------------------------------- STEP -------------------------------------

std::unique_ptr<Gdiplus::Bitmap> RenderStepBitmap(const ModelDocument& doc, int size) {
    if (doc.curves.empty() || size < 8) return nullptr;
    Box3 box;
    for (const ModelCurve& c : doc.curves) {
        for (const Vec3& p : c.pts) box.Add(V3{p.x, p.y, p.z});
    }
    if (!box.Valid()) return nullptr;
    const V3 center = box.Center();

    Camera cam;
    const double ex = box.x1 - box.x0;
    const double ey = box.y1 - box.y0;
    const double ez = box.z1 - box.z0;
    const double maxE = box.MaxExtent();
    if (maxE < 1e-12) return nullptr;
    const double flatEps = maxE * 1e-5;
    if (ez <= flatEps && ez <= ex && ez <= ey) {
        cam.right = {1, 0, 0};
        cam.up = {0, 1, 0};
        cam.forward = {0, 0, -1};
    } else if (ey <= flatEps && ey <= ex) {
        cam.right = {1, 0, 0};
        cam.up = {0, 0, 1};
        cam.forward = {0, -1, 0};
    } else if (ex <= flatEps) {
        cam.right = {0, 1, 0};
        cam.up = {0, 0, 1};
        cam.forward = {1, 0, 0};
    } else {
        const double inv3 = 1.0 / std::sqrt(3.0);
        cam.forward = {-inv3, inv3, -inv3};
        cam.right = Cross(cam.forward, V3{0, 0, 1});
        if (!Normalize(cam.right)) return nullptr;
        cam.up = Cross(cam.right, cam.forward);
        if (!Normalize(cam.up)) return nullptr;
    }

    double u0 = std::numeric_limits<double>::infinity();
    double u1 = -std::numeric_limits<double>::infinity();
    double v0 = std::numeric_limits<double>::infinity();
    double v1 = -std::numeric_limits<double>::infinity();
    for (const ModelCurve& c : doc.curves) {
        for (const Vec3& q : c.pts) {
            const V3 d = V3{q.x, q.y, q.z} - center;
            const double u = Dot(d, cam.right);
            const double v = Dot(d, cam.up);
            u0 = std::min(u0, u);
            u1 = std::max(u1, u);
            v0 = std::min(v0, v);
            v1 = std::max(v1, v);
        }
    }
    if (!(u1 > u0) && !(v1 > v0)) return nullptr;

    const double margin = std::max(8.0, size * 0.075);
    const double avail = std::max(1.0, size - 2.0 * margin);
    const double bw = std::max(u1 - u0, 1e-12);
    const double bh = std::max(v1 - v0, 1e-12);
    const double scale = std::min(avail / bw, avail / bh);
    if (!std::isfinite(scale) || scale <= 0.0) return nullptr;
    const double uc = (u0 + u1) * 0.5;
    const double vc = (v0 + v1) * 0.5;

    if (!InitGraphics()) return nullptr;
    auto bmp = std::make_unique<Gdiplus::Bitmap>(size, size, PixelFormat32bppPARGB);
    if (bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Graphics g(bmp.get());
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);

    {
        Gdiplus::LinearGradientBrush bg(
            Gdiplus::Point(0, 0), Gdiplus::Point(0, size),
            Gdiplus::Color(255, 254, 253, 249), Gdiplus::Color(255, 245, 242, 234));
        g.FillRectangle(&bg, 0, 0, size, size);
        const float borderW = std::max(1.0f, static_cast<float>(size) / 256.0f);
        Gdiplus::Pen border(Gdiplus::Color(255, 216, 211, 199), borderW);
        g.DrawRectangle(&border, 0.0f, 0.0f, static_cast<float>(size - 1),
                        static_cast<float>(size - 1));
    }

    Gdiplus::GraphicsPath path;
    const double cx = static_cast<double>(size) * 0.5;
    const double cy = static_cast<double>(size) * 0.5;
    std::vector<Gdiplus::PointF> pts;
    for (const ModelCurve& c : doc.curves) {
        if (c.pts.size() < 2) continue;
        pts.clear();
        pts.reserve(c.pts.size());
        for (const Vec3& q : c.pts) {
            const V3 d = V3{q.x, q.y, q.z} - center;
            const double u = Dot(d, cam.right);
            const double v = Dot(d, cam.up);
            pts.emplace_back(static_cast<Gdiplus::REAL>(cx + (u - uc) * scale),
                             static_cast<Gdiplus::REAL>(cy - (v - vc) * scale));
        }
        // Each independent BREP edge must be a separate GDI+ figure; otherwise
        // AddLines joins the previous edge's end to this edge's start.
        path.StartFigure();
        path.AddLines(pts.data(), static_cast<INT>(pts.size()));
    }
    const float baseW = std::max(1.0f, static_cast<float>(size) / 256.0f * 1.16f);
    Gdiplus::Pen pen(Gdiplus::Color(255, 26, 36, 50), baseW);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawPath(&pen, &path);
    return bmp;
}

std::unique_ptr<Gdiplus::Bitmap> RenderModelBitmap(const ModelDocument& doc, int size) {
    if (!InitGraphics()) return nullptr;
    if (!doc.triangles.empty()) return RenderStlBitmap(doc, size);
    if (!doc.curves.empty()) return RenderStepBitmap(doc, size);
    return nullptr;
}

}  // namespace

bool RenderModelThumbnail(const ModelDocument& doc, int size, HBITMAP* outBitmap) {
    if (!outBitmap) return false;
    *outBitmap = nullptr;
    size = std::clamp(size, 8, 2048);
    auto bmp = RenderModelBitmap(doc, size);
    if (!bmp) return false;
    HBITMAP hbm = nullptr;
    if (bmp->GetHBITMAP(Gdiplus::Color(255, 255, 255), &hbm) != Gdiplus::Ok || !hbm) {
        return false;
    }
    *outBitmap = hbm;
    return true;
}

bool RenderModelThumbnailPng(const ModelDocument& doc, int size, const wchar_t* pngPath) {
    if (!pngPath) return false;
    size = std::clamp(size, 8, 2048);
    auto bmp = RenderModelBitmap(doc, size);
    if (!bmp) return false;
    CLSID pngClsid{};
    if (GetEncoderClsid(L"image/png", &pngClsid) < 0) return false;
    return bmp->Save(pngPath, &pngClsid, nullptr) == Gdiplus::Ok;
}

bool RenderModelThumbnailAndSave(const ModelDocument& doc, int size,
                                 const wchar_t* cachePngPath, HBITMAP* outBitmap) {
    if (!outBitmap) return false;
    *outBitmap = nullptr;
    size = std::clamp(size, 8, 2048);
    auto bmp = RenderModelBitmap(doc, size);
    if (!bmp) return false;
    HBITMAP hbm = nullptr;
    if (bmp->GetHBITMAP(Gdiplus::Color(255, 255, 255), &hbm) != Gdiplus::Ok || !hbm) {
        return false;
    }
    if (cachePngPath && cachePngPath[0]) {
        CLSID pngClsid{};
        if (GetEncoderClsid(L"image/png", &pngClsid) >= 0) {
            bmp->Save(cachePngPath, &pngClsid, nullptr);
        }
    }
    *outBitmap = hbm;
    return true;
}

}  // namespace cad