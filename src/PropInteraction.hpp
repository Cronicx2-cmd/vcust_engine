#pragma once

#include "PhysicsScene.hpp"
#include <cstdint>
#include <string>

class Camera;
class InputManager;

enum class PropCarryState : std::uint8_t {
    None = 0,
    Holding = 1
};

struct PropInteractionConfig {
    float interactionDistance{2.75f};
    float holdDistance{1.35f};
    float holdMinDistance{0.75f};
    float holdPositionGain{14.f};
    float holdMaxSpeed{12.f};
    float throwImpulse{420.f};
    float weaponHolsterSpeed{6.f};
};

// Source-inspired use/carry/throw for dynamic physics props.
// Kept separate from PlayerController so look/move code stays untouched.
class PropInteraction {
public:
    explicit PropInteraction(PropInteractionConfig config = {});

    void reset();
    void update(InputManager& input,
                const Camera& camera,
                PhysicsScene& physics,
                float deltaTime,
                bool inputEnabled);

    PropCarryState state() const { return state_; }
    bool isHolding() const { return state_ == PropCarryState::Holding; }
    std::uint32_t heldPropId() const { return heldPropId_; }
    std::uint32_t lookAtPropId() const { return lookAtPropId_; }
    float weaponHolster() const { return weaponHolster_; }
    const PropInteractionConfig& config() const { return config_; }
    PropInteractionConfig& config() { return config_; }

    // Subtle HUD copy; empty when nothing relevant is in focus.
    std::string hintText() const;

private:
    void tryPickup(PhysicsScene& physics);
    void drop(PhysicsScene& physics, bool clearVelocities);
    void throwHeld(PhysicsScene& physics, const Camera& camera);
    void updateHold(const Camera& camera, PhysicsScene& physics);
    void updateLook(const Camera& camera, const PhysicsScene& physics);
    void updateWeaponHolster(float deltaTime);

    PropInteractionConfig config_;
    PropCarryState state_{PropCarryState::None};
    std::uint32_t heldPropId_{0};
    std::uint32_t lookAtPropId_{0};
    float weaponHolster_{0.f};
};
