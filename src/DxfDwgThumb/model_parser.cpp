// SPDX-License-Identifier: GPL-2.0-or-later
#include "model_document.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cad {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr std::uint32_t kMaxStlTriangles = 250000;
constexpr std::size_t kMaxStepCurves = 30000;
constexpr std::size_t kMaxStepPoints = 1500000;
constexpr std::size_t kMaxStepTriangles = 300000;

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(const Vec3& a) {
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}
inline bool Normalize(Vec3& a) {
    const double len = Length(a);
    if (!std::isfinite(len) || len < 1e-14) return false;
    a.x /= len;
    a.y /= len;
    a.z /= len;
    return true;
}

// ------------------------------- STL --------------------------------------

inline std::uint32_t ReadU32LE(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

inline float ReadF32LE(const std::uint8_t* p) {
    const std::uint32_t u = ReadU32LE(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

bool ValidTriangle(const Vec3& a, const Vec3& b, const Vec3& c) {
    if (!Finite(a) || !Finite(b) || !Finite(c)) return false;
    const Vec3 n = Cross(b - a, c - a);
    const double area2 = Length(n);
    if (!std::isfinite(area2)) return false;
    const double scale = std::max({Length(b - a), Length(c - a), Length(c - b), 1e-12});
    return area2 > scale * scale * 1e-12;
}

bool ParseStlBinary(const std::uint8_t* data, std::size_t size, ModelDocument& doc) {
    if (size < 84) return false;
    const std::uint32_t count = ReadU32LE(data + 80);
    if (count == 0) return false;
    const std::uint64_t need = 84ull + 50ull * static_cast<std::uint64_t>(count);
    if (need > static_cast<std::uint64_t>(size)) return false;

    const std::uint32_t stride =
        count > kMaxStlTriangles ? (count + kMaxStlTriangles - 1u) / kMaxStlTriangles : 1u;
    doc.triangles.reserve(std::min<std::uint32_t>(count, kMaxStlTriangles));
    for (std::uint32_t i = 0; i < count; i += stride) {
        const std::uint8_t* p = data + 84ull + 50ull * static_cast<std::uint64_t>(i) + 12ull;
        ModelTri t;
        t.a = {ReadF32LE(p + 0), ReadF32LE(p + 4), ReadF32LE(p + 8)};
        t.b = {ReadF32LE(p + 12), ReadF32LE(p + 16), ReadF32LE(p + 20)};
        t.c = {ReadF32LE(p + 24), ReadF32LE(p + 28), ReadF32LE(p + 32)};
        if (ValidTriangle(t.a, t.b, t.c)) doc.triangles.push_back(t);
    }
    doc.truncated = stride > 1u;
    return !doc.triangles.empty();
}

bool ReadAsciiDouble(const std::uint8_t* data, std::size_t size, std::size_t& pos, double& out) {
    while (pos < size && static_cast<unsigned char>(data[pos]) <= ' ') ++pos;
    char buf[80];
    std::size_t n = 0;
    while (pos < size && static_cast<unsigned char>(data[pos]) > ' ') {
        if (n + 1 < sizeof(buf)) buf[n++] = static_cast<char>(data[pos]);
        ++pos;
    }
    if (n == 0) return false;
    buf[n] = '\0';
    char* endp = nullptr;
    const double v = std::strtod(buf, &endp);
    if (endp == buf || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool ParseStlAscii(const std::uint8_t* data, std::size_t size, ModelDocument& doc) {
    std::size_t pos = 0;
    Vec3 pending[3];
    int nPending = 0;
    bool sawVertex = false;
    bool hitEnd = false;
    while (pos < size) {
        while (pos < size && static_cast<unsigned char>(data[pos]) <= ' ') ++pos;
        if (pos >= size) break;
        const unsigned char c = data[pos];
        if (std::isalpha(c) || c == '_') {
            std::size_t s = pos;
            while (pos < size && (std::isalpha(static_cast<unsigned char>(data[pos])) ||
                                  data[pos] == '_')) {
                ++pos;
            }
            std::string word;
            word.reserve(pos - s);
            for (std::size_t i = s; i < pos; ++i) {
                word.push_back(static_cast<char>(
                    std::tolower(static_cast<unsigned char>(data[i]))));
            }
            if (word == "vertex") {
                Vec3 v;
                if (!ReadAsciiDouble(data, size, pos, v.x) ||
                    !ReadAsciiDouble(data, size, pos, v.y) ||
                    !ReadAsciiDouble(data, size, pos, v.z)) {
                    return false;
                }
                sawVertex = true;
                pending[nPending++] = v;
                if (nPending == 3) {
                    if (ValidTriangle(pending[0], pending[1], pending[2])) {
                        if (doc.triangles.size() < kMaxStlTriangles) {
                            doc.triangles.push_back(ModelTri{pending[0], pending[1], pending[2]});
                        } else {
                            doc.truncated = true;
                            hitEnd = true;
                            break;
                        }
                    }
                    nPending = 0;
                }
            } else if (word == "endsolid") {
                break;
            }
        } else {
            // Skip punctuation / numbers outside vertex records.
            ++pos;
            while (pos < size && static_cast<unsigned char>(data[pos]) > ' ') ++pos;
        }
    }
    return sawVertex && !doc.triangles.empty();
}

// ------------------------------- STEP -------------------------------------

struct SVal {
    enum class Kind : std::uint8_t { Null, Ref, Num, Str, Enum, List, Typed };
    Kind kind = Kind::Null;
    int ref = 0;
    double num = 0.0;
    std::string name;  // enum literal or typed-wrapper keyword
    std::vector<SVal> list;
};

struct SEntity {
    int id = 0;
    std::string type;
    std::vector<SVal> args;
    std::vector<std::pair<std::string, std::vector<SVal>>> comps;
};

bool WantedType(const std::string& t) {
    static const char* kTypes[] = {
        "CARTESIAN_POINT", "DIRECTION",        "VECTOR",          "AXIS2_PLACEMENT_3D",
        "LINE",            "CIRCLE",           "ELLIPSE",         "POLYLINE",
        "TRIMMED_CURVE",   "SURFACE_CURVE",    "SEAM_CURVE",
        "BEZIER_CURVE",    "B_SPLINE_CURVE",   "B_SPLINE_CURVE_WITH_KNOTS",
        "RATIONAL_B_SPLINE_CURVE",             "VERTEX_POINT",    "EDGE_CURVE",
        "ADVANCED_FACE",   "FACE_OUTER_BOUND", "FACE_BOUND",      "EDGE_LOOP",
        "ORIENTED_EDGE",   "VERTEX_LOOP",      "PLANE",           "CYLINDRICAL_SURFACE",
        "CONICAL_SURFACE", "SPHERICAL_SURFACE", "TOROIDAL_SURFACE",
    };
    for (const char* k : kTypes) {
        if (t == k) return true;
    }
    return false;
}

class StepText {
public:
    StepText(const char* begin, const char* end) : p_(begin), end_(end) {}

    const char* p() const { return p_; }
    const char* end() const { return end_; }
    bool eof() const { return p_ >= end_; }

    void Skip() {
        for (;;) {
            while (p_ < end_ && static_cast<unsigned char>(*p_) <= ' ') ++p_;
            if (p_ + 1 < end_ && p_[0] == '/' && p_[1] == '*') {
                p_ += 2;
                while (p_ + 1 < end_ && !(p_[0] == '*' && p_[1] == '/')) ++p_;
                if (p_ + 1 < end_) p_ += 2;
                else p_ = end_;
            } else {
                break;
            }
        }
    }

    bool Consume(char c) {
        Skip();
        if (p_ < end_ && *p_ == c) {
            ++p_;
            return true;
        }
        return false;
    }

    std::string Keyword() {
        Skip();
        const char* s = p_;
        while (p_ < end_ && (std::isalnum(static_cast<unsigned char>(*p_)) || *p_ == '_')) ++p_;
        std::string k(s, p_);
        for (char& ch : k) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return k;
    }

    void SkipString() {
        Skip();
        if (p_ >= end_ || *p_ != '\'') return;
        ++p_;
        while (p_ < end_) {
            if (*p_ == '\'') {
                if (p_ + 1 < end_ && p_[1] == '\'') {
                    p_ += 2;
                    continue;
                }
                ++p_;
                return;
            }
            ++p_;
        }
    }

    bool ParseInt(int& out) {
        Skip();
        if (p_ >= end_ || *p_ != '#') return false;
        ++p_;
        long long v = 0;
        bool any = false;
        while (p_ < end_ && std::isdigit(static_cast<unsigned char>(*p_))) {
            any = true;
            if (v < 2000000000LL) v = v * 10 + (*p_ - '0');
            ++p_;
        }
        if (!any) return false;
        out = static_cast<int>(v);
        return true;
    }

    double ParseNumber() {
        char buf[96];
        std::size_t n = 0;
        while (p_ < end_) {
            const char c = *p_;
            if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'e' ||
                c == 'E') {
                if (n + 1 < sizeof(buf)) buf[n++] = c;
                ++p_;
            } else {
                break;
            }
        }
        buf[n] = '\0';
        char* endp = nullptr;
        const double v = std::strtod(buf, &endp);
        return endp == buf ? 0.0 : v;
    }

    SVal ParseValue() {
        Skip();
        SVal v;
        if (p_ >= end_) return v;
        const char c = *p_;
        if (c == '#') {
            int id = 0;
            if (ParseInt(id)) {
                v.kind = SVal::Kind::Ref;
                v.ref = id;
            }
            return v;
        }
        if (c == '\'') {
            SkipString();
            v.kind = SVal::Kind::Str;
            return v;
        }
        if (c == '(') {
            v.kind = SVal::Kind::List;
            v.list = ParseList();
            return v;
        }
        if (c == '.') {
            if (p_ + 1 < end_ && std::isdigit(static_cast<unsigned char>(p_[1]))) {
                v.kind = SVal::Kind::Num;
                v.num = ParseNumber();
                return v;
            }
            ++p_;
            const char* s = p_;
            while (p_ < end_ && *p_ != '.') ++p_;
            v.kind = SVal::Kind::Enum;
            v.name.assign(s, p_);
            for (char& ch : v.name) {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            if (p_ < end_) ++p_;
            return v;
        }
        if (c == '+' || c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            v.kind = SVal::Kind::Num;
            v.num = ParseNumber();
            return v;
        }
        if (c == '$' || c == '*') {
            ++p_;
            v.kind = SVal::Kind::Null;
            return v;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            const std::string key = Keyword();
            Skip();
            if (p_ < end_ && *p_ == '(') {
                v.kind = SVal::Kind::Typed;
                v.name = key;
                v.list = ParseList();
            } else {
                v.kind = SVal::Kind::Enum;
                v.name = key;
            }
            return v;
        }
        ++p_;
        return v;
    }

    std::vector<SVal> ParseList() {
        std::vector<SVal> out;
        Skip();
        if (p_ >= end_ || *p_ != '(') return out;
        ++p_;
        for (;;) {
            Skip();
            if (p_ >= end_) break;
            if (*p_ == ')') {
                ++p_;
                break;
            }
            out.push_back(ParseValue());
            Skip();
            if (p_ < end_ && *p_ == ',') {
                ++p_;
                continue;
            }
            if (p_ < end_ && *p_ == ')') {
                ++p_;
                break;
            }
            if (p_ < end_ && *p_ != '\'') {
                // Tolerate malformed separators rather than looping forever.
                if (*p_ != '#') ++p_;
            }
        }
        return out;
    }

    // Parses "#id = KEYWORD(args);" or a complex "( K1(...) K2(...) );" entity.
    bool ParseEntity(SEntity& e) {
        int id = 0;
        if (!ParseInt(id)) return false;
        if (!Consume('=')) return false;
        e = SEntity{};
        e.id = id;
        Skip();
        if (p_ < end_ && *p_ == '(') {
            ++p_;
            for (;;) {
                Skip();
                if (p_ >= end_) break;
                if (*p_ == ')') {
                    ++p_;
                    break;
                }
                std::string key = Keyword();
                if (key.empty()) {
                    ++p_;
                    continue;
                }
                Skip();
                std::vector<SVal> args;
                if (p_ < end_ && *p_ == '(') args = ParseList();
                e.comps.emplace_back(std::move(key), std::move(args));
                Skip();
                if (p_ < end_ && *p_ == ',') ++p_;
            }
            Skip();
            if (p_ < end_ && *p_ == ';') ++p_;
            return true;
        }
        e.type = Keyword();
        Skip();
        if (p_ < end_ && *p_ == '(') e.args = ParseList();
        Skip();
        while (p_ < end_ && *p_ != ';') ++p_;
        if (p_ < end_ && *p_ == ';') ++p_;
        return true;
    }

    void SkipStatement() {
        for (;;) {
            Skip();
            if (p_ >= end_) return;
            if (*p_ == '\'') {
                SkipString();
                continue;
            }
            if (*p_ == ';') {
                ++p_;
                return;
            }
            ++p_;
        }
    }

    bool AtEntity() {
        Skip();
        return p_ < end_ && *p_ == '#';
    }

private:
    const char* p_;
    const char* end_;
};

const SVal* Arg(const SEntity* e, std::size_t i) {
    return e && i < e->args.size() ? &e->args[i] : nullptr;
}

const std::vector<SVal>* CompArgs(const SEntity* e, const char* name) {
    if (!e) return nullptr;
    for (const auto& kv : e->comps) {
        if (kv.first == name) return &kv.second;
    }
    return nullptr;
}

double AsNum(const SVal* v, double def = 0.0) {
    if (!v) return def;
    if (v->kind == SVal::Kind::Num) return v->num;
    if ((v->kind == SVal::Kind::Typed || v->kind == SVal::Kind::List) && !v->list.empty()) {
        return AsNum(&v->list.front(), def);
    }
    return def;
}

int AsRef(const SVal* v, int def = 0) {
    if (!v) return def;
    if (v->kind == SVal::Kind::Ref) return v->ref;
    if ((v->kind == SVal::Kind::Typed || v->kind == SVal::Kind::List) && !v->list.empty()) {
        return AsRef(&v->list.front(), def);
    }
    return def;
}

const std::vector<SVal>* AsList(const SVal* v) {
    if (!v) return nullptr;
    if (v->kind == SVal::Kind::List || v->kind == SVal::Kind::Typed) return &v->list;
    return nullptr;
}

bool AsBool(const SVal* v, bool def = false) {
    if (!v || v->kind != SVal::Kind::Enum) return def;
    if (v->name == "T" || v->name == "TRUE") return true;
    if (v->name == "F" || v->name == "FALSE") return false;
    return def;
}

struct Frame {
    Vec3 o;
    Vec3 x{1, 0, 0};
    Vec3 y{0, 1, 0};
    Vec3 z{0, 0, 1};
};

// --------------------------- STEP face meshing -----------------------------

struct P2 {
    double x = 0.0;
    double y = 0.0;
    Vec3 p3;
};

inline double Cross2(const P2& a, const P2& b, const P2& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

inline bool Near2(const P2& a, const P2& b, double eps) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps;
}

double PolygonArea2(const std::vector<P2>& poly) {
    double s = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const P2& a = poly[i];
        const P2& b = poly[(i + 1) % n];
        s += a.x * b.y - b.x * a.y;
    }
    return 0.5 * s;
}

bool PointInPoly(const std::vector<P2>& poly, const P2& q) {
    bool inside = false;
    const std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const P2& a = poly[i];
        const P2& b = poly[j];
        if (((a.y > q.y) != (b.y > q.y)) &&
            (q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x)) {
            inside = !inside;
        }
    }
    return inside;
}

bool OnSegment2(const P2& a, const P2& b, const P2& p, double eps) {
    return p.x >= std::min(a.x, b.x) - eps && p.x <= std::max(a.x, b.x) + eps &&
           p.y >= std::min(a.y, b.y) - eps && p.y <= std::max(a.y, b.y) + eps &&
           std::fabs(Cross2(a, b, p)) <= eps * std::max(1.0, std::fabs(b.x - a.x) + std::fabs(b.y - a.y));
}

bool SegmentsCross(const P2& a, const P2& b, const P2& c, const P2& d, double epsLen,
                   double epsArea) {
    const double d1 = Cross2(a, b, c);
    const double d2 = Cross2(a, b, d);
    const double d3 = Cross2(c, d, a);
    const double d4 = Cross2(c, d, b);
    if (((d1 > epsArea && d2 < -epsArea) || (d1 < -epsArea && d2 > epsArea)) &&
        ((d3 > epsArea && d4 < -epsArea) || (d3 < -epsArea && d4 > epsArea))) {
        return true;
    }
    if (std::fabs(d1) <= epsArea && OnSegment2(a, b, c, epsLen)) return true;
    if (std::fabs(d2) <= epsArea && OnSegment2(a, b, d, epsLen)) return true;
    if (std::fabs(d3) <= epsArea && OnSegment2(c, d, a, epsLen)) return true;
    if (std::fabs(d4) <= epsArea && OnSegment2(c, d, b, epsLen)) return true;
    return false;
}

bool PointInTriInclusive(const P2& a, const P2& b, const P2& c, const P2& p, double tol) {
    const double c1 = Cross2(a, b, p);
    const double c2 = Cross2(b, c, p);
    const double c3 = Cross2(c, a, p);
    return c1 >= -tol && c2 >= -tol && c3 >= -tol;
}

std::vector<P2> CleanLoop2D(std::vector<P2> in, double epsLen, double epsArea) {
    std::vector<P2> a;
    a.reserve(in.size());
    for (const P2& p : in) {
        if (a.empty() || !Near2(p, a.back(), epsLen)) a.push_back(p);
    }
    while (a.size() > 1 && Near2(a.front(), a.back(), epsLen)) a.pop_back();
    for (int guard = 0; guard < 8 && a.size() >= 3; ++guard) {
        std::vector<P2> b;
        b.reserve(a.size());
        bool changed = false;
        const std::size_t n = a.size();
        for (std::size_t i = 0; i < n; ++i) {
            const P2& prev = a[(i + n - 1) % n];
            const P2& cur = a[i];
            const P2& next = a[(i + 1) % n];
            if (Near2(cur, prev, epsLen) || Near2(cur, next, epsLen)) {
                changed = true;
                continue;
            }
            const double cr = Cross2(prev, cur, next);
            const double dot = (cur.x - prev.x) * (next.x - cur.x) +
                               (cur.y - prev.y) * (next.y - cur.y);
            if (std::fabs(cr) <= epsArea && dot > 0.0) {
                changed = true;
                continue;
            }
            b.push_back(cur);
        }
        if (b.size() >= 3) {
            a.swap(b);
        } else {
            break;
        }
        if (!changed) break;
    }
    return a;
}

std::vector<P2> SimplifyLoop2D(std::vector<P2> a, double tol, double epsLen) {
    if (tol <= 0.0 || a.size() <= 3) return a;
    const double tol2 = tol * tol;
    for (int guard = 0; guard < 24; ++guard) {
        const std::size_t n = a.size();
        if (n <= 3) break;
        std::vector<P2> b;
        b.reserve(n);
        bool changed = false;
        bool prevRemoved = false;
        for (std::size_t i = 0; i < n; ++i) {
            const P2& prev = a[(i + n - 1) % n];
            const P2& cur = a[i];
            const P2& next = a[(i + 1) % n];
            if (Near2(cur, prev, epsLen) || Near2(cur, next, epsLen)) {
                changed = true;
                prevRemoved = true;
                continue;
            }
            if (!prevRemoved) {
                const double dx = next.x - prev.x;
                const double dy = next.y - prev.y;
                const double len2 = dx * dx + dy * dy;
                if (len2 > 0.0) {
                    const double t = ((cur.x - prev.x) * dx + (cur.y - prev.y) * dy) / len2;
                    if (t > 0.0 && t < 1.0) {
                        const double ex = cur.x - (prev.x + dx * t);
                        const double ey = cur.y - (prev.y + dy * t);
                        if (ex * ex + ey * ey <= tol2) {
                            changed = true;
                            prevRemoved = true;
                            continue;
                        }
                    }
                }
            }
            b.push_back(cur);
            prevRemoved = false;
        }
        if (b.size() >= 3) {
            if (!changed) break;
            a.swap(b);
        } else {
            break;
        }
    }
    return a;
}

bool BridgeVisible(const P2& m, const P2& p, const std::vector<P2>& outer,
                   const std::vector<std::vector<P2>>& holes, std::size_t firstHole,
                   double epsLen, double epsArea) {
    const auto incident = [&](const P2& a, const P2& b) {
        return Near2(a, m, epsLen) || Near2(b, m, epsLen) ||
               Near2(a, p, epsLen) || Near2(b, p, epsLen);
    };
    const std::size_t on = outer.size();
    for (std::size_t i = 0; i < on; ++i) {
        const P2& a = outer[i];
        const P2& b = outer[(i + 1) % on];
        if (incident(a, b)) continue;
        if (SegmentsCross(m, p, a, b, epsLen, epsArea)) return false;
    }
    for (std::size_t hi = firstHole; hi < holes.size(); ++hi) {
        const auto& h = holes[hi];
        const std::size_t hn = h.size();
        for (std::size_t i = 0; i < hn; ++i) {
            const P2& a = h[i];
            const P2& b = h[(i + 1) % hn];
            if (incident(a, b)) continue;
            if (SegmentsCross(m, p, a, b, epsLen, epsArea)) return false;
        }
    }
    P2 mid{(m.x + p.x) * 0.5, (m.y + p.y) * 0.5, {}};
    if (!PointInPoly(outer, mid)) return false;
    for (std::size_t hi = 0; hi < holes.size(); ++hi) {
        if (holes[hi].size() >= 3 && PointInPoly(holes[hi], mid)) return false;
    }
    return true;
}

bool ValidStepTriangle(const Vec3& a, const Vec3& b, const Vec3& c) {
    if (!Finite(a) || !Finite(b) || !Finite(c)) return false;
    const double area2 = Length(Cross(b - a, c - a));
    if (!std::isfinite(area2)) return false;
    const double scale = std::max({Length(b - a), Length(c - a), Length(c - b), 1e-12});
    return area2 > scale * scale * 1e-12;
}

void EmitStepTriangle(ModelDocument& doc, std::size_t& budget, const Vec3& a, const Vec3& b,
                      const Vec3& c) {
    if (!ValidStepTriangle(a, b, c)) return;
    if (budget == 0) {
        doc.truncated = true;
        return;
    }
    doc.triangles.push_back(ModelTri{a, b, c});
    --budget;
}

void TriangulatePlanar(std::vector<P2> outer, std::vector<std::vector<P2>> holes, double epsLen,
                       double epsArea, ModelDocument& doc, std::size_t& budget) {
    if (outer.size() < 3) return;
    if (PolygonArea2(outer) < 0.0) std::reverse(outer.begin(), outer.end());

    for (std::size_t hi = 0; hi < holes.size(); ++hi) {
        auto& h = holes[hi];
        if (h.size() < 3) continue;
        if (PolygonArea2(h) > 0.0) std::reverse(h.begin(), h.end());

        std::size_t m = 0;
        for (std::size_t i = 1; i < h.size(); ++i) {
            if (h[i].x > h[m].x || (h[i].x == h[m].x && h[i].y > h[m].y)) m = i;
        }
        const P2 M = h[m];

        std::vector<std::pair<double, std::size_t>> order;
        order.reserve(outer.size());
        for (std::size_t i = 0; i < outer.size(); ++i) {
            const double dx = outer[i].x - M.x;
            const double dy = outer[i].y - M.y;
            order.emplace_back(dx * dx + dy * dy, i);
        }
        std::sort(order.begin(), order.end());
        std::size_t bridge = static_cast<std::size_t>(-1);
        for (const auto& cand : order) {
            const P2& P = outer[cand.second];
            if (Near2(M, P, epsLen)) continue;
            if (BridgeVisible(M, P, outer, holes, hi, epsLen, epsArea)) {
                bridge = cand.second;
                break;
            }
        }
        if (bridge == static_cast<std::size_t>(-1)) {
            for (const auto& cand : order) {
                if (!Near2(M, outer[cand.second], epsLen)) {
                    bridge = cand.second;
                    break;
                }
            }
        }
        if (bridge == static_cast<std::size_t>(-1)) continue;

        std::vector<P2> merged;
        merged.reserve(outer.size() + h.size() + 2);
        for (std::size_t i = 0; i <= bridge; ++i) merged.push_back(outer[i]);
        for (std::size_t k = 0; k < h.size(); ++k) merged.push_back(h[(m + k) % h.size()]);
        merged.push_back(h[m]);
        merged.push_back(outer[bridge]);
        for (std::size_t i = bridge + 1; i < outer.size(); ++i) merged.push_back(outer[i]);
        outer.swap(merged);
    }

    if (PolygonArea2(outer) < 0.0) std::reverse(outer.begin(), outer.end());
    std::vector<P2> poly = std::move(outer);
    const int n0 = static_cast<int>(poly.size());
    if (n0 < 3) return;
    std::vector<int> prev(static_cast<std::size_t>(n0));
    std::vector<int> next(static_cast<std::size_t>(n0));
    std::vector<unsigned char> alive(static_cast<std::size_t>(n0), 1);
    for (int i = 0; i < n0; ++i) {
        prev[static_cast<std::size_t>(i)] = (i + n0 - 1) % n0;
        next[static_cast<std::size_t>(i)] = (i + 1) % n0;
    }
    const auto isEar = [&](int i) -> bool {
        const int ip = prev[static_cast<std::size_t>(i)];
        const int in = next[static_cast<std::size_t>(i)];
        if (ip == in) return false;
        const P2& a = poly[static_cast<std::size_t>(ip)];
        const P2& b = poly[static_cast<std::size_t>(i)];
        const P2& c = poly[static_cast<std::size_t>(in)];
        if (Cross2(a, b, c) <= epsArea) return false;
        const double minx = std::min({a.x, b.x, c.x}) - epsLen;
        const double maxx = std::max({a.x, b.x, c.x}) + epsLen;
        const double miny = std::min({a.y, b.y, c.y}) - epsLen;
        const double maxy = std::max({a.y, b.y, c.y}) + epsLen;
        int j = next[static_cast<std::size_t>(in)];
        while (j != ip) {
            const P2& p = poly[static_cast<std::size_t>(j)];
            if (p.x >= minx && p.x <= maxx && p.y >= miny && p.y <= maxy &&
                !Near2(p, a, epsLen) && !Near2(p, b, epsLen) && !Near2(p, c, epsLen) &&
                PointInTriInclusive(a, b, c, p, epsArea)) {
                return false;
            }
            j = next[static_cast<std::size_t>(j)];
        }
        return true;
    };
    const auto unlink = [&](int i) {
        const int ip = prev[static_cast<std::size_t>(i)];
        const int in = next[static_cast<std::size_t>(i)];
        next[static_cast<std::size_t>(ip)] = in;
        prev[static_cast<std::size_t>(in)] = ip;
        alive[static_cast<std::size_t>(i)] = 0;
    };
    const auto emitFan = [&]() {
        int start = -1;
        for (int i = 0; i < n0; ++i) {
            if (alive[static_cast<std::size_t>(i)]) {
                start = i;
                break;
            }
        }
        if (start < 0) return;
        int a = start;
        int b = next[static_cast<std::size_t>(a)];
        int c = next[static_cast<std::size_t>(b)];
        while (c != a) {
            EmitStepTriangle(doc, budget, poly[static_cast<std::size_t>(a)].p3,
                             poly[static_cast<std::size_t>(b)].p3,
                             poly[static_cast<std::size_t>(c)].p3);
            b = c;
            c = next[static_cast<std::size_t>(c)];
        }
    };

    std::vector<int> ears;
    ears.reserve(static_cast<std::size_t>(n0));
    for (int i = 0; i < n0; ++i) {
        if (isEar(i)) ears.push_back(i);
    }
    int remaining = n0;
    std::size_t guard = static_cast<std::size_t>(n0) * 32 + 2048;
    while (remaining > 3 && guard-- > 0) {
        if (ears.empty()) {
            for (int i = 0; i < n0; ++i) {
                if (alive[static_cast<std::size_t>(i)] && isEar(i)) ears.push_back(i);
            }
            if (ears.empty()) {
                bool removed = false;
                for (int i = 0; i < n0 && remaining > 3; ++i) {
                    if (!alive[static_cast<std::size_t>(i)]) continue;
                    const int ip = prev[static_cast<std::size_t>(i)];
                    const int in = next[static_cast<std::size_t>(i)];
                    if (Near2(poly[static_cast<std::size_t>(i)],
                              poly[static_cast<std::size_t>(ip)], epsLen) ||
                        Near2(poly[static_cast<std::size_t>(i)],
                              poly[static_cast<std::size_t>(in)], epsLen) ||
                        std::fabs(Cross2(poly[static_cast<std::size_t>(ip)],
                                         poly[static_cast<std::size_t>(i)],
                                         poly[static_cast<std::size_t>(in)])) <= epsArea) {
                        unlink(i);
                        --remaining;
                        removed = true;
                    }
                }
                if (remaining <= 3) break;
                if (!removed) {
                    emitFan();
                    return;
                }
                continue;
            }
        }
        int ear = -1;
        while (!ears.empty()) {
            const int cand = ears.back();
            ears.pop_back();
            if (alive[static_cast<std::size_t>(cand)] && isEar(cand)) {
                ear = cand;
                break;
            }
        }
        if (ear < 0) continue;
        const int ip = prev[static_cast<std::size_t>(ear)];
        const int in = next[static_cast<std::size_t>(ear)];
        EmitStepTriangle(doc, budget, poly[static_cast<std::size_t>(ip)].p3,
                         poly[static_cast<std::size_t>(ear)].p3,
                         poly[static_cast<std::size_t>(in)].p3);
        unlink(ear);
        --remaining;
        if (remaining > 3) {
            if (alive[static_cast<std::size_t>(ip)] && isEar(ip)) ears.push_back(ip);
            if (alive[static_cast<std::size_t>(in)] && isEar(in)) ears.push_back(in);
        }
    }
    if (remaining == 3) {
        int a = -1;
        for (int i = 0; i < n0; ++i) {
            if (alive[static_cast<std::size_t>(i)]) {
                a = i;
                break;
            }
        }
        if (a >= 0) {
            const int b = next[static_cast<std::size_t>(a)];
            const int c = next[static_cast<std::size_t>(b)];
            if (c != a) {
                EmitStepTriangle(doc, budget, poly[static_cast<std::size_t>(a)].p3,
                                 poly[static_cast<std::size_t>(b)].p3,
                                 poly[static_cast<std::size_t>(c)].p3);
            }
        }
    } else if (remaining > 3) {
        emitFan();
    }
}

class StepReader {
public:
    explicit StepReader(std::unordered_map<int, SEntity>& ents) : ents_(ents) {}

    const SEntity* Find(int id) const {
        if (id <= 0) return nullptr;
        const auto it = ents_.find(id);
        return it == ents_.end() ? nullptr : &it->second;
    }

    bool Point(int id, Vec3& out) const {
        const SEntity* e = Find(id);
        if (!e || e->type != "CARTESIAN_POINT") return false;
        const std::vector<SVal>* c = AsList(Arg(e, 1));
        if (!c || c->size() < 2) return false;
        out.x = AsNum(&(*c)[0]);
        out.y = AsNum(&(*c)[1]);
        out.z = c->size() >= 3 ? AsNum(&(*c)[2]) : 0.0;
        return Finite(out);
    }

    bool Direction(int id, Vec3& out) const {
        const SEntity* e = Find(id);
        if (!e) return false;
        if (e->type == "VECTOR") {
            Vec3 d;
            const int dirId = AsRef(Arg(e, 1));
            if (!Direction(dirId, d)) return false;
            const double mag = AsNum(Arg(e, 2), 1.0);
            out = d * mag;
            return Finite(out);
        }
        if (e->type != "DIRECTION") return false;
        const std::vector<SVal>* c = AsList(Arg(e, 1));
        if (!c || c->size() < 2) return false;
        out.x = AsNum(&(*c)[0]);
        out.y = AsNum(&(*c)[1]);
        out.z = c->size() >= 3 ? AsNum(&(*c)[2]) : 0.0;
        return Finite(out);
    }

    bool Vertex(int id, Vec3& out) const {
        const SEntity* e = Find(id);
        if (!e || e->type != "VERTEX_POINT") return false;
        return Point(AsRef(Arg(e, 1)), out);
    }

    bool Placement(int id, Frame& f) const {
        const SEntity* e = Find(id);
        if (!e || e->type != "AXIS2_PLACEMENT_3D") return false;
        f = Frame{};
        if (!Point(AsRef(Arg(e, 1)), f.o)) return false;
        Vec3 z{0, 0, 1};
        if (e->args.size() >= 3 && Arg(e, 2)->kind == SVal::Kind::Ref) {
            Vec3 d;
            if (Direction(AsRef(Arg(e, 2)), d) && Normalize(d)) z = d;
        }
        Vec3 x{1, 0, 0};
        if (e->args.size() >= 4 && Arg(e, 3)->kind == SVal::Kind::Ref) {
            Vec3 d;
            if (Direction(AsRef(Arg(e, 3)), d)) {
                d = d - z * Dot(d, z);
                if (Normalize(d)) x = d;
            }
        }
        x = x - z * Dot(x, z);
        if (!Normalize(x)) {
            Vec3 alt = std::fabs(z.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
            x = alt - z * Dot(alt, z);
            if (!Normalize(x)) return false;
        }
        f.x = x;
        f.y = Cross(z, x);
        if (!Normalize(f.y)) return false;
        f.z = z;
        return true;
    }

    std::vector<Vec3> SampleBSpline(const std::vector<Vec3>& ctrl,
                                    const std::vector<double>& weights, int degree,
                                    const std::vector<double>& knots) const {
        const int n = static_cast<int>(ctrl.size());
        if (n < 2) return ctrl;
        if (degree < 1 || degree >= n) return ctrl;
        if (weights.size() != ctrl.size()) return ctrl;
        if (static_cast<int>(knots.size()) != n + degree + 1) return ctrl;
        const int p = degree;
        const double u0 = knots[static_cast<std::size_t>(p)];
        const double u1 = knots[static_cast<std::size_t>(n)];
        if (!(u1 > u0) || !std::isfinite(u0) || !std::isfinite(u1)) return ctrl;

        const int samples = std::clamp(n * 8, 16, 96);
        std::vector<Vec3> out;
        out.reserve(static_cast<std::size_t>(samples) + 1);
        std::vector<double> left(static_cast<std::size_t>(p) + 1);
        std::vector<double> right(static_cast<std::size_t>(p) + 1);
        std::vector<double> basis(static_cast<std::size_t>(p) + 1);
        for (int s = 0; s <= samples; ++s) {
            double u = u0 + (u1 - u0) * static_cast<double>(s) / samples;
            if (s == samples) u = u1;
            int span = p;
            while (span < n - 1 && u >= knots[static_cast<std::size_t>(span + 1)]) ++span;
            if (u >= u1) span = n - 1;
            std::fill(basis.begin(), basis.end(), 0.0);
            basis[0] = 1.0;
            for (int j = 1; j <= p; ++j) {
                left[static_cast<std::size_t>(j)] = u - knots[static_cast<std::size_t>(span + 1 - j)];
                right[static_cast<std::size_t>(j)] = knots[static_cast<std::size_t>(span + j)] - u;
                double saved = 0.0;
                for (int r = 0; r < j; ++r) {
                    const double denom =
                        right[static_cast<std::size_t>(r + 1)] + left[static_cast<std::size_t>(j - r)];
                    const double temp = denom > 1e-30 ? basis[static_cast<std::size_t>(r)] / denom : 0.0;
                    basis[static_cast<std::size_t>(r)] =
                        saved + right[static_cast<std::size_t>(r + 1)] * temp;
                    saved = left[static_cast<std::size_t>(j - r)] * temp;
                }
                basis[static_cast<std::size_t>(j)] = saved;
            }
            Vec3 psum;
            double wsum = 0.0;
            for (int j = 0; j <= p; ++j) {
                const int ci = span - p + j;
                if (ci < 0 || ci >= n) continue;
                const double w = basis[static_cast<std::size_t>(j)] * weights[static_cast<std::size_t>(ci)];
                if (!std::isfinite(w)) continue;
                psum = psum + ctrl[static_cast<std::size_t>(ci)] * w;
                wsum += w;
            }
            if (std::fabs(wsum) > 1e-30) out.push_back(psum * (1.0 / wsum));
        }
        if (out.size() < 2) return ctrl;
        return out;
    }

    std::vector<Vec3> SampleBezier(const std::vector<Vec3>& ctrl) const {
        const int n = static_cast<int>(ctrl.size());
        if (n < 2) return ctrl;
        if (n > 32) return ctrl;
        const int samples = std::clamp(n * 10, 16, 80);
        std::vector<Vec3> out;
        out.reserve(static_cast<std::size_t>(samples) + 1);
        for (int s = 0; s <= samples; ++s) {
            const double t = static_cast<double>(s) / samples;
            Vec3 p;
            for (int i = 0; i < n; ++i) {
                double binom = 1.0;
                for (int k = 1; k <= i; ++k) binom = binom * (n - 1 - (k - 1)) / k;
                const double w = binom * std::pow(t, i) * std::pow(1.0 - t, n - 1 - i);
                p = p + ctrl[static_cast<std::size_t>(i)] * w;
            }
            out.push_back(p);
        }
        return out;
    }

    bool ControlPoints(const std::vector<SVal>* refs, std::vector<Vec3>& ctrl) const {
        if (!refs || refs->empty()) return false;
        ctrl.clear();
        ctrl.reserve(refs->size());
        for (const SVal& r : *refs) {
            Vec3 p;
            if (!Point(AsRef(&r), p)) return false;
            ctrl.push_back(p);
        }
        return !ctrl.empty();
    }

    bool SampleBSplineEntity(const SEntity* ce, std::vector<Vec3>& out) const {
        if (!ce) return false;
        int degree = 0;
        std::vector<Vec3> ctrl;
        std::vector<double> weights;
        std::vector<double> knots;
        if (ce->type == "COMPLEX") {
            const std::vector<SVal>* bc = CompArgs(ce, "B_SPLINE_CURVE");
            const std::vector<SVal>* bk = CompArgs(ce, "B_SPLINE_CURVE_WITH_KNOTS");
            const std::vector<SVal>* rat = CompArgs(ce, "RATIONAL_B_SPLINE_CURVE");
            if (!bc || !bk || bc->size() < 2 || bk->size() < 2) return false;
            degree = static_cast<int>(std::lround(AsNum(&(*bc)[0], -1.0)));
            if (!ControlPoints(AsList(&(*bc)[1]), ctrl)) return false;
            const std::vector<SVal>* mults = AsList(&(*bk)[0]);
            const std::vector<SVal>* ks = AsList(&(*bk)[1]);
            if (!mults || !ks || mults->size() != ks->size()) return false;
            for (std::size_t i = 0; i < ks->size(); ++i) {
                int m = static_cast<int>(std::lround(AsNum(&(*mults)[i], 1.0)));
                m = std::clamp(m, 1, 64);
                const double kv = AsNum(&(*ks)[i], 0.0);
                for (int j = 0; j < m; ++j) knots.push_back(kv);
            }
            weights.assign(ctrl.size(), 1.0);
            if (rat && !rat->empty()) {
                const std::vector<SVal>* ws = AsList(&(*rat)[0]);
                if (ws && ws->size() == ctrl.size()) {
                    for (std::size_t i = 0; i < ws->size(); ++i) {
                        const double w = AsNum(&(*ws)[i], 1.0);
                        weights[i] = (std::isfinite(w) && std::fabs(w) > 1e-12) ? w : 1.0;
                    }
                }
            }
        } else if (ce->type == "B_SPLINE_CURVE_WITH_KNOTS") {
            if (ce->args.size() < 8) return false;
            degree = static_cast<int>(std::lround(AsNum(Arg(ce, 1), -1.0)));
            if (!ControlPoints(AsList(Arg(ce, 2)), ctrl)) return false;
            const std::vector<SVal>* mults = AsList(Arg(ce, 6));
            const std::vector<SVal>* ks = AsList(Arg(ce, 7));
            if (!mults || !ks || mults->size() != ks->size()) return false;
            for (std::size_t i = 0; i < ks->size(); ++i) {
                int m = static_cast<int>(std::lround(AsNum(&(*mults)[i], 1.0)));
                m = std::clamp(m, 1, 64);
                const double kv = AsNum(&(*ks)[i], 0.0);
                for (int j = 0; j < m; ++j) knots.push_back(kv);
            }
            weights.assign(ctrl.size(), 1.0);
        } else if (ce->type == "BEZIER_CURVE") {
            // Simple form: name, degree, control_points. Some exporters use the
            // complex B_SPLINE_CURVE/RATIONAL_B_SPLINE_CURVE shape instead.
            int deg = 0;
            if (ce->args.size() >= 3) {
                deg = static_cast<int>(std::lround(AsNum(Arg(ce, 1), 0.0)));
                if (!ControlPoints(AsList(Arg(ce, 2)), ctrl)) return false;
            } else {
                return false;
            }
            (void)deg;
            out = SampleBezier(ctrl);
            return out.size() >= 2;
        } else {
            return false;
        }
        if (ctrl.size() < 2 || degree < 1) return false;
        out = SampleBSpline(ctrl, weights, degree, knots);
        return out.size() >= 2;
    }

    bool SampleCircle(int placementId, double radius, bool hasV1, const Vec3& v1, bool hasV2,
                      const Vec3& v2, bool sameSense, std::vector<Vec3>& out) const {
        Frame f;
        if (!Placement(placementId, f) || !(radius > 1e-12) || !std::isfinite(radius)) return false;
        const bool full = !hasV1 || !hasV2 || Length(v1 - v2) < std::max(1e-7, radius * 1e-5);
        const auto angleOf = [&](const Vec3& p) {
            const Vec3 d = p - f.o;
            return std::atan2(Dot(d, f.y), Dot(d, f.x));
        };
        double a1 = hasV1 ? angleOf(v1) : 0.0;
        double a2 = hasV2 ? angleOf(v2) : 0.0;
        double delta = kTwoPi;
        if (full) {
            a1 = hasV1 ? angleOf(v1) : 0.0;
            delta = sameSense ? kTwoPi : -kTwoPi;
        } else if (sameSense) {
            delta = a2 - a1;
            while (delta <= 1e-10) delta += kTwoPi;
        } else {
            delta = a1 - a2;
            while (delta <= 1e-10) delta += kTwoPi;
            delta = -delta;
        }
        const int n = std::clamp(static_cast<int>(std::ceil(std::fabs(delta) / kTwoPi * 48.0)),
                                 6, 96);
        out.clear();
        out.reserve(static_cast<std::size_t>(n) + 1);
        for (int i = 0; i <= n; ++i) {
            const double a = a1 + delta * static_cast<double>(i) / n;
            Vec3 p = f.o + f.x * (std::cos(a) * radius) + f.y * (std::sin(a) * radius);
            if (i == 0 && hasV1) p = v1;
            if (i == n && hasV2) p = v2;
            out.push_back(p);
        }
        return out.size() >= 2;
    }

    bool SampleEllipse(int placementId, double a, double b, bool hasV1, const Vec3& v1,
                       bool hasV2, const Vec3& v2, bool sameSense,
                       std::vector<Vec3>& out) const {
        Frame f;
        if (!Placement(placementId, f) || !(a > 1e-12) || !(b > 1e-12) || !std::isfinite(a) ||
            !std::isfinite(b)) {
            return false;
        }
        const bool full = !hasV1 || !hasV2 || Length(v1 - v2) < std::max(1e-7, std::max(a, b) * 1e-5);
        const auto angleOf = [&](const Vec3& p) {
            const Vec3 d = p - f.o;
            return std::atan2(Dot(d, f.y) / b, Dot(d, f.x) / a);
        };
        double a1 = hasV1 ? angleOf(v1) : 0.0;
        double a2 = hasV2 ? angleOf(v2) : 0.0;
        double delta = kTwoPi;
        if (full) {
            a1 = hasV1 ? angleOf(v1) : 0.0;
            delta = sameSense ? kTwoPi : -kTwoPi;
        } else if (sameSense) {
            delta = a2 - a1;
            while (delta <= 1e-10) delta += kTwoPi;
        } else {
            delta = a1 - a2;
            while (delta <= 1e-10) delta += kTwoPi;
            delta = -delta;
        }
        const int n = std::clamp(static_cast<int>(std::ceil(std::fabs(delta) / kTwoPi * 64.0)),
                                 6, 128);
        out.clear();
        out.reserve(static_cast<std::size_t>(n) + 1);
        for (int i = 0; i <= n; ++i) {
            const double t = a1 + delta * static_cast<double>(i) / n;
            Vec3 p = f.o + f.x * (std::cos(t) * a) + f.y * (std::sin(t) * b);
            if (i == 0 && hasV1) p = v1;
            if (i == n && hasV2) p = v2;
            out.push_back(p);
        }
        return out.size() >= 2;
    }

    bool SampleCurve(int curveId, bool hasV1, const Vec3& v1, bool hasV2, const Vec3& v2,
                     bool sameSense, std::vector<Vec3>& out, int depth = 0) const {
        if (depth > 8) return false;
        const SEntity* ce = Find(curveId);
        if (!ce) {
            if (hasV1 && hasV2) {
                out = {v1, v2};
                return true;
            }
            return false;
        }
        if (ce->type == "LINE") {
            if (hasV1 && hasV2) {
                out = {v1, v2};
                return true;
            }
            return false;
        }
        if (ce->type == "CIRCLE") {
            const int pid = AsRef(Arg(ce, 1));
            const double radius = AsNum(Arg(ce, 2), 0.0);
            return SampleCircle(pid, radius, hasV1, v1, hasV2, v2, sameSense, out);
        }
        if (ce->type == "ELLIPSE") {
            const int pid = AsRef(Arg(ce, 1));
            const double a = AsNum(Arg(ce, 2), 0.0);
            const double b = AsNum(Arg(ce, 3), 0.0);
            return SampleEllipse(pid, a, b, hasV1, v1, hasV2, v2, sameSense, out);
        }
        if (ce->type == "TRIMMED_CURVE") {
            const int basis = AsRef(Arg(ce, 1));
            return SampleCurve(basis, hasV1, v1, hasV2, v2, sameSense, out, depth + 1);
        }
        if (ce->type == "SURFACE_CURVE" || ce->type == "SEAM_CURVE") {
            const int basis = AsRef(Arg(ce, 1));
            if (basis > 0) {
                return SampleCurve(basis, hasV1, v1, hasV2, v2, sameSense, out, depth + 1);
            }
            if (hasV1 && hasV2) {
                out = {v1, v2};
                return true;
            }
            return false;
        }
        if (ce->type == "POLYLINE") {
            const std::vector<SVal>* refs = AsList(Arg(ce, 1));
            std::vector<Vec3> ctrl;
            if (!ControlPoints(refs, ctrl)) return false;
            if (hasV1) ctrl.front() = v1;
            if (hasV2) ctrl.back() = v2;
            out = std::move(ctrl);
            return out.size() >= 2;
        }
        if (ce->type == "B_SPLINE_CURVE_WITH_KNOTS" || ce->type == "BEZIER_CURVE" ||
            ce->type == "COMPLEX") {
            if (!SampleBSplineEntity(ce, out)) {
                if (hasV1 && hasV2) {
                    out = {v1, v2};
                    return true;
                }
                return false;
            }
            if (hasV1 && !out.empty()) {
                // Trimmed BSpline edges: keep samples within the nearest vertex
                // range by anchoring endpoints; full-curve sampling is still a
                // faithful preview for untrimmed spline edges.
                if (depth == 0 && Length(out.front() - v1) > Length(out.front() - v2) &&
                    Length(out.back() - v1) < Length(out.back() - v2)) {
                    std::reverse(out.begin(), out.end());
                }
                out.front() = v1;
            }
            if (hasV2 && !out.empty()) out.back() = v2;
            return out.size() >= 2;
        }
        if (hasV1 && hasV2) {
            out = {v1, v2};
            return true;
        }
        return false;
    }

    bool SampleEdgeCurveEntity(const SEntity& edge, std::vector<Vec3>& pts) const {
        pts.clear();
        if (edge.type != "EDGE_CURVE" || edge.args.size() < 5) return false;
        Vec3 v1, v2;
        const bool hasV1 = Vertex(AsRef(Arg(&edge, 1)), v1);
        const bool hasV2 = Vertex(AsRef(Arg(&edge, 2)), v2);
        const int curveId = AsRef(Arg(&edge, 3));
        const bool sameSense = AsBool(Arg(&edge, 4), true);
        std::vector<Vec3> raw;
        if (!SampleCurve(curveId, hasV1, v1, hasV2, v2, sameSense, raw)) return false;
        pts.reserve(raw.size());
        for (const Vec3& p : raw) {
            if (!Finite(p)) continue;
            if (!pts.empty() && Length(p - pts.back()) < 1e-10) continue;
            pts.push_back(p);
        }
        return pts.size() >= 2;
    }

    bool SampleEdgeCurveById(int edgeId, std::vector<Vec3>& pts) const {
        const SEntity* edge = Find(edgeId);
        return edge && SampleEdgeCurveEntity(*edge, pts);
    }

    void AddEdgeCurve(const SEntity& edge, std::size_t& pointBudget, ModelDocument& doc) const {
        std::vector<Vec3> pts;
        if (!SampleEdgeCurveEntity(edge, pts)) return;
        if (doc.curves.size() >= kMaxStepCurves || pointBudget < pts.size()) {
            doc.truncated = true;
            return;
        }
        pointBudget -= pts.size();
        doc.curves.push_back(ModelCurve{std::move(pts)});
    }

    bool BuildLoop(int loopId, std::vector<Vec3>& out) const {
        out.clear();
        const SEntity* loop = Find(loopId);
        if (!loop || loop->type != "EDGE_LOOP") return false;
        const std::vector<SVal>* refs = AsList(Arg(loop, 1));
        if (!refs) return false;
        for (const SVal& r : *refs) {
            const SEntity* oe = Find(AsRef(&r));
            if (!oe || oe->type != "ORIENTED_EDGE" || oe->args.size() < 5) continue;
            const int edgeId = AsRef(Arg(oe, 3));
            const bool forward = AsBool(Arg(oe, 4), true);
            std::vector<Vec3> ep;
            if (!SampleEdgeCurveById(edgeId, ep)) continue;
            if (!forward) std::reverse(ep.begin(), ep.end());
            for (const Vec3& p : ep) {
                if (out.empty() || Length(p - out.back()) > 1e-8) out.push_back(p);
            }
        }
        if (out.size() >= 2 && Length(out.front() - out.back()) < 1e-7) out.pop_back();
        return out.size() >= 3;
    }

    struct FaceLoop {
        bool outer = false;
        std::vector<Vec3> pts;
    };

    void AddPlanarFace(const SEntity& surf, const std::vector<FaceLoop>& loops,
                       std::size_t& triBudget, ModelDocument& doc) const {
        Frame f;
        if (!Placement(AsRef(Arg(&surf, 1)), f)) return;
        std::vector<std::vector<P2>> proj(loops.size());
        double minx = std::numeric_limits<double>::infinity();
        double miny = std::numeric_limits<double>::infinity();
        double maxx = -std::numeric_limits<double>::infinity();
        double maxy = -std::numeric_limits<double>::infinity();
        bool any = false;
        for (std::size_t i = 0; i < loops.size(); ++i) {
            proj[i].reserve(loops[i].pts.size());
            for (const Vec3& p : loops[i].pts) {
                const Vec3 d = p - f.o;
                P2 q;
                q.x = Dot(d, f.x);
                q.y = Dot(d, f.y);
                q.p3 = p;
                proj[i].push_back(q);
                minx = std::min(minx, q.x);
                maxx = std::max(maxx, q.x);
                miny = std::min(miny, q.y);
                maxy = std::max(maxy, q.y);
                any = true;
            }
        }
        if (!any) return;
        const double diag = std::hypot(maxx - minx, maxy - miny);
        const double epsLen = std::max(1e-9, diag * 1e-8);
        const double epsArea = std::max(1e-12, diag * diag * 1e-12);
        const double simplifyTol = std::max(epsLen * 4.0, diag * 5e-4);
        for (auto& poly : proj) {
            poly = CleanLoop2D(std::move(poly), epsLen, epsArea);
            poly = SimplifyLoop2D(std::move(poly), simplifyTol, epsLen);
        }

        std::size_t outerIdx = static_cast<std::size_t>(-1);
        double bestOuter = -1.0;
        for (std::size_t i = 0; i < proj.size(); ++i) {
            if (proj[i].size() < 3) continue;
            const double a = std::fabs(PolygonArea2(proj[i]));
            if (loops[i].outer && a > bestOuter) {
                bestOuter = a;
                outerIdx = i;
            }
        }
        if (outerIdx == static_cast<std::size_t>(-1)) {
            bestOuter = -1.0;
            for (std::size_t i = 0; i < proj.size(); ++i) {
                if (proj[i].size() < 3) continue;
                const double a = std::fabs(PolygonArea2(proj[i]));
                if (a > bestOuter) {
                    bestOuter = a;
                    outerIdx = i;
                }
            }
        }
        if (outerIdx == static_cast<std::size_t>(-1)) return;

        std::vector<P2> outerPoly = std::move(proj[outerIdx]);
        std::vector<std::vector<P2>> holes;
        for (std::size_t i = 0; i < proj.size(); ++i) {
            if (i == outerIdx || proj[i].size() < 3) continue;
            if (std::fabs(PolygonArea2(proj[i])) <= epsArea) continue;
            holes.push_back(std::move(proj[i]));
        }
        TriangulatePlanar(std::move(outerPoly), std::move(holes), epsLen, epsArea, doc, triBudget);
    }

    void AddRevolvedFace(const SEntity& surf, const std::vector<FaceLoop>& loops, bool cone,
                         double modelScale, std::size_t& triBudget, ModelDocument& doc) const {
        Frame f;
        if (!Placement(AsRef(Arg(&surf, 1)), f)) return;
        const double r0 = AsNum(Arg(&surf, 2), 0.0);
        if (!(r0 > 1e-12) || !std::isfinite(r0)) return;
        double tanA = 0.0;
        if (cone) {
            const double alpha = AsNum(Arg(&surf, 3), 0.0);
            if (!std::isfinite(alpha) || std::fabs(alpha) >= 1.5) return;
            tanA = std::tan(alpha);
        }

        std::vector<double> angles;
        double vmin = std::numeric_limits<double>::infinity();
        double vmax = -std::numeric_limits<double>::infinity();
        for (const FaceLoop& l : loops) {
            for (const Vec3& p : l.pts) {
                const Vec3 d = p - f.o;
                const double v = Dot(d, f.z);
                double a = std::atan2(Dot(d, f.y), Dot(d, f.x));
                if (a < 0.0) a += kTwoPi;
                angles.push_back(a);
                vmin = std::min(vmin, v);
                vmax = std::max(vmax, v);
            }
        }
        if (angles.empty() || !(vmax > vmin + 1e-9)) return;
        std::sort(angles.begin(), angles.end());
        std::vector<double> uniq;
        uniq.reserve(angles.size());
        for (double a : angles) {
            if (uniq.empty() || a - uniq.back() > 1e-5) uniq.push_back(a);
        }
        if (uniq.size() < 2) return;

        double maxGap = -1.0;
        std::size_t gapAfter = 0;
        const std::size_t n = uniq.size();
        for (std::size_t i = 0; i < n; ++i) {
            const double next = (i + 1 < n) ? uniq[i + 1] : uniq[0] + kTwoPi;
            const double gap = next - uniq[i];
            if (gap > maxGap) {
                maxGap = gap;
                gapAfter = i;
            }
        }
        double span = kTwoPi;
        double thetaStart = 0.0;
        if (maxGap >= 0.25) {
            span = kTwoPi - maxGap;
            thetaStart = uniq[(gapAfter + 1) % n];
        }
        if (!(span > 1e-4)) return;

        const double rMin = r0 + vmin * tanA;
        const double rMax = r0 + vmax * tanA;
        if (!(rMin > 1e-9) || !(rMax > 1e-9) || !std::isfinite(rMin) || !std::isfinite(rMax)) {
            return;
        }
        const double radiusMax = std::max(rMin, rMax);
        const double ratio = std::clamp(radiusMax / std::max(modelScale, 1e-9), 0.0, 0.5);
        const int turnSegs = std::clamp(static_cast<int>(std::lround(ratio * 320.0)), 20, 64);
        const int cols = std::clamp(static_cast<int>(std::ceil(turnSegs * span / kTwoPi)), 6, 64);

        const auto pointAt = [&](double theta, double v) {
            double r = r0 + v * tanA;
            if (r < 1e-9) r = 1e-9;
            return f.o + f.z * v + f.x * (std::cos(theta) * r) + f.y * (std::sin(theta) * r);
        };
        for (int j = 0; j < cols; ++j) {
            const double t0 = thetaStart + span * static_cast<double>(j) / cols;
            const double t1 = thetaStart + span * static_cast<double>(j + 1) / cols;
            const Vec3 p00 = pointAt(t0, vmin);
            const Vec3 p01 = pointAt(t0, vmax);
            const Vec3 p10 = pointAt(t1, vmin);
            const Vec3 p11 = pointAt(t1, vmax);
            EmitStepTriangle(doc, triBudget, p00, p10, p11);
            EmitStepTriangle(doc, triBudget, p00, p11, p01);
        }
    }

    void AddSphericalFace(const SEntity& surf, std::size_t& triBudget,
                          ModelDocument& doc) const {
        Frame f;
        if (!Placement(AsRef(Arg(&surf, 1)), f)) return;
        const double r = AsNum(Arg(&surf, 2), 0.0);
        if (!(r > 1e-12) || !std::isfinite(r)) return;
        constexpr int kSegU = 32;
        constexpr int kSegV = 16;
        const auto pointAt = [&](int iv, int iu) {
            const double phi = -0.5 * kPi + kPi * static_cast<double>(iv) / kSegV;
            const double theta = kTwoPi * static_cast<double>(iu) / kSegU;
            const double c = std::cos(phi);
            return f.o + f.x * (r * c * std::cos(theta)) + f.y * (r * c * std::sin(theta)) +
                   f.z * (r * std::sin(phi));
        };
        for (int iv = 0; iv < kSegV; ++iv) {
            for (int iu = 0; iu < kSegU; ++iu) {
                const Vec3 p00 = pointAt(iv, iu);
                const Vec3 p10 = pointAt(iv, iu + 1);
                const Vec3 p01 = pointAt(iv + 1, iu);
                const Vec3 p11 = pointAt(iv + 1, iu + 1);
                EmitStepTriangle(doc, triBudget, p00, p10, p11);
                EmitStepTriangle(doc, triBudget, p00, p11, p01);
            }
        }
    }

    void AddFace(const SEntity& face, double modelScale, std::size_t& triBudget,
                 ModelDocument& doc) const {
        if (face.type != "ADVANCED_FACE" || face.args.size() < 3) return;
        const std::vector<SVal>* brefs = AsList(Arg(&face, 1));
        if (!brefs) return;
        const SEntity* surf = Find(AsRef(Arg(&face, 2)));
        if (!surf) return;
        std::vector<FaceLoop> loops;
        for (const SVal& r : *brefs) {
            const SEntity* be = Find(AsRef(&r));
            if (!be) continue;
            bool outer = false;
            if (be->type == "FACE_OUTER_BOUND") {
                outer = true;
            } else if (be->type != "FACE_BOUND") {
                continue;
            }
            FaceLoop fl;
            fl.outer = outer;
            if (!BuildLoop(AsRef(Arg(be, 1)), fl.pts)) continue;
            loops.push_back(std::move(fl));
        }
        if (loops.empty()) {
            if (surf->type == "SPHERICAL_SURFACE") AddSphericalFace(*surf, triBudget, doc);
            return;
        }
        if (surf->type == "PLANE") {
            AddPlanarFace(*surf, loops, triBudget, doc);
        } else if (surf->type == "CYLINDRICAL_SURFACE") {
            AddRevolvedFace(*surf, loops, false, modelScale, triBudget, doc);
        } else if (surf->type == "CONICAL_SURFACE") {
            AddRevolvedFace(*surf, loops, true, modelScale, triBudget, doc);
        }
    }

private:
    std::unordered_map<int, SEntity>& ents_;
};

}  // namespace

bool ParseStl(const std::uint8_t* data, std::size_t size, ModelDocument& doc) {
    doc = ModelDocument{};
    if (!data || size < 15) return false;
    if (ParseStlBinary(data, size, doc)) {
        doc.format = "STL";
        return true;
    }
    doc = ModelDocument{};
    if (ParseStlAscii(data, size, doc)) {
        doc.format = "STL";
        return true;
    }
    doc = ModelDocument{};
    return false;
}

bool ParseStep(const std::uint8_t* data, std::size_t size, ModelDocument& doc) {
    doc = ModelDocument{};
    if (!data || size < 32) return false;
    // Locate the first DATA; section marker at the start of a line.
    static const char kMarker[] = "DATA;";
    const char* begin = reinterpret_cast<const char*>(data);
    const char* end = begin + size;
    const char* body = nullptr;
    const char* scan = begin;
    while (scan < end) {
        const auto it = std::search(scan, end, kMarker, kMarker + (sizeof(kMarker) - 1));
        if (it == end) break;
        const char* line = it;
        while (line > begin && (line[-1] == ' ' || line[-1] == '\t' || line[-1] == '\r')) --line;
        if (line == begin || line[-1] == '\n') {
            body = it + (sizeof(kMarker) - 1);
            break;
        }
        scan = it + (sizeof(kMarker) - 1);
    }
    if (!body) return false;

    StepText t(body, end);
    std::unordered_map<int, SEntity> ents;
    ents.reserve(8192);
    constexpr std::size_t kMaxEntities = 600000;
    while (!t.eof()) {
        if (t.AtEntity()) {
            SEntity e;
            if (t.ParseEntity(e)) {
                bool wanted = false;
                if (e.type == "COMPLEX") {
                    for (const auto& kv : e.comps) {
                        if (WantedType(kv.first)) {
                            wanted = true;
                            break;
                        }
                    }
                } else {
                    wanted = WantedType(e.type);
                }
                if (wanted && ents.size() < kMaxEntities) {
                    ents.emplace(e.id, std::move(e));
                }
            } else {
                t.SkipStatement();
            }
        } else {
            t.SkipStatement();
        }
    }

    StepReader reader(ents);
    std::size_t pointBudget = kMaxStepPoints;
    for (const auto& kv : ents) {
        if (kv.second.type == "EDGE_CURVE") {
            reader.AddEdgeCurve(kv.second, pointBudget, doc);
        }
    }
    // Tessellate B-rep faces (planar + cylindrical/conical + full spheres) into
    // triangles so STEP can reuse the same solid z-buffer renderer as STL.
    // Unsupported surfaces are skipped; if nothing was tessellated, the renderer
    // falls back to the sampled edge wireframe.
    double minx = std::numeric_limits<double>::infinity();
    double miny = std::numeric_limits<double>::infinity();
    double minz = std::numeric_limits<double>::infinity();
    double maxx = -std::numeric_limits<double>::infinity();
    double maxy = -std::numeric_limits<double>::infinity();
    double maxz = -std::numeric_limits<double>::infinity();
    for (const auto& c : doc.curves) {
        for (const Vec3& p : c.pts) {
            minx = std::min(minx, p.x);
            maxx = std::max(maxx, p.x);
            miny = std::min(miny, p.y);
            maxy = std::max(maxy, p.y);
            minz = std::min(minz, p.z);
            maxz = std::max(maxz, p.z);
        }
    }
    double modelScale = std::max(maxx - minx, std::max(maxy - miny, maxz - minz));
    if (!std::isfinite(modelScale) || modelScale <= 1e-9) modelScale = 1.0;

    std::vector<const SEntity*> faces;
    faces.reserve(1024);
    for (const auto& kv : ents) {
        if (kv.second.type == "ADVANCED_FACE") faces.push_back(&kv.second);
    }
    std::sort(faces.begin(), faces.end(),
              [](const SEntity* a, const SEntity* b) { return a->id < b->id; });
    std::size_t triBudget = kMaxStepTriangles;
    for (const SEntity* face : faces) {
        reader.AddFace(*face, modelScale, triBudget, doc);
    }

    if (doc.curves.empty() && doc.triangles.empty()) {
        doc = ModelDocument{};
        return false;
    }
    doc.format = "STEP";
    return true;
}

}  // namespace cad