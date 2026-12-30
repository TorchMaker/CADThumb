// SPDX-License-Identifier: GPL-2.0-or-later
#include "cad_render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <objidl.h>
#include <gdiplus.h>

namespace cad {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr uint32_t kInkRgb = 0x1A2432u;

struct Rgb {
    std::uint8_t r = 26;
    std::uint8_t g = 36;
    std::uint8_t b = 50;
};

inline std::uint32_t PackRgb(const Rgb& c) {
    return (static_cast<std::uint32_t>(c.r) << 16) |
           (static_cast<std::uint32_t>(c.g) << 8) |
           static_cast<std::uint32_t>(c.b);
}

std::string UpperAscii(std::string s) {
    for (char& ch : s) {
        unsigned char u = static_cast<unsigned char>(ch);
        if (u >= 'a' && u <= 'z') ch = static_cast<char>(u - ('a' - 'A'));
    }
    return s;
}

Rgb TuneForPaper(Rgb c) {
    const double lum = (0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b) / 255.0;
    if (lum > 0.66) {
        const double t = std::min(0.78, 0.08 + (lum - 0.66) * 1.35);
        c.r = static_cast<std::uint8_t>(c.r * (1.0 - t) + 26.0 * t);
        c.g = static_cast<std::uint8_t>(c.g * (1.0 - t) + 36.0 * t);
        c.b = static_cast<std::uint8_t>(c.b * (1.0 - t) + 50.0 * t);
    }
    return c;
}

Rgb AciToRgb(int idx, bool tune) {
    idx = idx < 0 ? -idx : idx;
    if (idx <= 0 || idx == 7 || idx == 256) return Rgb{26, 36, 50};

    Rgb c;
    switch (idx) {
        case 1: c = Rgb{216, 44, 44}; break;
        case 2: c = Rgb{214, 168, 0}; break;
        case 3: c = Rgb{32, 156, 88}; break;
        case 4: c = Rgb{24, 158, 196}; break;
        case 5: c = Rgb{48, 96, 220}; break;
        case 6: c = Rgb{192, 64, 186}; break;
        case 8: c = Rgb{104, 112, 124}; break;
        case 9: c = Rgb{150, 158, 170}; break;
        default:
            break;
    }
    if (idx >= 1 && idx <= 9) return tune ? TuneForPaper(c) : c;

    if (idx >= 250) {
        static const int grays[6] = {51, 91, 132, 173, 214, 255};
        const int v = grays[std::min(5, std::max(0, idx - 250))];
        c = Rgb{static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v),
                static_cast<std::uint8_t>(v)};
        return tune ? TuneForPaper(c) : c;
    }

    if (idx < 10 || idx > 249) return Rgb{26, 36, 50};
    const int h = (idx - 10) / 10;
    const int s = (idx - 10) % 10;
    static const double levels[5] = {1.0, 0.65, 0.5, 0.30, 0.15};
    const double hue = static_cast<double>(h) * 15.0;
    const double x = 1.0 - std::fabs(std::fmod(hue / 60.0, 2.0) - 1.0);
    double r = 0.0, g = 0.0, b = 0.0;
    if (hue < 60.0) {
        r = 1.0;
        g = x;
    } else if (hue < 120.0) {
        r = x;
        g = 1.0;
    } else if (hue < 180.0) {
        g = 1.0;
        b = x;
    } else if (hue < 240.0) {
        g = x;
        b = 1.0;
    } else if (hue < 300.0) {
        r = x;
        b = 1.0;
    } else {
        r = 1.0;
        b = x;
    }
    const double k = levels[s / 2];
    r *= k;
    g *= k;
    b *= k;
    if (s & 1) {
        r = r * 0.5 + 0.5;
        g = g * 0.5 + 0.5;
        b = b * 0.5 + 0.5;
    }
    c.r = static_cast<std::uint8_t>(std::lround(std::clamp(r, 0.0, 1.0) * 255.0));
    c.g = static_cast<std::uint8_t>(std::lround(std::clamp(g, 0.0, 1.0) * 255.0));
    c.b = static_cast<std::uint8_t>(std::lround(std::clamp(b, 0.0, 1.0) * 255.0));
    return tune ? TuneForPaper(c) : c;
}

inline bool IsFinite(const Vec2& p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

inline bool IsFinite(const DRW_Coord& p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

struct StyleCtx {
    std::string layer;
    Rgb rgb{26, 36, 50};
    int lw = 31;
    int dash = 0;
};

struct ShapeStyle {
    Rgb rgb;
    std::uint8_t alpha = 255;
    float widthMul = 1.0f;
    int dash = 0;
};

struct PathShape {
    std::vector<Vec2> pts;
    bool closed = false;
    ShapeStyle style;
    BBox bbox;
};

struct FillShape {
    std::vector<std::vector<Vec2>> loops;
    Rgb rgb;
    std::uint8_t alpha = 230;
    BBox bbox;
};

struct PointShape {
    Vec2 p;
    Rgb rgb;
    BBox bbox;
};

struct TextShape {
    std::wstring text;
    Vec2 anchor;
    double height = 0.0;       // world units
    double angleDeg = 0.0;     // world-space rotation, CCW
    double widthScale = 1.0;
    double lineStep = 1.25;    // multiplier of height between lines
    int halign = 0;            // 0 left, 1 center, 2 right
    int valign = 0;            // 0 top, 1 middle, 2 bottom, 3 baseline
    Rgb rgb{26, 36, 50};
    BBox bbox;
};

float WidthMul(int lw) {
    if (lw == 0) return 0.86f;
    if (lw >= 1 && lw <= 9) return 1.0f;
    if (lw >= 10 && lw <= 15) return 1.32f;
    if (lw >= 16 && lw <= 28) return 1.68f;
    return 1.0f;
}

int ClassifyDash(std::string lt) {
    lt = UpperAscii(std::move(lt));
    if (lt.empty() || lt == "CONTINUOUS" || lt == "BYLAYER" || lt == "BYBLOCK" ||
        lt == "SOLID") {
        return 0;
    }
    if (lt.find("CENTER") != std::string::npos ||
        lt.find("PHANTOM") != std::string::npos ||
        lt.find("DASHDOT") != std::string::npos ||
        lt.find("DOT") != std::string::npos) {
        return 2;
    }
    if (lt.find("DASH") != std::string::npos ||
        lt.find("HIDDEN") != std::string::npos ||
        lt.find("HID") != std::string::npos) {
        return 1;
    }
    return 0;
}

double ApproxTextWidth(const std::wstring& s, double height) {
    double units = 0.0;
    for (wchar_t ch : s) {
        if (ch == L' ') {
            units += 0.36;
        } else if (ch < 0x80) {
            units += 0.68;
        } else {
            units += 1.24;
        }
    }
    return units * height;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                static_cast<int>(s.size()), nullptr, 0);
    if (n > 0) {
        std::wstring out(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                            out.data(), n);
        return out;
    }
    n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring CleanCadText(const std::string& raw, bool mtext) {
    std::string s = raw;
    // Basic percent escapes used by both TEXT and MTEXT.
    auto replaceAll = [&s](const std::string& from, const std::string& to) {
        if (from.empty()) return;
        std::size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replaceAll("%%d", "\xC2\xB0");   // degree sign in UTF-8
    replaceAll("%%D", "\xC2\xB0");
    replaceAll("%%c", "\xE2\x8C\x80");  // diameter sign
    replaceAll("%%C", "\xE2\x8C\x80");
    replaceAll("%%p", "\xC2\xB1");
    replaceAll("%%P", "\xC2\xB1");

    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        if (mtext && ch == '%' && i + 4 < s.size() && s[i + 1] == '%' &&
            (s[i + 2] == 'u' || s[i + 2] == 'U')) {
            // %%u / %%o toggles have no visible glyph.
            if (s[i + 3] == 'u' || s[i + 3] == 'U' || s[i + 3] == 'o' ||
                s[i + 3] == 'O') {
                i += 3;
                continue;
            }
        }
        if (mtext && ch == '\\' && i + 1 < s.size()) {
            const char nx = s[i + 1];
            if (nx == '\\') {
                out.push_back('\\');
                ++i;
                continue;
            }
            if (nx == '{' || nx == '}') {
                out.push_back(nx);
                ++i;
                continue;
            }
            if (nx == '~') {
                out.push_back(' ');
                ++i;
                continue;
            }
            if (nx == 'P' || nx == 'p') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (nx == 'U' && i + 2 < s.size() && s[i + 2] == '+') {
                std::size_t j = i + 3;
                unsigned int cp = 0;
                int digits = 0;
                while (j < s.size() && digits < 4) {
                    char h = s[j];
                    int v = -1;
                    if (h >= '0' && h <= '9') v = h - '0';
                    else if (h >= 'a' && h <= 'f') v = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v = h - 'A' + 10;
                    if (v < 0) break;
                    cp = cp * 16u + static_cast<unsigned int>(v);
                    ++j;
                    ++digits;
                }
                if (digits > 0) {
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    i = j - 1;
                    continue;
                }
            }
            if (nx == 'S') {
                // Stacked fraction: \S1/2; or \S1^2; -- keep the payload readable.
                std::size_t j = i + 2;
                while (j < s.size() && s[j] != ';') ++j;
                for (std::size_t k = i + 2; k < j; ++k) {
                    if (s[k] == '^') out.push_back('/');
                    else out.push_back(s[k]);
                }
                i = (j < s.size()) ? j : s.size() - 1;
                continue;
            }
            if (nx == 'L' || nx == 'l' || nx == 'O' || nx == 'o' || nx == 'K' ||
                nx == 'k') {
                ++i;
                continue;
            }
            // Formatting code with arguments ({\fArial|b0;...}, \H2.5x; etc.).
            if (nx == 'f' || nx == 'F' || nx == 'H' || nx == 'W' || nx == 'Q' ||
                nx == 'T' || nx == 'A' || nx == 'C' || nx == 'c' || nx == 'p') {
                std::size_t j = i + 2;
                while (j < s.size() && s[j] != ';') ++j;
                i = (j < s.size()) ? j : s.size() - 1;
                continue;
            }
            ++i;
            continue;
        }
        if (mtext && (ch == '{' || ch == '}')) continue;
        out.push_back(static_cast<char>(ch));
    }

    std::wstring w = Utf8ToWide(out);
    // Normalize CR/LF and trim to at most 512 characters.
    std::wstring clean;
    clean.reserve(w.size());
    for (wchar_t c : w) {
        if (c == L'\r') continue;
        if (c == L'\t') c = L' ';
        clean.push_back(c);
    }
    if (clean.size() > 512) clean.resize(512);
    return clean;
}

std::vector<Vec2> SampleArc(double cx, double cy, double radius, double a0,
                            double sweep, int maxSegs = 96) {
    std::vector<Vec2> pts;
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius) ||
        !std::isfinite(a0) || !std::isfinite(sweep) || radius <= 0.0) {
        return pts;
    }
    if (std::fabs(sweep) > 100.0) sweep = std::copysign(kTwoPi, sweep);
    int segs = static_cast<int>(std::ceil(std::fabs(sweep) / kTwoPi * maxSegs));
    segs = std::clamp(segs, 3, 160);
    pts.reserve(static_cast<std::size_t>(segs) + 1);
    for (int i = 0; i <= segs; ++i) {
        const double a = a0 + sweep * static_cast<double>(i) / segs;
        pts.push_back(Vec2{cx + radius * std::cos(a), cy + radius * std::sin(a)});
    }
    return pts;
}

