#pragma once
#include <glad/glad.h>
#include <glm/glm.hpp>
#include <string>
#include <utility>

class Model {
public:
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    int indexCount = 0;
    glm::vec3 localAabbMin{0.f};
    glm::vec3 localAabbMax{0.f};
    bool hasLocalAabb{false};

    Model() = default;
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;
    Model(Model&& other) noexcept { *this = std::move(other); }
    Model& operator=(Model&& other) noexcept {
        if (this == &other) return *this;
        if (ebo) glDeleteBuffers(1, &ebo);
        if (vbo) glDeleteBuffers(1, &vbo);
        if (vao) glDeleteVertexArrays(1, &vao);
        vao = other.vao; vbo = other.vbo; ebo = other.ebo;
        indexCount = other.indexCount;
        localAabbMin = other.localAabbMin;
        localAabbMax = other.localAabbMax;
        hasLocalAabb = other.hasLocalAabb;
        other.vao = other.vbo = other.ebo = 0;
        other.indexCount = 0;
        other.hasLocalAabb = false;
        return *this;
    }

    bool load(const std::string& path);
    bool load(const std::string& path, const std::string& objectName);

    // Parses an OBJ for bounds without touching OpenGL state.
    static bool computeLocalAabb(const std::string& path,
                                 glm::vec3& outMin,
                                 glm::vec3& outMax,
                                 const std::string& objectName = {});
};