#include "PhysicsScene.hpp"

#include <reactphysics3d/reactphysics3d.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace {
rp3d::Vector3 toRp3d(const glm::vec3& value) {
    return {value.x, value.y, value.z};
}

glm::vec3 toGlm(const rp3d::Vector3& value) {
    return {value.x, value.y, value.z};
}

rp3d::Quaternion toRp3d(const glm::quat& value) {
    return rp3d::Quaternion(value.x, value.y, value.z, value.w);
}

glm::quat toGlm(const rp3d::Quaternion& value) {
    return glm::quat(value.w, value.x, value.y, value.z);
}

glm::mat4 makeModelMatrix(const DynamicPropState& prop) {
    const glm::mat4 translation = glm::translate(glm::mat4(1.f), prop.position);
    const glm::mat4 rotation = glm::mat4_cast(prop.orientation);
    const glm::mat4 scale = glm::scale(glm::mat4(1.f), glm::vec3(prop.scale));
    const glm::mat4 center = glm::translate(glm::mat4(1.f), -prop.localCenter);
    return translation * rotation * scale * center;
}

Aabb makeWorldAabb(const DynamicPropState& prop) {
    const glm::vec3 corners[8] = {
        {prop.localAabbMin.x, prop.localAabbMin.y, prop.localAabbMin.z},
        {prop.localAabbMax.x, prop.localAabbMin.y, prop.localAabbMin.z},
        {prop.localAabbMin.x, prop.localAabbMax.y, prop.localAabbMin.z},
        {prop.localAabbMax.x, prop.localAabbMax.y, prop.localAabbMin.z},
        {prop.localAabbMin.x, prop.localAabbMin.y, prop.localAabbMax.z},
        {prop.localAabbMax.x, prop.localAabbMin.y, prop.localAabbMax.z},
        {prop.localAabbMin.x, prop.localAabbMax.y, prop.localAabbMax.z},
        {prop.localAabbMax.x, prop.localAabbMax.y, prop.localAabbMax.z},
    };
    Aabb bounds;
    bounds.min = glm::vec3(std::numeric_limits<float>::max());
    bounds.max = glm::vec3(std::numeric_limits<float>::lowest());
    for (const glm::vec3& corner : corners) {
        const glm::vec3 world = glm::vec3(prop.modelMatrix * glm::vec4(corner, 1.f));
        bounds.min = glm::min(bounds.min, world);
        bounds.max = glm::max(bounds.max, world);
    }
    return bounds;
}

class ClosestRayCallback : public rp3d::RaycastCallback {
public:
    float closestFraction{1.f};
    rp3d::RaycastInfo hitInfo{};
    bool hasHit{false};

    rp3d::decimal notifyRaycastHit(const rp3d::RaycastInfo& info) override {
        if (info.hitFraction < closestFraction) {
            closestFraction = info.hitFraction;
            hitInfo.worldPoint = info.worldPoint;
            hitInfo.worldNormal = info.worldNormal;
            hitInfo.hitFraction = info.hitFraction;
            hitInfo.triangleIndex = info.triangleIndex;
            hitInfo.body = info.body;
            hitInfo.collider = info.collider;
            hasHit = true;
        }
        return closestFraction;
    }
};
}

class PhysicsScene::Impl {
public:
    struct OwnedProp {
        DynamicPropState state;
        rp3d::RigidBody* body{nullptr};
        rp3d::BoxShape* shape{nullptr};
        rp3d::Collider* collider{nullptr};
    };

    rp3d::PhysicsCommon common;
    rp3d::PhysicsWorld* world{nullptr};
    std::vector<rp3d::RigidBody*> staticBodies;
    std::vector<rp3d::BoxShape*> staticShapes;
    std::size_t colliderCount{0};
    std::vector<OwnedProp> props;
    std::vector<DynamicPropState> propStates;
    std::unordered_map<std::uint32_t, std::size_t> propIndex;
    std::uint32_t nextPropId{1};
    float accumulator{0.f};
    static constexpr float kFixedDt = 1.f / 60.f;