struct PolyVertex {
    double x = 0.0;
    double y = 0.0;
    double bulge = 0.0;
};

template <typename MapFn>
void AppendBulgeSegment(std::vector<Vec2>& out, const PolyVertex& a,
                        const PolyVertex& b, MapFn&& mapFn) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len = std::hypot(dx, dy);
    const double bulge = std::isfinite(a.bulge) ? a.bulge : 0.0;
    if (std::fabs(bulge) < 1e-7 || len < 1e-12) {
        Vec2 p = mapFn(b.x, b.y);
        if (IsFinite(p)) out.push_back(p);
        return;
    }
    const double theta = 4.0 * std::atan(bulge);
    const double halfTan = std::tan(theta * 0.5);
    if (!std::isfinite(halfTan) || std::fabs(halfTan) < 1e-12) {
        Vec2 p = mapFn(b.x, b.y);
        if (IsFinite(p)) out.push_back(p);
        return;
    }
    const double d = (len * 0.5) / halfTan;
    const double mx = (a.x + b.x) * 0.5;
    const double my = (a.y + b.y) * 0.5;
    const double nx = -dy / len;
    const double ny = dx / len;
    const double cx = mx + nx * d;
    const double cy = my + ny * d;
    const double r = std::hypot(a.x - cx, a.y - cy);
    const double a0 = std::atan2(a.y - cy, a.x - cx);
    int segs = static_cast<int>(std::ceil(std::fabs(theta) / kTwoPi * 72.0));
    segs = std::clamp(segs, 4, 96);
    for (int i = 1; i <= segs; ++i) {
        const double ang = a0 + theta * static_cast<double>(i) / segs;
        Vec2 p = mapFn(cx + r * std::cos(ang), cy + r * std::sin(ang));
        if (IsFinite(p)) out.push_back(p);
    }
}

void DedupConsecutive(std::vector<Vec2>& pts) {
    if (pts.size() < 2) return;
    std::vector<Vec2> out;
    out.reserve(pts.size());
    for (const Vec2& p : pts) {
        if (!IsFinite(p)) continue;
        if (!out.empty()) {
            const double dx = out.back().x - p.x;
            const double dy = out.back().y - p.y;
            if (dx * dx + dy * dy < 1e-24) continue;
        }
        out.push_back(p);
    }
    pts.swap(out);
}

std::vector<Vec2> SampleSpline(const DRW_Spline& s) {
    std::vector<Vec2> pts;
    const std::size_t n = s.controllist.size();
    int p = s.degree;
    const std::size_t m = s.knotslist.size();

    if (n >= 2 && p >= 1 && m >= n + static_cast<std::size_t>(p) + 1) {
        p = std::min<int>(p, static_cast<int>(n) - 1);
        if (m < n + static_cast<std::size_t>(p) + 1) p = 1;
        if (m >= n + static_cast<std::size_t>(p) + 1) {
            std::vector<double> w(n, 1.0);
            if (s.weightlist.size() == n) {
                for (std::size_t i = 0; i < n; ++i) {
                    if (std::isfinite(s.weightlist[i]) && s.weightlist[i] > 1e-9) {
                        w[i] = s.weightlist[i];
                    }
                }
            }
            const double u0 = s.knotslist[p];
            const double u1 = s.knotslist[n];
            const int steps = std::clamp(static_cast<int>((n - p) * 10), 24, 360);
            if (std::isfinite(u0) && std::isfinite(u1) && u1 > u0) {
                for (int si = 0; si <= steps; ++si) {
                    double u = u0 + (u1 - u0) * static_cast<double>(si) / steps;
                    if (si == steps) u = u1 - (u1 - u0) * 1e-12;
                    int k = static_cast<int>(n) - 1;
                    while (k > p && u < s.knotslist[k]) --k;
                    std::vector<std::array<double, 4>> d(static_cast<std::size_t>(p) + 1);
                    for (int j = 0; j <= p; ++j) {
                        const std::size_t idx = static_cast<std::size_t>(k - p + j);
                        const auto& cp = s.controllist[idx];
                        const double px = cp ? cp->x * w[idx] : 0.0;
                        const double py = cp ? cp->y * w[idx] : 0.0;
                        d[static_cast<std::size_t>(j)] = {px, py, 0.0, w[idx]};
                    }
                    for (int r = 1; r <= p; ++r) {
                        for (int j = p; j >= r; --j) {
                            const int i = k - p + j;
                            const double denom =
                                s.knotslist[static_cast<std::size_t>(i + p - r + 1)] -
                                s.knotslist[static_cast<std::size_t>(i)];
                            const double alpha =
                                std::fabs(denom) > 1e-15 ? (u - s.knotslist[static_cast<std::size_t>(i)]) / denom : 0.0;
                            auto& dj = d[static_cast<std::size_t>(j)];
                            const auto& djm1 = d[static_cast<std::size_t>(j - 1)];
                            for (int c = 0; c < 4; ++c) {
                                dj[static_cast<std::size_t>(c)] =
                                    (1.0 - alpha) * djm1[static_cast<std::size_t>(c)] +
                                    alpha * dj[static_cast<std::size_t>(c)];
                            }
                        }
                    }
                    const auto& v = d[static_cast<std::size_t>(p)];
                    if (std::fabs(v[3]) > 1e-12) {
                        Vec2 pt{v[0] / v[3], v[1] / v[3]};
                        if (IsFinite(pt)) pts.push_back(pt);
                    }
                }
                if (pts.size() >= 2) return pts;
            }
        }
    }

    if (s.fitlist.size() >= 2) {
        for (const auto& cp : s.fitlist) {
            if (cp) {
                Vec2 pt{cp->x, cp->y};
                if (IsFinite(pt)) pts.push_back(pt);
            }
        }
    } else if (n >= 2) {
        for (const auto& cp : s.controllist) {
            if (cp) {
                Vec2 pt{cp->x, cp->y};
                if (IsFinite(pt)) pts.push_back(pt);
            }
        }
    }
    return pts;
}

