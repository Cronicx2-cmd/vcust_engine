#include "Enemy.hpp"
#include "OpenGLEngine.hpp"
#include "Camera.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

Enemy::Enemy(EnemyType type, const glm::vec3& startPos)
    : type_(type),
      position_(startPos),
      health_(0.0f),
      maxHealth_(1.0f),
      currentCooldown_(0.0f),
      yaw_(0.0f),
      animPhase_(0.0f) {
    initStats();
    health_ = maxHealth_;
}

void Enemy::initStats() {
    switch (type_) {
        case EnemyType::Grunt:
            maxHealth_ = 50.0f;
            speed_ = 2.0f;
            attackDamage_ = 15.0f;
            attackRange_ = 1.5f;
            attackCooldown_ = 1.0f;
            break;
        case EnemyType::Runner:
            maxHealth_ = 25.0f;
            speed_ = 4.5f;
            attackDamage_ = 8.0f;
            attackRange_ = 1.2f;
            attackCooldown_ = 0.6f;
            break;
        case EnemyType::Tank:
            maxHealth_ = 150.0f;
            speed_ = 1.0f;
            attackDamage_ = 30.0f;
            attackRange_ = 2.0f;
            attackCooldown_ = 2.0f;
            break;
    }
}

void Enemy::update(const glm::vec3& playerPos, float deltaTime, float& playerHealth, const Scene& scene) {
    if (!isAlive()) return;

    if (currentCooldown_ > 0.0f) {
        currentCooldown_ -= deltaTime;
    }

    glm::vec3 toPlayer = playerPos - position_;
    toPlayer.y = 0.0f;
    const float dist = glm::length(toPlayer);

    if (dist > attackRange_) {
        if (dist > 0.1f) {
            const glm::vec3 desired = glm::normalize(toPlayer);
            const float step = speed_ * deltaTime;
            // Direct pursuit is preferred, but when it is blocked probe local
            // steering directions.  Scene::move performs the authoritative
            // collision resolution, so navigation intent never bypasses it.
            const std::array<float, 5> offsets{0.f, 0.85f, -0.85f, 1.57f, -1.57f};
            glm::vec3 bestPosition = position_;
            glm::vec3 bestDirection(0.f);
            float bestScore = -1.0e30f;
            for (const float angle : offsets) {
                const float c = std::cos(angle);
                const float s = std::sin(angle);
                const glm::vec3 direction(desired.x * c - desired.z * s, 0.f,
                                          desired.x * s + desired.z * c);
                const glm::vec3 candidate = scene.move(position_, direction * step, 0.4f);
                const glm::vec3 displacement = candidate - position_;
                if (glm::dot(displacement, displacement) < 1.0e-6f) continue;
                // Favor actual progress toward the player; retaining a small
                // direct-path bias prevents left/right oscillation in corridors.
                const float progress = glm::dot(displacement, desired);
                const float score = progress - std::abs(angle) * 0.02f;
                if (score > bestScore) {
                    bestScore = score;
                    bestPosition = candidate;
                    bestDirection = glm::normalize(displacement);
                }
            }
            if (bestScore > 0.0f) {
                const float movedDistance = glm::length(bestPosition - position_);
                position_ = bestPosition;
                yaw_ = std::atan2(bestDirection.x, bestDirection.z);
                animPhase_ += movedDistance * 3.2f;
            } else {
                // A blocked enemy keeps its last stable facing direction rather
                // than visibly rotating into a wall every frame.
                animPhase_ = 0.0f;
            }
        }
    } else {
        // Return limbs to neutral idle pose when in melee range
        animPhase_ = 0.0f;

        if (currentCooldown_ <= 0.0f) {
            playerHealth -= attackDamage_;
            currentCooldown_ = attackCooldown_;
        }
    }
}

void Enemy::draw(OpenGLEngine& engine, const Camera& camera) const {
    if (!isAlive()) return;

    switch (type_) {
        case EnemyType::Grunt:
            engine.drawEnemyModel(
                "ENEMY_GRUNT",
                position_,
                yaw_,
                animPhase_,
                glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
                camera
            );
            break;
        case EnemyType::Runner:
            engine.drawEnemyModel(
                "ENEMY_RUNNER",
                position_,
                yaw_,
                animPhase_,
                glm::vec4(1.0f, 0.5f, 0.0f, 0.0f),
                camera
            );
            break;
        case EnemyType::Tank:
            engine.drawEnemyModel(
                "ENEMY_TANK",
                position_,
                yaw_,
                animPhase_,
                glm::vec4(0.8f, 0.0f, 0.8f, 0.0f),
                camera
            );
            break;
    }
}
