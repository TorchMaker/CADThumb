// SPDX-License-Identifier: GPL-2.0-or-later
#include "cad_document.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>

#include "libdwgr.h"
#include "libdxfrw.h"

namespace cad {
namespace {

std::string Upper(std::string s) {
    for (char& c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u >= 'a' && u <= 'z') c = static_cast<char>(u - ('a' - 'A'));
    }
    return s;
}

template <typename T>
PrimBase MakeBase(const T& e) {
    PrimBase b;
    b.layer = e.layer;
    b.lineType = e.lineType;
    b.color = e.color;
    b.color24 = e.color24;
    b.lineweight = static_cast<int>(e.lWeight);
    b.visible = e.visible;
    b.paperSpace = (e.space == DRW::PaperSpace);
    return b;
}

const char* VersionName(DRW::Version v) {
    switch (v) {
        case DRW::MC00: return "AC1.1";
        case DRW::AC12: return "AC1.2";
        case DRW::AC14: return "AC1.4";
        case DRW::AC150: return "AC1.50";
        case DRW::AC210: return "AC2.10";
        case DRW::AC1002: return "AC1002";
        case DRW::AC1003: return "AC1003";
        case DRW::AC1004: return "AC1004";
        case DRW::AC1006: return "AC1006";
        case DRW::AC1009: return "AC1009";
        case DRW::AC1012: return "AC1012";
        case DRW::AC1014: return "AC1014";
        case DRW::AC1015: return "AC1015";
        case DRW::AC1018: return "AC1018";
        case DRW::AC1021: return "AC1021";
        case DRW::AC1024: return "AC1024";
        case DRW::AC1027: return "AC1027";
        case DRW::AC1032: return "AC1032";
        default: return "";
    }
}

class Collector final : public DRW_Interface {
public:
    static constexpr std::size_t kMaxItems = 160000;

    Document doc;

    std::size_t itemCount() const { return count_; }
    bool hasAnyGeometry() const {
        return !doc.model.empty() || !doc.paper.empty();
    }

    // ---- tables -----------------------------------------------------------
    void addHeader(const DRW_Header*) override {}
    void addLType(const DRW_LType&) override {}
    void addDimStyle(const DRW_Dimstyle&) override {}
    void addVport(const DRW_Vport&) override {}
    void addTextStyle(const DRW_Textstyle&) override {}
    void addAppId(const DRW_AppId&) override {}

    void addLayer(const DRW_Layer& l) override {
        LayerInfo li;
        li.name = l.name;
        li.lineType = l.lineType;
        li.color = l.color;
        li.color24 = l.color24;
        li.flags = l.flags;
        li.lineweight = static_cast<int>(l.lWeight);
        li.off = l.color < 0;
        li.frozen = (l.flags & 1) != 0;
        doc.layers[Upper(l.name)] = std::move(li);
    }

    // ---- blocks -----------------------------------------------------------
    void addBlock(const DRW_Block& b) override {
        std::string key = Upper(b.name);
        if (key.empty() || key == "*MODEL_SPACE" || key == "*PAPER_SPACE") {
            curBlock_.clear();
            return;
        }
        BlockDef& def = doc.blocks[key];
        def.name = b.name;
        def.baseX = b.basePoint.x;
        def.baseY = b.basePoint.y;
        def.baseZ = b.basePoint.z;
        curBlock_ = key;
        if (b.handle != DRW::NoHandle) {
            handleToBlock_[static_cast<int>(b.handle)] = key;
        }
    }

    void setBlock(int handle) override {
        auto it = handleToBlock_.find(handle);
        curBlock_ = (it == handleToBlock_.end()) ? std::string() : it->second;
    }

    void endBlock() override { curBlock_.clear(); }

    void addBlockEnd(const DRW_Block&) override {}

    // ---- geometry ---------------------------------------------------------
    void addPoint(const DRW_Point& d) override {
        Store(std::make_shared<DRW_Point>(d), MakeBase(d));
    }
    void addLine(const DRW_Line& d) override {
        Store(std::make_shared<DRW_Line>(d), MakeBase(d));
    }
    void addRay(const DRW_Ray&) override {}
    void addXline(const DRW_Xline&) override {}
    void addArc(const DRW_Arc& d) override {
        Store(std::make_shared<DRW_Arc>(d), MakeBase(d));
    }
    void addCircle(const DRW_Circle& d) override {
        Store(std::make_shared<DRW_Circle>(d), MakeBase(d));
    }
    void addEllipse(const DRW_Ellipse& d) override {
        Store(std::make_shared<DRW_Ellipse>(d), MakeBase(d));
    }
    void addLWPolyline(const DRW_LWPolyline& d) override {
        Store(std::make_shared<DRW_LWPolyline>(d), MakeBase(d));
    }
    void addPolyline(const DRW_Polyline& d) override {
        Store(std::make_shared<DRW_Polyline>(d), MakeBase(d));
    }
    void addSpline(const DRW_Spline* d) override {
        if (d) Store(std::make_shared<DRW_Spline>(*d), MakeBase(*d));
    }
    void addKnot(const DRW_Entity&) override {}
    void addInsert(const DRW_Insert& d) override {
        Store(std::make_shared<DRW_Insert>(d), MakeBase(d));
    }
    void addTrace(const DRW_Trace& d) override {
        Store(std::make_shared<DRW_Trace>(d), MakeBase(d));
    }
    void add3dFace(const DRW_3Dface& d) override {
        Store(std::make_shared<DRW_3Dface>(d), MakeBase(d));
    }
    void addSolid(const DRW_Solid& d) override {
        Store(std::make_shared<DRW_Solid>(d), MakeBase(d));
    }
    void addMText(const DRW_MText& d) override {
        Store(std::make_shared<DRW_MText>(d), MakeBase(d));
    }
    void addText(const DRW_Text& d) override {
        Store(std::make_shared<DRW_Text>(d), MakeBase(d));
    }

