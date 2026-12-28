// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "drw_entities.h"

namespace cad {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

struct BBox {
    double x0 = (std::numeric_limits<double>::infinity)();
    double y0 = (std::numeric_limits<double>::infinity)();
    double x1 = -(std::numeric_limits<double>::infinity)();
    double y1 = -(std::numeric_limits<double>::infinity)();

    bool valid() const {
        return std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) &&
               std::isfinite(y1) && x1 >= x0 && y1 >= y0;
    }
    void add(double x, double y) {
        if (!std::isfinite(x) || !std::isfinite(y)) return;
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x > x1) x1 = x;
        if (y > y1) y1 = y;
    }
    void add(const Vec2& p) { add(p.x, p.y); }
    void add(const BBox& b) {
        if (!b.valid()) return;
        add(b.x0, b.y0);
        add(b.x1, b.y1);
    }
    double width() const { return valid() ? x1 - x0 : 0.0; }
    double height() const { return valid() ? y1 - y0 : 0.0; }
    double cx() const { return (x0 + x1) * 0.5; }
    double cy() const { return (y0 + y1) * 0.5; }
};

// 2D affine transform stored row-major:
// | a c e |
// | b d f |
struct Mat2 {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    static Mat2 identity() { return Mat2{}; }
    static Mat2 translate(double tx, double ty) {
        Mat2 m;
        m.e = tx;
        m.f = ty;
        return m;
    }
    static Mat2 scale(double sx, double sy) {
        Mat2 m;
        m.a = sx;
        m.d = sy;
        return m;
    }
    static Mat2 rotateRad(double ang) {
        Mat2 m;
        const double cs = std::cos(ang);
        const double sn = std::sin(ang);
        m.a = cs;
        m.b = sn;
        m.c = -sn;
        m.d = cs;
        return m;
    }
    Vec2 apply(double x, double y) const {
        return Vec2{a * x + c * y + e, b * x + d * y + f};
    }
    bool isFinite() const {
        return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) &&
               std::isfinite(d) && std::isfinite(e) && std::isfinite(f);
    }
    double det() const { return a * d - b * c; }
    // Returns this * rhs (rhs applied first).
    Mat2 operator*(const Mat2& rhs) const {
        Mat2 r;
        r.a = a * rhs.a + c * rhs.b;
        r.b = b * rhs.a + d * rhs.b;
        r.c = a * rhs.c + c * rhs.d;
        r.d = b * rhs.c + d * rhs.d;
        r.e = a * rhs.e + c * rhs.f + e;
        r.f = b * rhs.e + d * rhs.f + f;
        return r;
    }
};

struct PrimBase {
    std::string layer = "0";
    std::string lineType = "BYLAYER";
    int color = DRW::ColorByLayer;   // ACI, 256=ByLayer, 0=ByBlock
    int color24 = -1;                // true color (0xRRGGBB), -1 if absent
    int lineweight = -1;             // raw DXF lineweight enum (-3..211)
    bool visible = true;
    bool paperSpace = false;
};

struct DrawItem {
    enum class Kind { Entity, Dimension };
    Kind kind = Kind::Entity;
    std::shared_ptr<DRW_Entity> entity;   // valid when kind == Entity
    std::string dimBlock;                  // valid when kind == Dimension
    PrimBase base;
};

struct LayerInfo {
    std::string name;
    std::string lineType = "CONTINUOUS";
    int color = 7;
    int color24 = -1;
    int flags = 0;
    int lineweight = -1;
    bool off = false;
    bool frozen = false;
};

struct BlockDef {
    std::string name;
    double baseX = 0.0;
    double baseY = 0.0;
    double baseZ = 0.0;
    std::vector<DrawItem> items;
};

struct Document {
    std::vector<DrawItem> model;
    std::vector<DrawItem> paper;
    std::unordered_map<std::string, BlockDef> blocks;   // upper-case block name
    std::unordered_map<std::string, LayerInfo> layers;  // upper-case layer name
    std::string format;    // "DXF" or "DWG"
    std::string version;   // AC1015, AC1032 ...
    bool parseOk = false;
    bool truncated = false;
};

// Parses a DXF or DWG byte buffer. Never throws.
bool ParseCad(const std::uint8_t* data, std::size_t size, bool preferDwg, Document& doc);

}  // namespace cad