    Impl() {
        rp3d::PhysicsWorld::WorldSettings settings;
        settings.gravity = rp3d::Vector3(0.f, -15.f, 0.f);
        settings.worldName = "vcust_world";
        world = common.createPhysicsWorld(settings);
    }

    ~Impl() {
        clearDynamicProps();
        clearStatic();
        if (world != nullptr) common.destroyPhysicsWorld(world);
        world = nullptr;
    }

    void clearStatic() {
        for (rp3d::RigidBody* body : staticBodies) world->destroyRigidBody(body);
        staticBodies.clear();
        for (rp3d::BoxShape* shape : staticShapes) common.destroyBoxShape(shape);
        staticShapes.clear();
        colliderCount = 0;
    }

    void clearDynamicProps() {
        for (OwnedProp& prop : props) {
            if (prop.body != nullptr) world->destroyRigidBody(prop.body);
            if (prop.shape != nullptr) common.destroyBoxShape(prop.shape);
            prop.body = nullptr;
            prop.shape = nullptr;
            prop.collider = nullptr;
        }
        props.clear();
        propStates.clear();
        propIndex.clear();
    }

    void addStaticBox(const Aabb& bounds, unsigned short category = PhysicsCategory::World) {
        const glm::vec3 size = bounds.max - bounds.min;
        if (glm::any(glm::lessThanEqual(size, glm::vec3(0.f)))) return;
        const glm::vec3 center = (bounds.min + bounds.max) * 0.5f;
        rp3d::RigidBody* body = world->createRigidBody(
            rp3d::Transform(toRp3d(center), rp3d::Quaternion::identity()));
        body->setType(rp3d::BodyType::STATIC);
        const glm::vec3 halfSize = glm::max((size * 0.5f) - glm::vec3(0.04f), glm::vec3(0.005f));
        rp3d::BoxShape* shape = common.createBoxShape(toRp3d(halfSize));
        rp3d::Collider* collider = body->addCollider(shape, rp3d::Transform::identity());
        collider->setCollisionCategoryBits(category);
        collider->setCollideWithMaskBits(PhysicsCategory::Prop | PhysicsCategory::HeldProp | PhysicsCategory::World);
        staticBodies.push_back(body);
        staticShapes.push_back(shape);
        ++colliderCount;
    }

    void syncPropState(OwnedProp& prop) {
        const rp3d::Transform transform = prop.body->getTransform();
        prop.state.position = toGlm(transform.getPosition());
        prop.state.orientation = toGlm(transform.getOrientation());
        prop.state.modelMatrix = makeModelMatrix(prop.state);
        prop.state.worldAabb = makeWorldAabb(prop.state);
        const auto it = propIndex.find(prop.state.id);
        if (it != propIndex.end() && it->second < propStates.size())
            propStates[it->second] = prop.state;
    }

    OwnedProp* getOwned(std::uint32_t id) {
        const auto it = propIndex.find(id);
        if (it == propIndex.end() || it->second >= props.size()) return nullptr;
        return &props[it->second];
    }

    const OwnedProp* getOwned(std::uint32_t id) const {
        const auto it = propIndex.find(id);
        if (it == propIndex.end() || it->second >= props.size()) return nullptr;
        return &props[it->second];
    }

    void setHeldCollision(OwnedProp& prop, bool held) {
        if (prop.collider == nullptr) return;
        if (held) {
            prop.collider->setCollisionCategoryBits(PhysicsCategory::HeldProp);
            // Held props still collide with the world to avoid deep wall clipping,
            // but ignore other props to reduce jitter while carried.
            prop.collider->setCollideWithMaskBits(PhysicsCategory::World);
        } else {
            prop.collider->setCollisionCategoryBits(PhysicsCategory::Prop);
            prop.collider->setCollideWithMaskBits(
                PhysicsCategory::World | PhysicsCategory::Prop | PhysicsCategory::HeldProp);
        }
    }

