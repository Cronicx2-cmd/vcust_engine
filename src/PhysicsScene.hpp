#pragma once

#include "Scene.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Collision categories for ReactPhysics3D bitmasks.
namespace PhysicsCategory {
inline constexpr unsigned short World = 0x0001;
inline constexpr unsigned short Prop = 0x0002;
inline constexpr unsigned short HeldProp = 0x0004;
}

struct PhysicsRayHit {
    bool hit{false};
    float distance{0.f};
    glm::vec3 point{0.f};
    glm::vec3 normal{0.f, 1.f, 0.f};
    std::uint32_t propId{0}; // non-zero when a dynamic prop was hit
    bool isProp{false};
};

struct DynamicPropDesc {
    std::string name;
    std::string modelPath;
    glm::vec3 spawnPosition{0.f}; // intended mesh feet / placement origin
    float yawRadians{0.f};
    float scale{1.f};
    float mass{25.f};
    glm::vec3 localAabbMin{0.f};
    glm::vec3 localAabbMax{0.f};
    bool interactable{true};
};

struct DynamicPropState {
    std::uint32_t id{0};
    std::string name;
    std::string modelPath;
    float scale{1.f};
    float mass{25.f};
    bool interactable{true};
    bool held{false};
    glm::vec3 position{0.f};      // rigid-body center
    glm::quat orientation{1.f, 0.f, 0.f, 0.f};
    glm::vec3 localAabbMin{0.f};
    glm::vec3 localAabbMax{0.f};
    glm::vec3 localCenter{0.f};   // mesh AABB center in model space
    glm::mat4 modelMatrix{1.f};   // world matrix for rendering
    Aabb worldAabb{};
};

// Engine-facing ReactPhysics3D bridge. Rendering continues to use Scene;
// this class owns the corresponding collision world and its lifecycle.
class PhysicsScene {
public:
    PhysicsScene();
    ~PhysicsScene();
    PhysicsScene(const PhysicsScene&) = delete;
    PhysicsScene& operator=(const PhysicsScene&) = delete;

    // Rebuilds static world geometry. Keeps PhysicsCommon / PhysicsWorld alive.
    // Clears and recreates dynamic props from the provided descriptors.
    void rebuild(const Scene& scene, const std::vector<DynamicPropDesc>& dynamicProps = {});

    void step(float deltaTime);

    std::size_t staticColliderCount() const;
    std::size_t dynamicPropCount() const;

    const std::vector<DynamicPropState>& dynamicProps() const;
    DynamicPropState* findProp(std::uint32_t id);
    const DynamicPropState* findProp(std::uint32_t id) const;

    PhysicsRayHit raycast(const glm::vec3& origin,
                          const glm::vec3& direction,
                          float maxDistance,
                          unsigned short categoryMask = 0xFFFF) const;

    // Holding helpers — do not destroy/recreate the physics world.
    bool beginHold(std::uint32_t propId);
    void endHold(std::uint32_t propId, bool clearVelocities);
    void setHeldTarget(std::uint32_t propId,
                       const glm::vec3& targetCenter,
                       const glm::quat& targetOrientation,
                       float positionGain,
                       float maxSpeed);
    void applyThrowImpulse(std::uint32_t propId, const glm::vec3& worldImpulse);

    // Player capsule vs dynamic props (excludes held prop).
    bool blocksPlayer(const glm::vec3& feet,
                      float radius,
                      float height,
                      std::uint32_t ignorePropId = 0) const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