class Flattener {
public:
    explicit Flattener(const Document& doc) : doc_(doc) {}

    void Run() {
        StyleCtx root;
        root.layer.clear();
        root.rgb = Rgb{26, 36, 50};
        root.lw = 31;
        root.dash = 0;
        std::vector<std::string> stack;
        const std::vector<DrawItem>& source =
            !doc_.model.empty() ? doc_.model : doc_.paper;
        FlattenItems(source, Mat2::identity(), root, false, 0, stack);
        overflow_ = overflow_ || strokes_.size() >= kMaxStrokes ||
                    fills_.size() >= kMaxFills || points_.size() >= kMaxPoints ||
                    texts_.size() >= kMaxTexts;
    }

    bool overflow() const { return overflow_; }
    std::vector<PathShape> strokes_;
    std::vector<FillShape> fills_;
    std::vector<PointShape> points_;
    std::vector<TextShape> texts_;

private:
    static constexpr std::size_t kMaxStrokes = 140000;
    static constexpr std::size_t kMaxFills = 24000;
    static constexpr std::size_t kMaxPoints = 20000;
    static constexpr std::size_t kMaxTexts = 8000;
    static constexpr int kMaxDepth = 10;

    const Document& doc_;
    bool overflow_ = false;

    void FlattenItems(const std::vector<DrawItem>& items, const Mat2& world,
                      const StyleCtx& parent, bool inBlock, int depth,
                      std::vector<std::string>& stack) {
        if (depth > kMaxDepth || overflow_) return;
        for (const DrawItem& item : items) {
            if (overflow_) return;
            if (!item.base.visible) continue;

            StyleCtx ctx;
            if (!ResolveStyle(item, inBlock, parent, ctx)) continue;

            if (item.kind == DrawItem::Kind::Dimension) {
                auto bit = doc_.blocks.find(item.dimBlock);
                if (bit == doc_.blocks.end()) continue;
                if (std::find(stack.begin(), stack.end(), item.dimBlock) != stack.end()) {
                    continue;
                }
                stack.push_back(item.dimBlock);
                FlattenItems(bit->second.items, world, ctx, true, depth + 1, stack);
                stack.pop_back();
                continue;
            }
            if (!item.entity) continue;

            switch (item.entity->eType) {
                case DRW::LINE:
                    if (auto* e = static_cast<const DRW_Line*>(item.entity.get())) {
                        AddSegment(e->basePoint, e->secPoint, world, ctx);
                    }
                    break;
                case DRW::CIRCLE:
                    if (auto* e = static_cast<const DRW_Circle*>(item.entity.get())) {
                        AddCircle(*e, world, ctx);
                    }
                    break;
                case DRW::ARC:
                    if (auto* e = static_cast<const DRW_Arc*>(item.entity.get())) {
                        AddArc(*e, world, ctx);
                    }
                    break;
                case DRW::ELLIPSE:
                    if (auto* e = static_cast<const DRW_Ellipse*>(item.entity.get())) {
                        AddEllipse(*e, world, ctx);
                    }
                    break;
                case DRW::LWPOLYLINE:
                    if (auto* e = static_cast<const DRW_LWPolyline*>(item.entity.get())) {
                        AddLWPolyline(*e, world, ctx);
                    }
                    break;
                case DRW::POLYLINE:
                    if (auto* e = static_cast<const DRW_Polyline*>(item.entity.get())) {
                        AddPolyline(*e, world, ctx);
                    }
                    break;
                case DRW::SPLINE:
                    if (auto* e = static_cast<const DRW_Spline*>(item.entity.get())) {
                        AddSpline(*e, world, ctx);
                    }
                    break;
                case DRW::POINT:
                    if (auto* e = static_cast<const DRW_Point*>(item.entity.get())) {
                        AddPoint(e->basePoint, world, ctx);
                    }
                    break;
                case DRW::SOLID:
                case DRW::DXF_TRACE:
                    if (auto* e = static_cast<const DRW_Trace*>(item.entity.get())) {
                        AddSolid(*e, item.entity->eType == DRW::DXF_TRACE, world, ctx);
                    }
                    break;
                case DRW::E3DFACE:
                    if (auto* e = static_cast<const DRW_3Dface*>(item.entity.get())) {
                        Add3dFace(*e, world, ctx);
                    }
                    break;
                case DRW::TEXT:
                    if (auto* e = static_cast<const DRW_Text*>(item.entity.get())) {
                        AddText(*e, false, world, ctx);
                    }
                    break;
                case DRW::MTEXT:
                    if (auto* e = static_cast<const DRW_MText*>(item.entity.get())) {
                        AddText(*e, true, world, ctx);
                    }
                    break;
                case DRW::INSERT:
                    if (auto* e = static_cast<const DRW_Insert*>(item.entity.get())) {
                        AddInsert(*e, world, ctx, depth, stack);
                    }
                    break;
                case DRW::LEADER:
                    if (auto* e = static_cast<const DRW_Leader*>(item.entity.get())) {
                        AddLeader(*e, world, ctx);
                    }
                    break;
                case DRW::HATCH:
                case DRW::MPOLYGON:
                    if (auto* e = static_cast<const DRW_Hatch*>(item.entity.get())) {
                        AddHatch(*e, world, ctx);
                    }
                    break;
                default:
                    break;
            }
        }
    }

    bool ResolveStyle(const DrawItem& item, bool inBlock, const StyleCtx& parent,
                      StyleCtx& out) const {
        std::string effLayer = item.base.layer.empty() ? "0" : item.base.layer;
        if (inBlock && UpperAscii(effLayer) == "0" && !parent.layer.empty()) {
            effLayer = parent.layer;
        }
        const std::string layerKey = UpperAscii(effLayer);
        auto lit = doc_.layers.find(layerKey);
        const LayerInfo* layer = lit == doc_.layers.end() ? nullptr : &lit->second;
        if (layer) {
            if (layer->off || layer->frozen) return false;
            if (layerKey == "DEFPOINTS") return false;
        }

        out.layer = effLayer;
        Rgb rgb{26, 36, 50};
        const int aci = item.base.color;
        if (aci == DRW::ColorByBlock && inBlock && item.base.color24 < 0) {
            rgb = parent.rgb;
        } else if (item.base.color24 >= 0) {
            const int v = item.base.color24 & 0xFFFFFF;
            rgb = TuneForPaper(Rgb{static_cast<std::uint8_t>((v >> 16) & 0xFF),
                                   static_cast<std::uint8_t>((v >> 8) & 0xFF),
                                   static_cast<std::uint8_t>(v & 0xFF)});
        } else if (aci == DRW::ColorByLayer || aci == DRW::ColorByBlock || aci < 0) {
            if (layer && layer->color24 >= 0) {
                const int v = layer->color24 & 0xFFFFFF;
                rgb = TuneForPaper(Rgb{static_cast<std::uint8_t>((v >> 16) & 0xFF),
                                       static_cast<std::uint8_t>((v >> 8) & 0xFF),
                                       static_cast<std::uint8_t>(v & 0xFF)});
            } else {
                rgb = AciToRgb(layer ? layer->color : 7, true);
            }
        } else {
            rgb = AciToRgb(aci, true);
        }
        out.rgb = rgb;

        int lw = item.base.lineweight;
        if (lw < 0 || lw == 29 || lw == 31 || lw > 31) {
            lw = layer ? layer->lineweight : 31;
            if (lw < 0 || lw >= 29) lw = 31;
        } else if (lw == 30) {
            lw = inBlock ? parent.lw : (layer ? layer->lineweight : 31);
            if (lw < 0 || lw >= 29) lw = 31;
        }
        out.lw = lw;

        std::string lt = item.base.lineType;
        const std::string ltu = UpperAscii(lt);
        if (ltu.empty() || ltu == "BYLAYER") {
            out.dash = ClassifyDash(layer ? layer->lineType : std::string());
        } else if (ltu == "BYBLOCK") {
            out.dash = inBlock ? parent.dash : 0;
        } else {
            out.dash = ClassifyDash(lt);
        }
        return true;
    }

    ShapeStyle StrokeStyle(const StyleCtx& ctx, float mul = 1.0f,
                           std::uint8_t alpha = 255) const {
        ShapeStyle st;
        st.rgb = ctx.rgb;
        st.alpha = alpha;
        st.widthMul = WidthMul(ctx.lw) * mul;
        st.dash = ctx.dash;
        return st;
    }