    std::uint32_t addDynamicProp(const DynamicPropDesc& desc) {
        glm::vec3 localMin = desc.localAabbMin;
        glm::vec3 localMax = desc.localAabbMax;
        if (glm::any(glm::lessThanEqual(localMax - localMin, glm::vec3(1e-4f)))) {
            localMin = glm::vec3(-0.3f, 0.f, -0.3f);
            localMax = glm::vec3(0.3f, 1.f, 0.3f);
        }

        OwnedProp prop;
        prop.state.id = nextPropId++;
        prop.state.name = desc.name;
        prop.state.modelPath = desc.modelPath;
        prop.state.scale = std::max(0.01f, desc.scale);
        prop.state.mass = std::max(0.1f, desc.mass);
        prop.state.interactable = desc.interactable;
        prop.state.localAabbMin = localMin;
        prop.state.localAabbMax = localMax;
        prop.state.localCenter = (localMin + localMax) * 0.5f;

        const glm::vec3 halfExtents = (localMax - localMin) * prop.state.scale * 0.5f;
        const glm::quat yaw = glm::angleAxis(desc.yawRadians, glm::vec3(0.f, 1.f, 0.f));
        const glm::vec3 centerWorld = desc.spawnPosition + yaw * (prop.state.localCenter * prop.state.scale);

        prop.body = world->createRigidBody(rp3d::Transform(toRp3d(centerWorld), toRp3d(yaw)));
        prop.body->setType(rp3d::BodyType::DYNAMIC);
        prop.body->setMass(prop.state.mass);
        prop.body->enableGravity(true);
        prop.body->setLinearDamping(0.15f);
        prop.body->setAngularDamping(0.25f);
        prop.body->setIsAllowedToSleep(true);
        prop.body->setUserData(reinterpret_cast<void*>(static_cast<std::uintptr_t>(prop.state.id)));

        const float margin = 0.04f;
        const glm::vec3 adjustedHalfExtents = glm::max(halfExtents - glm::vec3(margin), glm::vec3(0.01f));
        prop.shape = common.createBoxShape(toRp3d(adjustedHalfExtents));
        prop.collider = prop.body->addCollider(prop.shape, rp3d::Transform::identity());
        prop.collider->getMaterial().setBounciness(0.15f);
        prop.collider->getMaterial().setFrictionCoefficient(0.55f);
        setHeldCollision(prop, false);
        prop.body->updateMassPropertiesFromColliders();
        prop.body->setMass(prop.state.mass);

        const std::uint32_t id = prop.state.id;
        propIndex[id] = props.size();
        propStates.push_back(prop.state);
        props.push_back(std::move(prop));
        syncPropState(props.back());
        return id;
    }
};

PhysicsScene::PhysicsScene() : impl_(std::make_unique<Impl>()) {}
PhysicsScene::~PhysicsScene() = default;

void PhysicsScene::rebuild(const Scene& scene, const std::vector<DynamicPropDesc>& dynamicProps) {
    // Keep PhysicsCommon and PhysicsWorld alive across map transitions. Bodies
    // must go first because their colliders reference the shapes we release next.
    impl_->clearDynamicProps();
    impl_->clearStatic();
    impl_->accumulator = 0.f;

    for (const Aabb& wall : scene.walls) impl_->addStaticBox(wall);
    for (const ConvexBrush& brush : scene.brushes) impl_->addStaticBox({brush.min, brush.max});
    for (const SceneProp& prop : scene.props)
        if (prop.solid) impl_->addStaticBox(prop.bounds);
    std::cout << "[FLOOR DEBUG] floors=" << scene.floors.size() << " bounds.min.y=" << scene.bounds.min.y << "\n";
    for (const auto& f : scene.floors) {
        std::cout << "  floor minY=" << f.min.y << " maxY=" << f.max.y << "\n";
    }

    // Floors are required once dynamic props exist; previously omitted because
    // the world only served horizontal static queries.
    for (const Aabb& floor : scene.floors) {
        impl_->addStaticBox({{floor.min.x, floor.min.y - 0.1f, floor.min.z},
        {floor.max.x, floor.min.y,        floor.max.z}});
    }
    if (scene.floors.empty()) {
        impl_->addStaticBox({{scene.bounds.min.x, scene.bounds.min.y - 0.1f, scene.bounds.min.z},
                             {scene.bounds.max.x, scene.bounds.min.y, scene.bounds.max.z}});
    }

    const float yMin = scene.bounds.min.y;
    const float yMax = scene.bounds.max.y;
    constexpr float thickness = 0.05f;
    impl_->addStaticBox({{scene.bounds.min.x - thickness, yMin, scene.bounds.min.z},
                         {scene.bounds.min.x, yMax, scene.bounds.max.z}});
    impl_->addStaticBox({{scene.bounds.max.x, yMin, scene.bounds.min.z},
                         {scene.bounds.max.x + thickness, yMax, scene.bounds.max.z}});
    impl_->addStaticBox({{scene.bounds.min.x, yMin, scene.bounds.min.z - thickness},
                         {scene.bounds.max.x, yMax, scene.bounds.min.z}});
    impl_->addStaticBox({{scene.bounds.min.x, yMin, scene.bounds.max.z},
                         {scene.bounds.max.x, yMax, scene.bounds.max.z + thickness}});

    for (const DynamicPropDesc& desc : dynamicProps) impl_->addDynamicProp(desc);
}

