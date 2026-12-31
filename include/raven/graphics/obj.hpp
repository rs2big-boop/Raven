#pragma once

#include "raven/graphics/engine.hpp"
#include <vector>

namespace raven::graphics {

struct ObjMesh {
    std::vector<Vec3> vertices;
    std::vector<MeshFace> faces;
};

// Bounded geometry-only Wavefront OBJ import. Faces (including simple,
// concave planar polygons) are triangulated. UV/normal indices are validated
// but ignored by the flat-color mesh renderer. No referenced files are opened.
ObjMesh parse_obj(std::string_view source, Color color);
ObjMesh load_obj(const std::string& path, Color color);

} // namespace raven::graphics