    void AddPath(std::vector<Vec2>&& pts, bool closed, const ShapeStyle& style,
                 const Mat2& world) {
        if (pts.size() < 2 || strokes_.size() >= kMaxStrokes) return;
        std::vector<Vec2> mapped;
        mapped.reserve(pts.size());
        for (const Vec2& p : pts) {
            if (!IsFinite(p)) continue;
            Vec2 q = world.apply(p.x, p.y);
            if (IsFinite(q)) mapped.push_back(q);
        }
        DedupConsecutive(mapped);
        if (closed && mapped.size() >= 2) {
            const double dx = mapped.front().x - mapped.back().x;
            const double dy = mapped.front().y - mapped.back().y;
            if (dx * dx + dy * dy < 1e-24) mapped.pop_back();
        }
        if (mapped.size() < 2) return;
        if (mapped.size() > 8192) {
            overflow_ = true;
            mapped.resize(8192);
        }
        PathShape shape;
        shape.closed = closed;
        shape.style = style;
        for (const Vec2& p : mapped) shape.bbox.add(p);
        if (!shape.bbox.valid()) return;
        shape.pts = std::move(mapped);
        strokes_.push_back(std::move(shape));
    }

    void AddFill(std::vector<std::vector<Vec2>>&& loops, Rgb rgb, std::uint8_t alpha,
                 const Mat2& world) {
        if (loops.empty() || fills_.size() >= kMaxFills) return;
        std::vector<std::vector<Vec2>> mappedLoops;
        BBox bb;
        std::size_t totalPts = 0;
        for (auto& loop : loops) {
            if (loop.size() < 3) continue;
            std::vector<Vec2> mapped;
            mapped.reserve(loop.size());
            for (const Vec2& p : loop) {
                if (!IsFinite(p)) continue;
                Vec2 q = world.apply(p.x, p.y);
                if (IsFinite(q)) {
                    mapped.push_back(q);
                    bb.add(q);
                }
            }
            DedupConsecutive(mapped);
            if (mapped.size() >= 3) {
                if (totalPts + mapped.size() > 20000) {
                    overflow_ = true;
                    break;
                }
                totalPts += mapped.size();
                mappedLoops.push_back(std::move(mapped));
            }
        }
        if (mappedLoops.empty() || !bb.valid()) return;
        FillShape f;
        f.loops = std::move(mappedLoops);
        f.rgb = rgb;
        f.alpha = alpha;
        f.bbox = bb;
        fills_.push_back(std::move(f));
    }

    void AddSegment(const DRW_Coord& a, const DRW_Coord& b, const Mat2& world,
                    const StyleCtx& ctx) {
        if (!IsFinite(a) || !IsFinite(b)) return;
        std::vector<Vec2> pts{Vec2{a.x, a.y}, Vec2{b.x, b.y}};
        AddPath(std::move(pts), false, StrokeStyle(ctx), world);
    }

    void AddCircle(const DRW_Circle& e, const Mat2& world, const StyleCtx& ctx) {
        if (!IsFinite(e.basePoint) || !std::isfinite(e.radious) || e.radious <= 0.0) {
            return;
        }
        std::vector<Vec2> pts = SampleArc(e.basePoint.x, e.basePoint.y, e.radious,
                                          0.0, kTwoPi, 88);
        if (pts.size() > 1) pts.pop_back();
        AddPath(std::move(pts), true, StrokeStyle(ctx), world);
    }

    void AddArc(const DRW_Arc& e, const Mat2& world, const StyleCtx& ctx) {
        if (!IsFinite(e.basePoint) || !std::isfinite(e.radious) || e.radious <= 0.0 ||
            !std::isfinite(e.staangle) || !std::isfinite(e.endangle)) {
            return;
        }
        double sweep = e.endangle - e.staangle;
        if (sweep <= 0.0) sweep += kTwoPi;
        if (sweep > kTwoPi * 1.0001 || sweep <= 1e-9) sweep = kTwoPi;
        std::vector<Vec2> pts = SampleArc(e.basePoint.x, e.basePoint.y, e.radious,
                                          e.staangle, sweep, 88);
        AddPath(std::move(pts), false, StrokeStyle(ctx), world);
    }

    void AddEllipse(const DRW_Ellipse& e, const Mat2& world, const StyleCtx& ctx) {
        if (!IsFinite(e.basePoint) || !IsFinite(e.secPoint)) return;
        const double ratio = std::fabs(e.ratio);
        if (!std::isfinite(ratio) || ratio < 1e-9) return;
        double a0 = e.staparam;
        double a1 = e.endparam;
        if (!std::isfinite(a0) || !std::isfinite(a1)) {
            a0 = 0.0;
            a1 = kTwoPi;
        }
        double sweep = a1 - a0;
        if (sweep <= 1e-9) sweep += kTwoPi;
        if (sweep > kTwoPi * 1.0001) sweep = kTwoPi;
        const bool full = std::fabs(sweep - kTwoPi) < 1e-4;
        const double mx = e.secPoint.x;
        const double my = e.secPoint.y;
        const int segs = std::clamp(
            static_cast<int>(std::ceil(sweep / kTwoPi * 88.0)), 8, 128);
        std::vector<Vec2> pts;
        pts.reserve(static_cast<std::size_t>(segs) + 1);
        for (int i = 0; i <= segs; ++i) {
            if (full && i == segs) break;
            const double t = a0 + sweep * static_cast<double>(i) / segs;
            const double c = std::cos(t);
            const double s = std::sin(t);
            pts.push_back(Vec2{e.basePoint.x + mx * c - my * s * ratio,
                               e.basePoint.y + my * c + mx * s * ratio});
        }
        AddPath(std::move(pts), full, StrokeStyle(ctx), world);
    }

    void AddPolylineVerts(const std::vector<PolyVertex>& verts, bool closed,
                          const Mat2& world, const StyleCtx& ctx,
                          const DRW_Coord& extr, bool hatchOcs,
                          const DRW_Hatch* hatch,
                          const std::string& linetypeOverride = std::string()) {
        if (verts.size() < 2) return;
        auto mapLocal = [hatch, hatchOcs, extr](double x, double y) -> Vec2 {
            if (hatchOcs && hatch) {
                const DRW_Coord w = hatch->boundaryPointToWcs(DRW_Coord{x, y, 0.0});
                return Vec2{w.x, w.y};
            }
            (void)extr;
            return Vec2{x, y};
        };
        std::vector<Vec2> pts;
        pts.reserve(verts.size() * 2);
        Vec2 first = mapLocal(verts[0].x, verts[0].y);
        if (IsFinite(first)) pts.push_back(first);
        const std::size_t count = verts.size();
        for (std::size_t i = 0; i + 1 < count; ++i) {
            AppendBulgeSegment(pts, verts[i], verts[i + 1], mapLocal);
        }
        if (closed) {
            AppendBulgeSegment(pts, verts.back(), verts.front(), mapLocal);
        }
        ShapeStyle st = StrokeStyle(ctx);
        if (!linetypeOverride.empty()) st.dash = ClassifyDash(linetypeOverride);
        AddPath(std::move(pts), closed, st, world);
    }

    void AddLWPolyline(const DRW_LWPolyline& e, const Mat2& world,
                       const StyleCtx& ctx) {
        if (e.vertlist.size() < 2) return;
        std::vector<PolyVertex> verts;
        verts.reserve(e.vertlist.size());
        for (const auto& v : e.vertlist) {
            if (!v) continue;
            verts.push_back(PolyVertex{v->x, v->y, v->bulge});
        }
        const bool closed = (e.flags & 1) != 0;
        AddPolylineVerts(verts, closed, world, ctx, e.extPoint, false, nullptr);
    }

    void AddPolyline(const DRW_Polyline& e, const Mat2& world, const StyleCtx& ctx) {
        if (e.vertlist.size() < 2) return;
        if (e.flags & (16 | 64)) return;  // polygon mesh / polyface mesh
        std::vector<PolyVertex> verts;
        verts.reserve(e.vertlist.size());
        const bool is3d = (e.flags & 8) != 0;
        for (const auto& v : e.vertlist) {
            if (!v) continue;
            if (v->flags & 16) continue;  // spline frame control point
            verts.push_back(PolyVertex{v->basePoint.x, v->basePoint.y,
                                       is3d ? 0.0 : v->bulge});
        }
        const bool closed = (e.flags & 1) != 0;
        AddPolylineVerts(verts, closed, world, ctx, e.extPoint, false, nullptr);
    }

