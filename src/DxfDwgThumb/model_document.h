// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cad {

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct ModelTri {
    Vec3 a;
    Vec3 b;
    Vec3 c;
};

struct ModelCurve {
    std::vector<Vec3> pts;
};

// Neutral 3D model description used by STL mesh and STEP BREP edge formats.
struct ModelDocument {
    std::string format;                 // "STL" or "STEP"
    std::vector<ModelTri> triangles;    // STL triangle mesh
    std::vector<ModelCurve> curves;     // STEP sampled 3D edges
    bool truncated = false;
};

// Parses binary/ASCII STL triangles. Never throws.
bool ParseStl(const std::uint8_t* data, std::size_t size, ModelDocument& doc);

// Parses STEP (ISO-10303-21) BREP edges into sampled 3D polylines. Never throws.
bool ParseStep(const std::uint8_t* data, std::size_t size, ModelDocument& doc);

}  // namespace cad