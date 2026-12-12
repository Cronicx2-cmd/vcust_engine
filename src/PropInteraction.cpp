#include "PropInteraction.hpp"

#include "Camera.hpp"
#include "InputManager.hpp"
#include <GLFW/glfw3.h>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

PropInteraction::PropInteraction(PropInteractionConfig config) : config_(config) {}

void PropInteraction::reset() {
    state_ = PropCarryState::None;
    heldPropId_ = 0;
    lookAtPropId_ = 0;
    // Leave holster to lerp back naturally so weapon restore stays smooth across map loads.
}

void PropInteraction::update(InputManager& input,
                             const Camera& camera,
                             PhysicsScene& physics,
                             float deltaTime,
                             bool inputEnabled) {
    if (!inputEnabled) {
        lookAtPropId_ = 0;
        updateWeaponHolster(deltaTime);
        return;
    }

    if (state_ == PropCarryState::Holding) {
        if (physics.findProp(heldPropId_) == nullptr) {
            heldPropId_ = 0;
            state_ = PropCarryState::None;
        } else {
            updateHold(camera, physics);
            lookAtPropId_ = heldPropId_;

            if (input.keyPressed(GLFW_KEY_E)) {
                drop(physics, true);
            } else if (input.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) {
                throwHeld(physics, camera);
            }
        }
    } else {
        updateLook(camera, physics);
        if (input.keyPressed(GLFW_KEY_E) && lookAtPropId_ != 0) tryPickup(physics);
    }

    updateWeaponHolster(deltaTime);
}

std::string PropInteraction::hintText() const {
    if (state_ == PropCarryState::Holding) return "E - Drop    LMB - Throw";
    if (lookAtPropId_ != 0) return "E - Pick up";
    return {};
}

void PropInteraction::tryPickup(PhysicsScene& physics) {
    if (state_ != PropCarryState::None || lookAtPropId_ == 0) return;
    if (!physics.beginHold(lookAtPropId_)) return;
    heldPropId_ = lookAtPropId_;
    state_ = PropCarryState::Holding;
}

void PropInteraction::drop(PhysicsScene& physics, bool clearVelocities) {
    if (state_ != PropCarryState::Holding || heldPropId_ == 0) return;
    physics.endHold(heldPropId_, clearVelocities);
    heldPropId_ = 0;
    state_ = PropCarryState::None;
}

void PropInteraction::throwHeld(PhysicsScene& physics, const Camera& camera) {
    if (state_ != PropCarryState::Holding || heldPropId_ == 0) return;
    const glm::vec3 forward = camera.forward3D();
    physics.endHold(heldPropId_, false);
    physics.applyThrowImpulse(heldPropId_, forward * config_.throwImpulse);
    heldPropId_ = 0;
    state_ = PropCarryState::None;
}

void PropInteraction::updateHold(const Camera& camera, PhysicsScene& physics) {
    const DynamicPropState* prop = physics.findProp(heldPropId_);
    if (prop == nullptr) return;

    const glm::vec3 eye = camera.eyePosition();
    const glm::vec3 forward = camera.forward3D();

    // Clamp hold distance against world geometry so props don't tunnel into walls.
    float holdDistance = config_.holdDistance;
    const PhysicsRayHit wallHit = physics.raycast(
        eye, forward, config_.holdDistance + 0.35f, PhysicsCategory::World);
    if (wallHit.hit) {
        const float propRadius = 0.5f * glm::length(prop->localAabbMax - prop->localAabbMin) * prop->scale * 0.5f;
        holdDistance = std::max(config_.holdMinDistance, wallHit.distance - std::max(0.2f, propRadius));
    }

    const glm::vec3 targetCenter = eye + forward * holdDistance;
    // Keep the prop roughly upright while carried (Source-style gravity gun feel).
    const float yaw = std::atan2(-forward.x, -forward.z);
    const glm::quat targetOrientation = glm::angleAxis(yaw, glm::vec3(0.f, 1.f, 0.f));

    physics.setHeldTarget(
        heldPropId_, targetCenter, targetOrientation, config_.holdPositionGain, config_.holdMaxSpeed);
}

void PropInteraction::updateLook(const Camera& camera, const PhysicsScene& physics) {
    lookAtPropId_ = 0;
    const PhysicsRayHit hit = physics.raycast(
        camera.eyePosition(),
        camera.forward3D(),
        config_.interactionDistance,
        PhysicsCategory::Prop);
    if (hit.hit && hit.isProp) {
        const DynamicPropState* prop = physics.findProp(hit.propId);
        if (prop != nullptr && prop->interactable && !prop->held) lookAtPropId_ = hit.propId;
    }
}

void PropInteraction::updateWeaponHolster(float deltaTime) {
    const float target = (state_ == PropCarryState::Holding) ? 1.f : 0.f;
    const float speed = std::max(0.1f, config_.weaponHolsterSpeed);
    weaponHolster_ += (target - weaponHolster_) * std::min(1.f, speed * deltaTime);
    weaponHolster_ = std::clamp(weaponHolster_, 0.f, 1.f);
}