    void AddSpline(const DRW_Spline& e, const Mat2& world, const StyleCtx& ctx) {
        std::vector<Vec2> pts = SampleSpline(e);
        DedupConsecutive(pts);
        if (pts.size() < 2) return;
        AddPath(std::move(pts), false, StrokeStyle(ctx), world);
    }

    void AddPoint(const DRW_Coord& p, const Mat2& world, const StyleCtx& ctx) {
        if (!IsFinite(p)) return;
        const Vec2 q = world.apply(p.x, p.y);
        if (!IsFinite(q) || points_.size() >= kMaxPoints) return;
        PointShape s;
        s.p = q;
        s.rgb = ctx.rgb;
        s.bbox.add(q);
        points_.push_back(s);
    }

    void AddSolid(const DRW_Trace& e, bool isTrace, const Mat2& world,
                  const StyleCtx& ctx) {
        std::vector<Vec2> pts;
        auto put = [&](const DRW_Coord& c) {
            if (IsFinite(c)) pts.push_back(Vec2{c.x, c.y});
        };
        put(e.basePoint);
        put(e.secPoint);
        put(e.fourPoint);
        put(e.thirdPoint);
        if (pts.size() < 3) return;
        if (isTrace) {
            AddPath(std::vector<Vec2>(pts), true, StrokeStyle(ctx), world);
            return;
        }
        std::vector<std::vector<Vec2>> loops;
        loops.push_back(std::move(pts));
        const double lum =
            (0.2126 * ctx.rgb.r + 0.7152 * ctx.rgb.g + 0.0722 * ctx.rgb.b) / 255.0;
        AddFill(std::move(loops), ctx.rgb, lum < 0.32 ? 235 : 200, world);
    }

    void Add3dFace(const DRW_3Dface& e, const Mat2& world, const StyleCtx& ctx) {
        std::vector<Vec2> pts;
        auto put = [&](const DRW_Coord& c) {
            if (IsFinite(c)) pts.push_back(Vec2{c.x, c.y});
        };
        put(e.basePoint);
        put(e.secPoint);
        put(e.thirdPoint);
        if (IsFinite(e.fourPoint)) put(e.fourPoint);
        if (pts.size() < 2) return;
        AddPath(std::move(pts), pts.size() >= 3, StrokeStyle(ctx), world);
    }

    void AddLeader(const DRW_Leader& e, const Mat2& world, const StyleCtx& ctx) {
        if (e.vertexlist.size() < 2) return;
        std::vector<Vec2> pts;
        pts.reserve(e.vertexlist.size());
        for (const auto& v : e.vertexlist) {
            if (v) pts.push_back(Vec2{v->x, v->y});
        }
        if (pts.size() >= 2) AddPath(std::move(pts), false, StrokeStyle(ctx), world);
    }

    void AddText(const DRW_Text& t, bool isMText, const Mat2& world,
                 const StyleCtx& ctx) {
        if (!std::isfinite(t.height) || t.height <= 0.0) return;
        if (texts_.size() >= kMaxTexts) return;
        std::wstring clean = CleanCadText(t.text, isMText);
        if (clean.find_first_not_of(L" \t\n") == std::wstring::npos) return;

        Vec2 localAnchor{t.basePoint.x, t.basePoint.y};
        int halign = 0;
        int valign = 0;
        double lineStep = 1.25;
        if (isMText) {
            const auto* mt = static_cast<const DRW_MText*>(&t);
            if (std::isfinite(mt->interlin) && mt->interlin > 0.0) {
                lineStep = std::max(0.7, std::min(4.0, mt->interlin * 1.35));
            }
            int attach = std::clamp(t.textgen, 1, 9);
            halign = (attach - 1) % 3;
            const int row = (attach - 1) / 3;
            valign = row;  // 0 top, 1 middle, 2 bottom
        } else {
            const int ah = static_cast<int>(t.alignH);
            const int av = static_cast<int>(t.alignV);
            const bool hasSecond = (ah != 0 || av != 0) && IsFinite(t.secPoint);
            if (hasSecond) localAnchor = Vec2{t.secPoint.x, t.secPoint.y};
            if (ah == 1) halign = 1;
            else if (ah == 2 || ah == 3 || ah == 5) halign = 2;
            else if (ah == 4) halign = 1;
            if (av == 1) valign = 2;
            else if (av == 2) valign = 1;
            else if (av == 3) valign = 0;
            else valign = 3;  // baseline
            if (ah == 4 && av == 0) valign = 1;
            if (ah == 3 || ah == 5) valign = 1;
            lineStep = 1.25;
        }
        if (!IsFinite(localAnchor)) return;

        const double angRad = std::isfinite(t.angle) ? t.angle * kPi / 180.0 : 0.0;
        // Height direction (world) = linear(world) * rotated local Y axis.
        const double syx = world.a * (-std::sin(angRad)) + world.c * std::cos(angRad);
        const double syy = world.b * (-std::sin(angRad)) + world.d * std::cos(angRad);
        const double heightScale = std::hypot(syx, syy);
        if (!std::isfinite(heightScale) || heightScale < 1e-12) return;

        // World angle of the text's local X axis.
        const double xx = world.a * std::cos(angRad) + world.c * std::sin(angRad);
        const double xy = world.b * std::cos(angRad) + world.d * std::sin(angRad);
        const double worldAngle = std::atan2(xy, xx) * 180.0 / kPi;

        TextShape ts;
        ts.text = std::move(clean);
        ts.anchor = world.apply(localAnchor.x, localAnchor.y);
        ts.height = t.height * heightScale;
        ts.angleDeg = worldAngle;
        ts.widthScale = (std::isfinite(t.widthscale) && t.widthscale > 0.05)
                            ? std::min(10.0, t.widthscale)
                            : 1.0;
        ts.lineStep = lineStep;
        ts.halign = halign;
        ts.valign = valign;
        ts.rgb = ctx.rgb;
        if (!IsFinite(ts.anchor) || !std::isfinite(ts.height) || ts.height <= 0.0) {
            return;
        }

        // Conservative bounding box for layout (keeps text from drifting off-frame).
        double maxW = 0.0;
        int lines = 1;
        std::size_t lineStart = 0;
        for (std::size_t i = 0; i <= ts.text.size(); ++i) {
            if (i == ts.text.size() || ts.text[i] == L'\n') {
                maxW = std::max(maxW, ApproxTextWidth(ts.text.substr(lineStart, i - lineStart),
                                                      ts.height * ts.widthScale));
                ++lines;
                lineStart = i + 1;
            }
        }
        --lines;
        const double totalH = ts.height * (1.0 + (lines - 1) * ts.lineStep);
        double x0 = 0.0, x1 = maxW;
        if (halign == 1) {
            x0 = -maxW * 0.5;
            x1 = maxW * 0.5;
        } else if (halign == 2) {
            x0 = -maxW;
            x1 = 0.0;
        }
        double yTop = 0.0, yBot = -ts.height;
        if (valign == 1) {
            yTop = totalH * 0.5;
            yBot = -totalH * 0.5;
        } else if (valign == 2) {
            yTop = totalH;
            yBot = 0.0;
        } else if (valign == 3) {
            yTop = ts.height * 0.82;
            yBot = -ts.height * 0.25;
        }
        const double ca = std::cos(angRad), sa = std::sin(angRad);
        const double corners[4][2] = {{x0, yBot}, {x1, yBot}, {x1, yTop}, {x0, yTop}};
        for (const auto& c : corners) {
            const Vec2 wp = world.apply(localAnchor.x + c[0] * ca - c[1] * sa,
                                        localAnchor.y + c[0] * sa + c[1] * ca);
            ts.bbox.add(wp);
        }
        if (!ts.bbox.valid()) return;
        texts_.push_back(std::move(ts));
    }

