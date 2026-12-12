#include "player/PlayerController.h"

#include "Camera.hpp"
#include "InputManager.hpp"
#include "Scene.hpp"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>

PlayerController::PlayerController(PlayerMovementConfig config) : config_(config) {}

void PlayerController::reset(const glm::vec3& feetPosition) {
    position_ = feetPosition;
    velocity_ = glm::vec3(0.0f);
    grounded_ = true;
    crouching_ = false;
}

void PlayerController::applyFriction(float deltaTime) {
    glm::vec3 horizontalVelocity = velocity_;
    horizontalVelocity.y = 0.0f;
    const float speed = glm::length(horizontalVelocity);
    if (speed <= 0.0001f) return;

    const float control = std::max(speed, config_.stopSpeed);
    const float drop = control * config_.groundFriction * deltaTime;
    const float newSpeed = std::max(0.0f, speed - drop);
    velocity_.x *= newSpeed / speed;
    velocity_.z *= newSpeed / speed;
}

void PlayerController::accelerate(const glm::vec3& wishDirection, float wishSpeed,
                                  float acceleration, float deltaTime) {
    if (wishSpeed <= 0.0f) return;
    const float currentSpeed = glm::dot(velocity_, wishDirection);
    const float addSpeed = wishSpeed - currentSpeed;
    if (addSpeed <= 0.0f) return;

    const float accelerationSpeed = std::min(acceleration * wishSpeed * deltaTime, addSpeed);
    velocity_ += wishDirection * accelerationSpeed;
}

void PlayerController::updateCrouch(const InputManager& input, const Scene& scene) {
    if (input.keyDown(GLFW_KEY_LEFT_CONTROL)) {
        crouching_ = true;
        return;
    }

    if (!crouching_) return;
    // The existing collision system accepts a height, so restoring the capsule
    // is safe: remain crouched whenever the standing body would intersect.
    if (!scene.blocked(position_, config_.playerRadius, config_.standingHeight)) {
        crouching_ = false;
    }
}

void PlayerController::moveHorizontal(const Scene& scene, float deltaTime) {
    const float height = crouching_ ? config_.crouchingHeight : config_.standingHeight;
    const glm::vec3 before = position_;
    position_ = scene.move(position_, glm::vec3(velocity_.x * deltaTime, 0.0f,
                                                 velocity_.z * deltaTime),
                           config_.playerRadius, height);

    // Keep the velocity component that slid along a wall and discard only the
    // component blocked by the axis-separated legacy collision solver.
    if (std::abs(position_.x - (before.x + velocity_.x * deltaTime)) > 0.0001f) velocity_.x = 0.0f;
    if (std::abs(position_.z - (before.z + velocity_.z * deltaTime)) > 0.0001f) velocity_.z = 0.0f;
}

void PlayerController::update(InputManager& input, const Scene& scene, float deltaTime) {
    const float dt = std::clamp(deltaTime, 0.0f, config_.maxFrameDelta);
    if (dt <= 0.0f) return;

    if (input.captured()) {
        const glm::vec2 mouseDelta = input.consumeMouseDelta();
        yaw_ -= mouseDelta.x * config_.mouseSensitivity;
        pitch_ -= mouseDelta.y * config_.mouseSensitivity;
        pitch_ = glm::clamp(pitch_, glm::radians(-89.0f), glm::radians(89.0f));
    } else {
        input.consumeMouseDelta();
    }

    updateCrouch(input, scene);
    const glm::vec3 forward(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
    const glm::vec3 right(std::cos(yaw_), 0.0f, -std::sin(yaw_));
    glm::vec3 wishDirection(0.0f);
    if (input.keyDown(GLFW_KEY_W)) wishDirection += forward;
    if (input.keyDown(GLFW_KEY_S)) wishDirection -= forward;
    if (input.keyDown(GLFW_KEY_D)) wishDirection += right;
    if (input.keyDown(GLFW_KEY_A)) wishDirection -= right;
    if (glm::dot(wishDirection, wishDirection) > 0.0f) wishDirection = glm::normalize(wishDirection);

    const bool wantsJump = config_.autoBunnyHop ? input.keyDown(GLFW_KEY_SPACE)
                                                 : input.keyPressed(GLFW_KEY_SPACE);
    if (grounded_) {
        applyFriction(dt);
        if (wantsJump) {
            velocity_.y = config_.jumpImpulse;
            grounded_ = false;
        }
    }

    const bool sprinting = input.keyDown(GLFW_KEY_LEFT_SHIFT) && !crouching_;
    const float maxGroundSpeed = crouching_ ? config_.crouchSpeed
                                : (sprinting ? config_.sprintSpeed : config_.walkSpeed);
    if (grounded_) {
        accelerate(wishDirection, maxGroundSpeed, config_.groundAcceleration, dt);
    } else {
        // GoldSrc-style air acceleration intentionally caps wish speed without
        // applying ground friction, preserving momentum for manual bhops.
        accelerate(wishDirection, std::min(maxGroundSpeed, config_.airSpeedCap),
                   config_.airAcceleration, dt);
    }

    moveHorizontal(scene, dt);

    velocity_.y += config_.gravity * dt;
    const float height = crouching_ ? config_.crouchingHeight : config_.standingHeight;
    const float nextY = position_.y + velocity_.y * dt;
    if (velocity_.y > 0.0f) {
        glm::vec3 nextPosition = position_;
        nextPosition.y = nextY;
        // The scene's existing capsule-vs-brush query also catches ceilings.
        // Do not invent new collision geometry here; stop only the vertical
        // component when that established query reports a solid obstruction.
        if (scene.blocked(nextPosition, config_.playerRadius, height)) {
            velocity_.y = 0.0f;
        } else {
            position_.y = nextY;
        }
    } else {
        position_.y = nextY;
    }
    const float groundY = scene.floorHeight();
    if (position_.y <= groundY) {
        position_.y = groundY;
        velocity_.y = 0.0f;
        grounded_ = true;
    } else {
        grounded_ = false;
    }
}

void PlayerController::applyCamera(Camera& camera) const {
    camera.eyeHeight = crouching_ ? config_.crouchingEyeHeight : config_.standingEyeHeight;
    camera.setFirstPerson(position_, yaw_, pitch_);
}
