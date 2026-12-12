#include "Model.hpp"
#define TINYOBJLOADER_IMPLEMENTATION
#include "external/tiny_obj_loader.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <limits>
#include <vector>

bool Model::load(const std::string& path) {
    return load(path, {});
}

bool Model::load(const std::string& path, const std::string& objectName) {
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;

    const std::string mtlDir =
        std::filesystem::path(path).parent_path().string();

    const bool ret = tinyobj::LoadObj(
        &attrib, &shapes, &materials, &warn, &err,
        path.c_str(), mtlDir.empty() ? nullptr : mtlDir.c_str()
    );
    if (!warn.empty()) std::cout << "WARN: " << warn << std::endl;
    if (!err.empty()) std::cerr << "ERR: " << err << std::endl;
    if (!ret) return false;

    std::vector<float> vertices;
    std::vector<unsigned int> indices;
    glm::vec3 aabbMin(std::numeric_limits<float>::max());
    glm::vec3 aabbMax(std::numeric_limits<float>::lowest());
    bool sawVertex = false;

    for (const auto& shape : shapes) {
        if (!objectName.empty() && shape.name != objectName) {
            continue;
        }

        std::size_t indexOffset = 0;
        for (std::size_t f = 0; f < shape.mesh.num_face_vertices.size(); ++f) {
            const int fv = shape.mesh.num_face_vertices[f];
            const int matId = (f < shape.mesh.material_ids.size())
                ? shape.mesh.material_ids[f]
                : -1;

            float r = 0.7f, g = 0.7f, b = 0.7f;
            if (matId >= 0 && static_cast<std::size_t>(matId) < materials.size()) {
                r = materials[matId].diffuse[0];
                g = materials[matId].diffuse[1];
                b = materials[matId].diffuse[2];
            }

            for (int v = 0; v < fv; ++v) {
                const tinyobj::index_t index = shape.mesh.indices[indexOffset + v];
                if (index.vertex_index < 0) continue;

                const std::size_t vertexOffset =
                    static_cast<std::size_t>(index.vertex_index) * 3;
                if (vertexOffset + 2 >= attrib.vertices.size()) continue;

                // 0..2: Position
                const float px = attrib.vertices[vertexOffset + 0];
                const float py = attrib.vertices[vertexOffset + 1];
                const float pz = attrib.vertices[vertexOffset + 2];
                vertices.push_back(px);
                vertices.push_back(py);
                vertices.push_back(pz);
                aabbMin = glm::min(aabbMin, glm::vec3(px, py, pz));
                aabbMax = glm::max(aabbMax, glm::vec3(px, py, pz));
                sawVertex = true;

                // 3..5: Normal
                if (index.normal_index >= 0) {
                    const std::size_t normalOffset =
                        static_cast<std::size_t>(index.normal_index) * 3;
                    if (normalOffset + 2 < attrib.normals.size()) {
                        vertices.push_back(attrib.normals[normalOffset + 0]);
                        vertices.push_back(attrib.normals[normalOffset + 1]);
                        vertices.push_back(attrib.normals[normalOffset + 2]);
                    } else {
                        vertices.insert(vertices.end(), {0.0f, 1.0f, 0.0f});
                    }
                } else {
                    vertices.insert(vertices.end(), {0.0f, 1.0f, 0.0f});
                }

                // 6..7: UV
                if (index.texcoord_index >= 0) {
                    const std::size_t uvOffset =
                        static_cast<std::size_t>(index.texcoord_index) * 2;
                    if (uvOffset + 1 < attrib.texcoords.size()) {
                        vertices.push_back(attrib.texcoords[uvOffset + 0]);
                        vertices.push_back(1.0f - attrib.texcoords[uvOffset + 1]);
                    } else {
                        vertices.insert(vertices.end(), {0.0f, 0.0f});
                    }
                } else {
                    vertices.insert(vertices.end(), {0.0f, 0.0f});
                }

                // 8..10: Material Diffuse Color (Kd from .mtl)
                vertices.insert(vertices.end(), {r, g, b});

                indices.push_back(static_cast<unsigned int>(indices.size()));
            }
            indexOffset += static_cast<std::size_t>(fv);
        }
    }

    if (indices.empty()) {
        std::cerr << "OBJ object not found or empty: "
                  << (objectName.empty() ? path : objectName) << '\n';
        return false;
    }

    if (sawVertex) {
        localAabbMin = aabbMin;
        localAabbMax = aabbMax;
        hasLocalAabb = true;
    } else {
        hasLocalAabb = false;
    }

    if (ebo) glDeleteBuffers(1, &ebo);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);

    indexCount = static_cast<int>(indices.size());

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);

    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(
        GL_ARRAY_BUFFER,
        vertices.size() * sizeof(float),
        vertices.data(),
        GL_STATIC_DRAW
    );

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(
        GL_ELEMENT_ARRAY_BUFFER,
        indices.size() * sizeof(unsigned int),
        indices.data(),
        GL_STATIC_DRAW
    );

    const GLsizei stride = 11 * static_cast<GLsizei>(sizeof(float));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(
        1, 3, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(3 * sizeof(float))
    );
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(
        2, 2, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(6 * sizeof(float))
    );
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(
        3, 3, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<void*>(8 * sizeof(float))
    );

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

bool Model::computeLocalAabb(const std::string& path,
                             glm::vec3& outMin,
                             glm::vec3& outMax,
                             const std::string& objectName) {
    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;
    const std::string mtlDir = std::filesystem::path(path).parent_path().string();
    if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, path.c_str(),
                          mtlDir.empty() ? nullptr : mtlDir.c_str())) {
        return false;
    }

    glm::vec3 aabbMin(std::numeric_limits<float>::max());
    glm::vec3 aabbMax(std::numeric_limits<float>::lowest());
    bool sawVertex = false;
    for (const auto& shape : shapes) {
        if (!objectName.empty() && shape.name != objectName) continue;
        for (const tinyobj::index_t& index : shape.mesh.indices) {
            if (index.vertex_index < 0) continue;
            const std::size_t vertexOffset = static_cast<std::size_t>(index.vertex_index) * 3;
            if (vertexOffset + 2 >= attrib.vertices.size()) continue;
            const glm::vec3 p(attrib.vertices[vertexOffset + 0],
                              attrib.vertices[vertexOffset + 1],
                              attrib.vertices[vertexOffset + 2]);
            aabbMin = glm::min(aabbMin, p);
            aabbMax = glm::max(aabbMax, p);
            sawVertex = true;
        }
    }
    if (!sawVertex) return false;
    outMin = aabbMin;
    outMax = aabbMax;
    return true;
}

Model::~Model() {
    if (ebo) glDeleteBuffers(1, &ebo);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
}