void PhysicsScene::step(float deltaTime) {
    if (impl_->world == nullptr) return;
    const float dt = std::clamp(deltaTime, 0.f, 0.05f);
    impl_->accumulator += dt;
    int steps = 0;
    while (impl_->accumulator >= Impl::kFixedDt && steps < 5) {
        impl_->world->update(Impl::kFixedDt);
        impl_->accumulator -= Impl::kFixedDt;
        ++steps;
    }
    if (steps == 0 && dt > 0.f) {
        // Keep the sim responsive at very low frame pacing without exploding.
        impl_->world->update(dt);
        impl_->accumulator = 0.f;
    }

    for (Impl::OwnedProp& prop : impl_->props) impl_->syncPropState(prop);
}

std::size_t PhysicsScene::staticColliderCount() const { return impl_->colliderCount; }
std::size_t PhysicsScene::dynamicPropCount() const { return impl_->props.size(); }

const std::vector<DynamicPropState>& PhysicsScene::dynamicProps() const {
    return impl_->propStates;
}

DynamicPropState* PhysicsScene::findProp(std::uint32_t id) {
    Impl::OwnedProp* owned = impl_->getOwned(id);
    return owned != nullptr ? &owned->state : nullptr;
}

const DynamicPropState* PhysicsScene::findProp(std::uint32_t id) const {
    const Impl::OwnedProp* owned = impl_->getOwned(id);
    return owned != nullptr ? &owned->state : nullptr;
}

PhysicsRayHit PhysicsScene::raycast(const glm::vec3& origin,
                                    const glm::vec3& direction,
                                    float maxDistance,
                                    unsigned short categoryMask) const {
    PhysicsRayHit result;
    const glm::vec3 dir = glm::normalize(direction);
    if (maxDistance <= 0.f || impl_->world == nullptr) return result;

    const rp3d::Vector3 start = toRp3d(origin);
    const rp3d::Vector3 end = toRp3d(origin + dir * maxDistance);
    const rp3d::Ray ray(start, end);
    ClosestRayCallback callback;
    impl_->world->raycast(ray, &callback, categoryMask);
    if (!callback.hasHit) return result;

    result.hit = true;
    result.distance = callback.hitInfo.hitFraction * maxDistance;
    result.point = toGlm(callback.hitInfo.worldPoint);
    result.normal = toGlm(callback.hitInfo.worldNormal);
    if (callback.hitInfo.body != nullptr) {
        const void* userData = callback.hitInfo.body->getUserData();
        const auto propId = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(userData));
        if (propId != 0 && impl_->getOwned(propId) != nullptr) {
            result.isProp = true;
            result.propId = propId;
        }
    }
    return result;
}

bool PhysicsScene::beginHold(std::uint32_t propId) {
    Impl::OwnedProp* owned = impl_->getOwned(propId);
    if (owned == nullptr || !owned->state.interactable || owned->state.held) return false;

    owned->state.held = true;
    owned->body->setIsSleeping(false);
    owned->body->setLinearDamping(2.5f);
    owned->body->setAngularDamping(4.0f);
    owned->body->setLinearVelocity(rp3d::Vector3::zero());
    owned->body->setAngularVelocity(rp3d::Vector3::zero());
    impl_->setHeldCollision(*owned, true);
    return true;
}