    void AddInsert(const DRW_Insert& e, const Mat2& world, const StyleCtx& ctx,
                   int depth, std::vector<std::string>& stack) {
        if (!IsFinite(e.basePoint)) return;
        const std::string key = UpperAscii(e.name);
        if (key.empty()) return;
        auto bit = doc_.blocks.find(key);
        if (bit == doc_.blocks.end()) return;
        if (std::find(stack.begin(), stack.end(), key) != stack.end()) return;
        if (!std::isfinite(e.xscale) || !std::isfinite(e.yscale) ||
            std::fabs(e.xscale) < 1e-12 || std::fabs(e.yscale) < 1e-12) {
            return;
        }
        const int cols = std::clamp(e.colcount, 1, 200);
        const int rows = std::clamp(e.rowcount, 1, 200);
        if (static_cast<long long>(cols) * rows > 4000) return;
        const double colspace = std::isfinite(e.colspace) ? e.colspace : 0.0;
        const double rowspace = std::isfinite(e.rowspace) ? e.rowspace : 0.0;
        const double angle = std::isfinite(e.angle) ? e.angle : 0.0;
        const BlockDef& block = bit->second;
        const Mat2 baseInv = Mat2::translate(-block.baseX, -block.baseY);
        const Mat2 insBase = world * Mat2::translate(e.basePoint.x, e.basePoint.y) *
                             Mat2::rotateRad(angle) * Mat2::scale(e.xscale, e.yscale);
        stack.push_back(key);
        for (int r = 0; r < rows && !overflow_; ++r) {
            for (int c = 0; c < cols && !overflow_; ++c) {
                if (depth > kMaxDepth) break;
                const Mat2 m = insBase * Mat2::translate(c * colspace, r * rowspace) * baseInv;
                if (!m.isFinite()) continue;
                FlattenItems(block.items, m, ctx, true, depth + 1, stack);
            }
        }
        stack.pop_back();
    }

    void AddHatch(const DRW_Hatch& h, const Mat2& world, const StyleCtx& ctx) {
        if (h.looplist.empty()) return;
        std::vector<std::vector<Vec2>> loops;
        loops.reserve(h.looplist.size());
        std::size_t total = 0;
        for (const auto& lptr : h.looplist) {
            if (!lptr) continue;
            std::vector<Vec2> loop;
            for (const auto& eptr : lptr->objlist) {
                if (!eptr) continue;
                AppendHatchBoundary(h, *eptr, loop);
                if (loop.size() > 16000 || total + loop.size() > 40000) {
                    overflow_ = true;
                    break;
                }
            }
            DedupConsecutive(loop);
            if (loop.size() >= 2) {
                // Collapse explicit duplicate closing point.
                const double dx = loop.front().x - loop.back().x;
                const double dy = loop.front().y - loop.back().y;
                if (dx * dx + dy * dy < 1e-24) loop.pop_back();
            }
            if (loop.size() >= 3) {
                total += loop.size();
                loops.push_back(std::move(loop));
            }
        }
        if (loops.empty()) return;

        if (h.solid) {
            const double lum =
                (0.2126 * ctx.rgb.r + 0.7152 * ctx.rgb.g + 0.0722 * ctx.rgb.b) / 255.0;
            AddFill(std::vector<std::vector<Vec2>>(loops), ctx.rgb,
                    lum < 0.32 ? 220 : 185, world);
        } else {
            // Pattern hatches: a faint fill plus the boundary outlines reads well
            // at thumbnail size without rasterising individual pattern lines.
            AddFill(std::vector<std::vector<Vec2>>(loops), ctx.rgb, 24, world);
            for (const auto& loop : loops) {
                AddPath(std::vector<Vec2>(loop), true,
                        StrokeStyle(ctx, 0.82f, 210), world);
            }
        }
    }

    void AppendHatchBoundary(const DRW_Hatch& h, const DRW_Entity& ent,
                             std::vector<Vec2>& out) {
        auto mapOcs = [&h](double x, double y) -> Vec2 {
            const DRW_Coord w = h.boundaryPointToWcs(DRW_Coord{x, y, 0.0});
            return Vec2{w.x, w.y};
        };
        switch (ent.eType) {
            case DRW::LINE: {
                const auto& e = static_cast<const DRW_Line&>(ent);
                Vec2 a = mapOcs(e.basePoint.x, e.basePoint.y);
                Vec2 b = mapOcs(e.secPoint.x, e.secPoint.y);
                if (IsFinite(a)) out.push_back(a);
                if (IsFinite(b)) out.push_back(b);
                break;
            }
            case DRW::ARC: {
                const auto& e = static_cast<const DRW_Arc&>(ent);
                if (!std::isfinite(e.radious) || e.radious <= 0.0) break;
                double start = e.staangle;
                double end = e.endangle;
                double sweep = end - start;
                if (e.isccw == 0) {
                    const double t = start;
                    start = end;
                    end = t;
                    sweep = -std::fabs(sweep);
                } else if (sweep <= 0.0) {
                    sweep += kTwoPi;
                }
                if (std::fabs(sweep) <= 1e-9) sweep = kTwoPi;
                std::vector<Vec2> ocs = SampleArc(e.basePoint.x, e.basePoint.y,
                                                  e.radious, start, sweep, 64);
                for (const auto& p : ocs) {
                    Vec2 w = mapOcs(p.x, p.y);
                    if (IsFinite(w)) out.push_back(w);
                }
                break;
            }
            case DRW::ELLIPSE: {
                const auto& e = static_cast<const DRW_Ellipse&>(ent);
                const double ratio = std::fabs(e.ratio);
                if (!IsFinite(e.basePoint) || !IsFinite(e.secPoint) ||
                    !std::isfinite(ratio) || ratio < 1e-9) {
                    break;
                }
                double a0 = e.staparam;
                double a1 = e.endparam;
                double sweep = a1 - a0;
                if (std::fabs(sweep) <= 1e-9) sweep = kTwoPi;
                const bool full = std::fabs(std::fabs(sweep) - kTwoPi) < 1e-4;
                const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / kTwoPi * 64.0)), 6, 96);
                for (int i = 0; i <= segs; ++i) {
                    if (full && i == segs) break;
                    const double t = a0 + sweep * static_cast<double>(i) / segs;
                    const double c = std::cos(t), s = std::sin(t);
                    Vec2 w = mapOcs(e.basePoint.x + e.secPoint.x * c - e.secPoint.y * s * ratio,
                                    e.basePoint.y + e.secPoint.y * c + e.secPoint.x * s * ratio);
                    if (IsFinite(w)) out.push_back(w);
                }
                break;
            }
            case DRW::SPLINE: {
                const auto& e = static_cast<const DRW_Spline&>(ent);
                for (const auto& p : SampleSpline(e)) {
                    Vec2 w = mapOcs(p.x, p.y);
                    if (IsFinite(w)) out.push_back(w);
                }
                break;
            }
            case DRW::LWPOLYLINE: {
                const auto& e = static_cast<const DRW_LWPolyline&>(ent);
                if (e.vertlist.empty()) break;
                std::vector<PolyVertex> verts;
                verts.reserve(e.vertlist.size());
                for (const auto& v : e.vertlist) {
                    if (v) verts.push_back(PolyVertex{v->x, v->y, v->bulge});
                }
                if (verts.empty()) break;
                std::vector<Vec2> pts;
                Vec2 first = mapOcs(verts[0].x, verts[0].y);
                if (IsFinite(first)) out.push_back(first);
                for (std::size_t i = 0; i + 1 < verts.size(); ++i) {
                    AppendBulgeSegment(pts, verts[i], verts[i + 1], mapOcs);
                }
                AppendBulgeSegment(pts, verts.back(), verts.front(), mapOcs);
                for (const auto& p : pts) {
                    if (IsFinite(p)) out.push_back(p);
                }
                break;
            }
            case DRW::POINT: {
                const auto& e = static_cast<const DRW_Point&>(ent);
                Vec2 w = mapOcs(e.basePoint.x, e.basePoint.y);
                if (IsFinite(w)) out.push_back(w);
                break;
            }
            default:
                break;
        }
    }
};

// -------------------------- GDI+ lifecycle --------------------------------

ULONG_PTR g_gdiplusToken = 0;
INIT_ONCE g_gdiplusOnce = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitGdiplusOnce(PINIT_ONCE, PVOID, PVOID*) {
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) != Gdiplus::Ok) {
        g_gdiplusToken = 0;
        return FALSE;
    }
    return TRUE;
}

bool EnsureGdiplus() {
    InitOnceExecuteOnce(&g_gdiplusOnce, InitGdiplusOnce, nullptr, nullptr);
    return g_gdiplusToken != 0;
}

Gdiplus::Color ToGdip(const Rgb& c, std::uint8_t a = 255) {
    return Gdiplus::Color(a, c.r, c.g, c.b);
}