    void addLeader(const DRW_Leader* d) override {
        if (d) Store(std::make_shared<DRW_Leader>(*d), MakeBase(*d));
    }

    void addHatch(const DRW_Hatch* d) override {
        if (d) Store(std::make_shared<DRW_Hatch>(*d), MakeBase(*d));
    }

    void addMPolygon(const DRW_MPolygon* d) override {
        if (d) Store(std::make_shared<DRW_MPolygon>(*d), MakeBase(*d));
    }

    void addViewport(const DRW_Viewport&) override {}
    void addImage(const DRW_Image*) override {}
    void linkImage(const DRW_ImageDef*) override {}
    void addComment(const char*) override {}

    // ---- dimensions -------------------------------------------------------
    void addDimAlign(const DRW_DimAligned* d) override { StoreDim(d); }
    void addDimLinear(const DRW_DimLinear* d) override { StoreDim(d); }
    void addDimRadial(const DRW_DimRadial* d) override { StoreDim(d); }
    void addDimDiametric(const DRW_DimDiametric* d) override { StoreDim(d); }
    void addDimAngular(const DRW_DimAngular* d) override { StoreDim(d); }
    void addDimAngular3P(const DRW_DimAngular3p* d) override { StoreDim(d); }
    void addDimOrdinate(const DRW_DimOrdinate* d) override { StoreDim(d); }

    // ---- unused write-side callbacks --------------------------------------
    void writeHeader(DRW_Header&) override {}
    void writeBlocks() override {}
    void writeBlockRecords() override {}
    void writeEntities() override {}
    void writeLTypes() override {}
    void writeLayers() override {}
    void writeTextstyles() override {}
    void writeVports() override {}
    void writeDimstyles() override {}
    void writeObjects() override {}
    void writeAppId() override {}

private:
    template <typename T>
    void StoreDim(const T* d) {
        if (!d) return;
        DrawItem item;
        item.kind = DrawItem::Kind::Dimension;
        item.dimBlock = Upper(const_cast<T*>(d)->getName());
        item.base = MakeBase(*d);
        if (item.dimBlock.empty()) return;
        Push(std::move(item));
    }

    void Store(std::shared_ptr<DRW_Entity> entity, const PrimBase& base) {
        if (!entity) return;
        DrawItem item;
        item.kind = DrawItem::Kind::Entity;
        item.entity = std::move(entity);
        item.base = base;
        Push(std::move(item));
    }

    void Push(DrawItem&& item) {
        if (count_ >= kMaxItems) {
            doc.truncated = true;
            return;
        }
        if (!curBlock_.empty()) {
            auto it = doc.blocks.find(curBlock_);
            if (it == doc.blocks.end()) return;
            it->second.items.push_back(std::move(item));
            ++count_;
            return;
        }
        if (item.base.paperSpace) {
            doc.paper.push_back(std::move(item));
        } else {
            doc.model.push_back(std::move(item));
        }
        ++count_;
    }

    std::string curBlock_;
    std::unordered_map<int, std::string> handleToBlock_;
    std::size_t count_ = 0;
};

bool HasHeader(const std::uint8_t* data, std::size_t size, const char* magic) {
    const std::size_t n = std::strlen(magic);
    if (!data || size < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (data[i] != static_cast<std::uint8_t>(magic[i])) return false;
    }
    return true;
}

bool ParseWithDwg(const std::uint8_t* data, std::size_t size, Document& out) {
    Collector c;
    dwgRW reader("");
    bool ok = false;
    try {
        ok = reader.readBuffer(data, static_cast<std::uint64_t>(size), &c, true);
    } catch (...) {
        ok = false;
    }
    if (!ok && !c.hasAnyGeometry()) return false;
    c.doc.format = "DWG";
    c.doc.version = VersionName(reader.getVersion());
    c.doc.parseOk = ok || c.hasAnyGeometry();
    out = std::move(c.doc);
    return true;
}

bool ParseWithDxf(const std::uint8_t* data, std::size_t size, Document& out) {
    Collector c;
    dxfRW reader("");
    bool ok = false;
    try {
        std::string content(reinterpret_cast<const char*>(data), size);
        ok = reader.readBuffer(&c, true, content);
    } catch (...) {
        ok = false;
    }
    if (!ok && !c.hasAnyGeometry()) return false;
    c.doc.format = "DXF";
    c.doc.version = VersionName(reader.getVersion());
    c.doc.parseOk = ok || c.hasAnyGeometry();
    out = std::move(c.doc);
    return true;
}

}  // namespace

bool ParseCad(const std::uint8_t* data, std::size_t size, bool preferDwg, Document& doc) {
    doc = Document{};
    if (!data || size < 16) return false;

    const bool dwgMagic = HasHeader(data, size, "AC10");
    if (preferDwg || dwgMagic) {
        if (ParseWithDwg(data, size, doc)) return true;
        if (dwgMagic) return false;  // definitely a DWG; do not feed it to the DXF reader
    }
    return ParseWithDxf(data, size, doc);
}

}  // namespace cad