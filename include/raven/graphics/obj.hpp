#pragma once

#include "raven/graphics/engine.hpp"
#include <vector>

namespace raven::graphics {

struct ObjMesh {
    std::vector<Vec3> vertices;
    std::vector<MeshFace> faces;
    std::vector<Vec2> uvs;
    // One row per triangle, missing_uv marks a corner with no OBJ vt.
    std::vector<TexturedMeshFace> uv_faces;
};

// Bounded geometry-only Wavefront OBJ import. Faces (including simple,
// concave planar polygons) are triangulated. UV indices are preserved
// per corner; normals are validated but ignored. No referenced files are opened.
ObjMesh parse_obj(std::string_view source, Color color);
ObjMesh load_obj(const std::string& path, Color color);

} // namespace raven::graphics