BBox ComputeRobustBounds(const Flattener& f) {
    std::vector<BBox> boxes;
    boxes.reserve(f.strokes_.size() + f.fills_.size() + f.texts_.size() + f.points_.size());
    for (const auto& s : f.strokes_) if (s.bbox.valid()) boxes.push_back(s.bbox);
    for (const auto& s : f.fills_) if (s.bbox.valid()) boxes.push_back(s.bbox);
    for (const auto& s : f.texts_) if (s.bbox.valid()) boxes.push_back(s.bbox);
    for (const auto& s : f.points_) if (s.bbox.valid()) boxes.push_back(s.bbox);

    BBox full;
    for (const auto& b : boxes) full.add(b);
    if (!full.valid() || boxes.size() <= 4) return full;

    std::vector<double> xs, ys;
    xs.reserve(boxes.size());
    ys.reserve(boxes.size());
    for (const auto& b : boxes) {
        xs.push_back(b.cx());
        ys.push_back(b.cy());
    }
    auto quantile = [](std::vector<double>& v, double q) {
        const std::size_t idx = static_cast<std::size_t>(
            std::clamp(q * static_cast<double>(v.size() - 1), 0.0,
                       static_cast<double>(v.size() - 1)));
        std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(idx), v.end());
        return v[idx];
    };
    std::vector<double> xs2 = xs, ys2 = ys;
    const double xq1 = quantile(xs, 0.25), xq3 = quantile(xs, 0.75);
    const double yq1 = quantile(ys, 0.25), yq3 = quantile(ys, 0.75);
    const double xiqr = std::max(1e-12, xq3 - xq1);
    const double yiqr = std::max(1e-12, yq3 - yq1);
    const double xminFence = xq1 - 3.5 * xiqr;
    const double xmaxFence = xq3 + 3.5 * xiqr;
    const double yminFence = yq1 - 3.5 * yiqr;
    const double ymaxFence = yq3 + 3.5 * yiqr;

    BBox core;
    for (const auto& b : boxes) {
        const double cx = b.cx();
        const double cy = b.cy();
        if (cx >= xminFence && cx <= xmaxFence && cy >= yminFence && cy <= ymaxFence) {
            core.add(b);
        }
    }
    if (!core.valid()) return full;

    // Grow the core to include nearby connected content (e.g. title blocks),
    // while isolated stray entities far away do not distort the thumbnail.
    for (int iter = 0; iter < 3; ++iter) {
        const double margin = 0.22 * std::max(core.width(), core.height());
        BBox grown = core;
        for (const auto& b : boxes) {
            if (b.x1 >= core.x0 - margin && b.x0 <= core.x1 + margin &&
                b.y1 >= core.y0 - margin && b.y0 <= core.y1 + margin) {
                grown.add(b);
            }
        }
        if (grown.width() == core.width() && grown.height() == core.height() &&
            grown.x0 == core.x0 && grown.y0 == core.y0) {
            break;
        }
        core = grown;
    }
    if (!core.valid()) return full;
    return core;
}

struct Projector {
    double cx = 0.0;
    double cy = 0.0;
    double scale = 1.0;
    double size = 0.0;
    Vec2 toPixel(double x, double y) const {
        return Vec2{size * 0.5 + (x - cx) * scale,
                    size * 0.5 - (y - cy) * scale};
    }
    Vec2 toPixel(const Vec2& p) const { return toPixel(p.x, p.y); }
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

std::unique_ptr<Gdiplus::Bitmap> RenderBitmap(const Document& doc, int size,
                                              bool* hadGeometry) {
    if (hadGeometry) *hadGeometry = false;
    if (size < 8) return nullptr;
    if (!EnsureGdiplus()) return nullptr;

    Flattener flat(doc);
    flat.Run();
    const bool hasAny = !flat.strokes_.empty() || !flat.fills_.empty() ||
                        !flat.points_.empty() || !flat.texts_.empty();
    if (hadGeometry) *hadGeometry = hasAny;
    if (!hasAny) return nullptr;

    const BBox bounds = ComputeRobustBounds(flat);
    if (!bounds.valid()) return nullptr;

    Projector proj;
    proj.size = static_cast<double>(size);
    proj.cx = bounds.cx();
    proj.cy = bounds.cy();
    const double margin = std::max(9.0, size * 0.062);
    const double avail = std::max(1.0, size - 2.0 * margin);
    const double bw = std::max(bounds.width(), 1e-12);
    const double bh = std::max(bounds.height(), 1e-12);
    proj.scale = std::min(avail / bw, avail / bh);
    if (!std::isfinite(proj.scale) || proj.scale <= 0.0) proj.scale = 1.0;

    auto bmp = std::make_unique<Gdiplus::Bitmap>(size, size, PixelFormat32bppPARGB);
    if (bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Graphics g(bmp.get());
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

    // Paper background with a very soft top-to-bottom warmth.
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

    const float baseW = std::max(1.0f, static_cast<float>(size) / 256.0f * 1.16f);
    const double pad = 4.0;
    const double lo = -pad;
    const double hi = size + pad;

    // ---- Fills -------------------------------------------------------------
    struct FillKey {
        std::uint32_t rgb;
        std::uint8_t alpha;
        bool operator<(const FillKey& o) const {
            if (rgb != o.rgb) return rgb < o.rgb;
            return alpha < o.alpha;
        }
    };
    std::map<FillKey, std::unique_ptr<Gdiplus::GraphicsPath>> fillGroups;
    for (const auto& f : flat.fills_) {
        if (f.alpha < 3) continue;
        FillKey key{PackRgb(f.rgb), f.alpha};
        auto& path = fillGroups[key];
        if (!path) {
            path = std::make_unique<Gdiplus::GraphicsPath>(Gdiplus::FillModeAlternate);
            path->SetFillMode(Gdiplus::FillModeAlternate);
        }
        for (const auto& loop : f.loops) {
            if (loop.size() < 3) continue;
            std::vector<Gdiplus::PointF> pts;
            pts.reserve(loop.size());
            for (const Vec2& p : loop) {
                const Vec2 q = proj.toPixel(p);
                pts.push_back(Gdiplus::PointF(static_cast<float>(q.x),
                                              static_cast<float>(q.y)));
            }
            path->AddPolygon(pts.data(), static_cast<INT>(pts.size()));
        }
    }
    for (auto& kv : fillGroups) {
        if (kv.second->GetPointCount() < 3) continue;
        const int r = static_cast<int>((kv.first.rgb >> 16) & 0xFF);
        const int gg = static_cast<int>((kv.first.rgb >> 8) & 0xFF);
        const int b = static_cast<int>(kv.first.rgb & 0xFF);
        Gdiplus::SolidBrush brush(Gdiplus::Color(kv.first.alpha, r, gg, b));
        g.FillPath(&brush, kv.second.get());
    }

    // ---- Strokes -----------------------------------------------------------
    struct StrokeKey {
        std::uint32_t rgb;
        std::uint8_t alpha;
        int wclass;
        int dash;
        bool operator<(const StrokeKey& o) const {
            if (rgb != o.rgb) return rgb < o.rgb;
            if (alpha != o.alpha) return alpha < o.alpha;
            if (wclass != o.wclass) return wclass < o.wclass;
            return dash < o.dash;
        }
    };
    std::map<StrokeKey, std::unique_ptr<Gdiplus::GraphicsPath>> strokeGroups;
    for (const auto& s : flat.strokes_) {
        // Project bounding box for cheap off-canvas rejection.
        const Vec2 b0 = proj.toPixel(s.bbox.x0, s.bbox.y0);
        const Vec2 b1 = proj.toPixel(s.bbox.x1, s.bbox.y1);
        const double minx = std::min(b0.x, b1.x), maxx = std::max(b0.x, b1.x);
        const double miny = std::min(b0.y, b1.y), maxy = std::max(b0.y, b1.y);
        if (maxx < lo || minx > hi || maxy < lo || miny > hi) continue;

        const int wclass = std::clamp(
            static_cast<int>(std::lround(s.style.widthMul * 10.0f)) - 8, 0, 6);
        StrokeKey key{PackRgb(s.style.rgb), s.style.alpha, wclass, s.style.dash};
        auto& path = strokeGroups[key];
        if (!path) path = std::make_unique<Gdiplus::GraphicsPath>();
        std::vector<Gdiplus::PointF> pts;
        pts.reserve(s.pts.size());
        for (const Vec2& p : s.pts) {
            const Vec2 q = proj.toPixel(p);
            pts.push_back(Gdiplus::PointF(static_cast<float>(q.x),
                                          static_cast<float>(q.y)));
        }
        if (pts.size() < 2) continue;
        if (s.closed && pts.size() >= 3) {
            path->AddPolygon(pts.data(), static_cast<INT>(pts.size()));
        } else {
            // GDI+ appends AddLine/AddLines to the current open figure and would
            // join the previous stroke's last point to this stroke's first point.
            // Start an independent figure for every stroke.
            path->StartFigure();
            if (s.closed && pts.size() == 2) {
                path->AddLine(pts[0], pts[1]);
            } else {
                path->AddLines(pts.data(), static_cast<INT>(pts.size()));
            }
        }
    }
    for (auto& kv : strokeGroups) {
        if (kv.second->GetPointCount() < 2) continue;
        const int r = static_cast<int>((kv.first.rgb >> 16) & 0xFF);
        const int gg = static_cast<int>((kv.first.rgb >> 8) & 0xFF);
        const int b = static_cast<int>(kv.first.rgb & 0xFF);
        const float mul = 0.86f + static_cast<float>(kv.first.wclass) * 0.14f;
        const float width = std::max(1.0f, baseW * mul);
        Gdiplus::Pen pen(Gdiplus::Color(kv.first.alpha, r, gg, b), width);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        if (kv.first.dash == 1) {
            const Gdiplus::REAL dash[] = {3.6f, 2.6f};
            pen.SetDashPattern(dash, 2);
            pen.SetDashCap(Gdiplus::DashCapFlat);
            pen.SetStartCap(Gdiplus::LineCapFlat);
            pen.SetEndCap(Gdiplus::LineCapFlat);
        } else if (kv.first.dash == 2) {
            const Gdiplus::REAL dash[] = {7.5f, 2.4f, 1.2f, 2.4f};
            pen.SetDashPattern(dash, 4);
            pen.SetDashCap(Gdiplus::DashCapFlat);
            pen.SetStartCap(Gdiplus::LineCapFlat);
            pen.SetEndCap(Gdiplus::LineCapFlat);
        } else {
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
        }
        g.DrawPath(&pen, kv.second.get());
    }

    // ---- Points ------------------------------------------------------------
    {
        const float dotR = std::max(1.0f, baseW * 1.05f);
        std::map<std::uint32_t, std::unique_ptr<Gdiplus::SolidBrush>> brushes;
        for (const auto& p : flat.points_) {
            const Vec2 q = proj.toPixel(p.p);
            if (q.x < lo || q.x > hi || q.y < lo || q.y > hi) continue;
            const std::uint32_t rgb = PackRgb(p.rgb);
            auto& br = brushes[rgb];
            if (!br) {
                br = std::make_unique<Gdiplus::SolidBrush>(
                    Gdiplus::Color(255, static_cast<BYTE>((rgb >> 16) & 0xFF),
                                   static_cast<BYTE>((rgb >> 8) & 0xFF),
                                   static_cast<BYTE>(rgb & 0xFF)));
            }
            g.FillEllipse(br.get(), static_cast<float>(q.x - dotR),
                          static_cast<float>(q.y - dotR), dotR * 2.0f, dotR * 2.0f);
        }
    }

    // ---- Text --------------------------------------------------------------
    if (!flat.texts_.empty()) {
        std::map<int, std::unique_ptr<Gdiplus::Font>> fontCache;
        auto family = std::make_unique<Gdiplus::FontFamily>(L"Microsoft YaHei UI");
        if (family->GetLastStatus() != Gdiplus::Ok) {
            family = std::make_unique<Gdiplus::FontFamily>(L"Arial");
        }
        if (family->GetLastStatus() != Gdiplus::Ok) family.reset();
        if (family) {
        for (const auto& t : flat.texts_) {
            const double pixH = t.height * proj.scale;
            if (!std::isfinite(pixH) || pixH < 2.1 || pixH > size * 2.5) continue;
            const Vec2 a = proj.toPixel(t.anchor);
            if (a.x < -size || a.x > size * 2.0 || a.y < -size || a.y > size * 2.0) {
                continue;
            }
            // Break into lines.
            std::vector<std::wstring> lines;
            std::size_t start = 0;
            while (start <= t.text.size()) {
                std::size_t nl = t.text.find(L'\n', start);
                if (nl == std::wstring::npos) nl = t.text.size();
                if (nl > start) lines.push_back(t.text.substr(start, nl - start));
                if (nl == t.text.size()) break;
                start = nl + 1;
            }
            if (lines.empty()) continue;

            const float fontPx = static_cast<float>(std::clamp(pixH * 1.22, 5.0, 420.0));
            const int fcKey = static_cast<int>(std::lround(fontPx * 2.0f));
            auto& font = fontCache[fcKey];
            if (!font) {
                const Gdiplus::REAL fsize = static_cast<Gdiplus::REAL>(fcKey) / 2.0f;
                font = std::make_unique<Gdiplus::Font>(family.get(), fsize,
                                                       Gdiplus::FontStyleRegular,
                                                       Gdiplus::UnitPixel);
                if (font->GetLastStatus() != Gdiplus::Ok) font.reset();
            }
            if (!font) continue;

            Gdiplus::StringFormat fmt;
            fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap |
                               Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
            fmt.SetTrimming(Gdiplus::StringTrimmingNone);
            if (t.halign == 1) fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            else if (t.halign == 2) fmt.SetAlignment(Gdiplus::StringAlignmentFar);
            else fmt.SetAlignment(Gdiplus::StringAlignmentNear);
            fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);

            const int nLines = static_cast<int>(lines.size());
            const double totalH = pixH * (1.0 + (nLines - 1) * t.lineStep);
            double topY = 0.0;  // offset of first line's em top from anchor
            if (t.valign == 1) topY = totalH * 0.5 - totalH;  // center block
            else if (t.valign == 2) topY = -totalH;           // bottom
            else if (t.valign == 3) topY = -pixH * 1.06;      // baseline
            else topY = 0.0;                                   // top
            // t.valign==1: block spans [anchor-totalH/2, anchor+totalH/2].
            if (t.valign == 1) topY = -totalH * 0.5;
            // If valign==2 bottom: block above anchor: topY=-totalH. OK.

            Gdiplus::GraphicsState state = g.Save();
            g.TranslateTransform(static_cast<float>(a.x), static_cast<float>(a.y));
            if (std::fabs(t.angleDeg) > 1e-6) {
                g.RotateTransform(static_cast<float>(-t.angleDeg));
            }
            if (std::fabs(t.widthScale - 1.0) > 1e-4) {
                g.ScaleTransform(static_cast<float>(t.widthScale), 1.0f);
            }
            Gdiplus::SolidBrush brush(ToGdip(t.rgb, 255));
            for (int li = 0; li < nLines; ++li) {
                const float y = static_cast<float>(topY + li * pixH * t.lineStep);
                g.DrawString(lines[static_cast<std::size_t>(li)].c_str(), -1, font.get(),
                             Gdiplus::PointF(0.0f, y), &fmt, &brush);
            }
            g.Restore(state);
        }
        }
    }

    return bmp;
}

}  // namespace