void PhysicsScene::endHold(std::uint32_t propId, bool clearVelocities) {
    Impl::OwnedProp* owned = impl_->getOwned(propId);
    if (owned == nullptr || !owned->state.held) return;

    owned->state.held = false;
    owned->body->setLinearDamping(0.15f);
    owned->body->setAngularDamping(0.25f);
    if (clearVelocities) {
        owned->body->setLinearVelocity(rp3d::Vector3::zero());
        owned->body->setAngularVelocity(rp3d::Vector3::zero());
    }
    impl_->setHeldCollision(*owned, false);
    owned->body->setIsSleeping(false);
}

void PhysicsScene::setHeldTarget(std::uint32_t propId,
                                 const glm::vec3& targetCenter,
                                 const glm::quat& targetOrientation,
                                 float positionGain,
                                 float maxSpeed) {
    Impl::OwnedProp* owned = impl_->getOwned(propId);
    if (owned == nullptr || !owned->state.held) return;

    const glm::vec3 current = toGlm(owned->body->getTransform().getPosition());
    glm::vec3 delta = targetCenter - current;
    glm::vec3 desiredVelocity = delta * std::max(0.f, positionGain);
    const float speed = glm::length(desiredVelocity);
    if (speed > maxSpeed && speed > 1e-4f) desiredVelocity *= maxSpeed / speed;

    owned->body->setIsSleeping(false);
    owned->body->setLinearVelocity(toRp3d(desiredVelocity));

    // Soft upright / camera-aligned orientation without fighting walls hard.
    const glm::quat currentQ = toGlm(owned->body->getTransform().getOrientation());
    const glm::quat desiredQ = glm::normalize(targetOrientation);
    const glm::quat deltaQ = desiredQ * glm::inverse(currentQ);
    const float angle = 2.f * std::acos(std::clamp(deltaQ.w, -1.f, 1.f));
    if (angle > 1e-3f) {
        glm::vec3 axis(deltaQ.x, deltaQ.y, deltaQ.z);
        const float axisLen = glm::length(axis);
        if (axisLen > 1e-4f) {
            axis /= axisLen;
            const float angularGain = 8.f;
            glm::vec3 angular = axis * angle * angularGain;
            const float maxAngular = 10.f;
            const float angSpeed = glm::length(angular);
            if (angSpeed > maxAngular) angular *= maxAngular / angSpeed;
            owned->body->setAngularVelocity(toRp3d(angular));
        }
    } else {
        owned->body->setAngularVelocity(rp3d::Vector3::zero());
    }
}

void PhysicsScene::applyThrowImpulse(std::uint32_t propId, const glm::vec3& worldImpulse) {
    Impl::OwnedProp* owned = impl_->getOwned(propId);
    if (owned == nullptr) return;
    owned->body->setIsSleeping(false);
    const float mass = std::max(0.1f, owned->body->getMass());
    const rp3d::Vector3 deltaVelocity = toRp3d(worldImpulse / mass);
    owned->body->setLinearVelocity(owned->body->getLinearVelocity() + deltaVelocity);
    // Mild tumble so thrown props rotate instead of sliding rigidly.
    const float spin = glm::length(worldImpulse) * 0.05f;
    owned->body->setAngularVelocity(owned->body->getAngularVelocity() +
                                    rp3d::Vector3(spin * 0.7f, spin * 0.25f, -spin * 0.55f));
}

bool PhysicsScene::blocksPlayer(const glm::vec3& feet,
                                float radius,
                                float height,
                                std::uint32_t ignorePropId) const {
    for (const Impl::OwnedProp& prop : impl_->props) {
        if (prop.state.id == ignorePropId || prop.state.held) continue;
        const Aabb& bounds = prop.state.worldAabb;
        if (feet.y + height < bounds.min.y || feet.y > bounds.max.y) continue;
        const float dx = feet.x - std::clamp(feet.x, bounds.min.x, bounds.max.x);
        const float dz = feet.z - std::clamp(feet.z, bounds.min.z, bounds.max.z);
        if (dx * dx + dz * dz < radius * radius) return true;
    }
    return false;
}
