#pragma once

#include <glm/glm.hpp>

class Camera;
class InputManager;
struct Scene;

// All movement tuning lives here so maps and game code do not need to know
// about the details of the player simulation.
struct PlayerMovementConfig {
    float walkSpeed{3.0f};
    float sprintSpeed{6.0f};
    float crouchSpeed{1.5f};
    float groundAcceleration{20.0f};
    float groundFriction{8.0f};
    float stopSpeed{2.0f};
    float airAcceleration{7.0f};
    float airSpeedCap{1.5f};
    float jumpImpulse{6.0f};
    float gravity{-20.0f};
    float mouseSensitivity{0.003f};
    float playerRadius{0.3f};
    float standingHeight{1.8f};
    float crouchingHeight{1.1f};
    float standingEyeHeight{1.7f};
    float crouchingEyeHeight{1.0f};
    float maxFrameDelta{0.05f};
    bool autoBunnyHop{false};
};

class PlayerController {
public:
    explicit PlayerController(PlayerMovementConfig config = {});

    void reset(const glm::vec3& feetPosition);
    void update(InputManager& input, const Scene& scene, float deltaTime);
    void applyCamera(Camera& camera) const;

    const glm::vec3& position() const { return position_; }
    const glm::vec3& velocity() const { return velocity_; }
    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }
    bool grounded() const { return grounded_; }
    bool crouching() const { return crouching_; }
    const PlayerMovementConfig& config() const { return config_; }
    PlayerMovementConfig& config() { return config_; }

private:
    void applyFriction(float deltaTime);
    void accelerate(const glm::vec3& wishDirection, float wishSpeed, float acceleration, float deltaTime);
    void moveHorizontal(const Scene& scene, float deltaTime);
    void updateCrouch(const InputManager& input, const Scene& scene);

    PlayerMovementConfig config_;
    glm::vec3 position_{0.0f};
    glm::vec3 velocity_{0.0f};
    float yaw_{0.0f};
    float pitch_{0.0f};
    bool grounded_{true};
    bool crouching_{false};
};