bool InitGraphics() {
    return EnsureGdiplus();
}

bool RenderThumbnail(const Document& doc, int size, HBITMAP* outBitmap) {
    if (!outBitmap) return false;
    *outBitmap = nullptr;
    size = std::clamp(size, 8, 2048);
    bool hadGeometry = false;
    auto bmp = RenderBitmap(doc, size, &hadGeometry);
    if (!bmp) return false;
    HBITMAP hbm = nullptr;
    const Gdiplus::Status st = bmp->GetHBITMAP(Gdiplus::Color(255, 255, 255), &hbm);
    if (st != Gdiplus::Ok || !hbm) return false;
    *outBitmap = hbm;
    return true;
}

bool RenderThumbnailPng(const Document& doc, int size, const wchar_t* pngPath) {
    if (!pngPath) return false;
    size = std::clamp(size, 8, 2048);
    bool hadGeometry = false;
    auto bmp = RenderBitmap(doc, size, &hadGeometry);
    if (!bmp) return false;
    CLSID pngClsid{};
    if (GetEncoderClsid(L"image/png", &pngClsid) < 0) return false;
    return bmp->Save(pngPath, &pngClsid, nullptr) == Gdiplus::Ok;
}

bool RenderThumbnailAndSave(const Document& doc, int size,
                            const wchar_t* cachePngPath, HBITMAP* outBitmap) {
    if (!outBitmap) return false;
    *outBitmap = nullptr;
    size = std::clamp(size, 8, 2048);
    bool hadGeometry = false;
    auto bmp = RenderBitmap(doc, size, &hadGeometry);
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

bool LoadThumbnailFromPng(const wchar_t* pngPath, int size, HBITMAP* outBitmap) {
    if (!outBitmap || !pngPath) return false;
    *outBitmap = nullptr;
    if (!EnsureGdiplus()) return false;
    Gdiplus::Bitmap bmp(pngPath, FALSE);
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    if (static_cast<int>(bmp.GetWidth()) != size ||
        static_cast<int>(bmp.GetHeight()) != size) {
        return false;
    }
    HBITMAP hbm = nullptr;
    if (bmp.GetHBITMAP(Gdiplus::Color(255, 255, 255), &hbm) != Gdiplus::Ok || !hbm) {
        return false;
    }
    *outBitmap = hbm;
    return true;
}

}  // namespace cad