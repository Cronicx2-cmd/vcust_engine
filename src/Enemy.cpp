#include "Enemy.hpp"
#include "OpenGLEngine.hpp"
#include "Camera.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>

Enemy::Enemy(EnemyType type, const glm::vec3& startPos)
    : type_(type),
      position_(startPos),
      health_(0.0f),
      maxHealth_(1.0f),
      currentCooldown_(0.0f),
      yaw_(0.0f),
      animPhase_(0.0f),
      spawnPos_(startPos) {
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

void Enemy::update(const glm::vec3& playerPos,
                   float deltaTime,
                   float& playerHealth,
                   const Scene& scene,
                   const std::vector<Enemy>& allEnemies) {
    if (!isAlive()) return;

    if (currentCooldown_ > 0.0f) {
        currentCooldown_ -= deltaTime;
    }

    const float collisionRadius = 0.32f;
    const float turnSpeed = (type_ == EnemyType::Tank) ? 8.0f : 14.0f;
    const float stopDistance = std::max(attackRange_, (type_ == EnemyType::Tank) ? 1.8f : 1.4f);

    // Zasięg wykrycia gracza zależny od klasy
    const float detectRange = (type_ == EnemyType::Runner) ? 11.0f
                            : (type_ == EnemyType::Grunt)  ? 9.0f
                                                           : 7.5f;

    glm::vec3 toPlayer = playerPos - position_;
    toPlayer.y = 0.0f;
    const float distToPlayer = glm::length(toPlayer);

    // Sprawdzamy, czy wróg ma czystą linię wzroku (brak ścian między wrogiem a graczem)
    auto hasLineOfSight = [&]() -> bool {
        if (distToPlayer > detectRange) return false;
        const int steps = static_cast<int>(distToPlayer / 0.45f);
        if (steps <= 1) return true;
        const glm::vec3 dir = toPlayer / distToPlayer;
        for (int i = 1; i < steps; ++i) {
            if (scene.blocked(position_ + dir * (i * 0.45f), 0.15f, 1.8f)) {
                return false;
            }
        }
        return true;
    };

    // Przejście z patrolu w pościg (gdy zobaczy gracza lub usłyszy go z bliska < 3.5m)
    if (!alerted_) {
        if (hasLineOfSight() || distToPlayer < 3.5f) {
            alerted_ = true;
        }
    } else if (distToPlayer > detectRange * 1.6f) {
        // Wraca do patrolu, jeśli gracz ucieknie bardzo daleko
        alerted_ = false;
    }

    // Wybór celu: albo gracz (pościg), albo punkt patrolowy wokół spawnPos_
    glm::vec3 targetPos = playerPos;
    float moveSpeed = speed_;
    float activeStopDist = stopDistance;

    if (!alerted_) {
        patrolTimer_ += deltaTime * 0.8f;
        // Patroluje w promieniu 2.5m od punktu startowego (ruch tam i z powrotem po osi X/Z)
        const float offset = std::sin(patrolTimer_) * 2.5f;
        const glm::vec3 patrolAxis = (type_ == EnemyType::Tank)
            ? glm::vec3(1.0f, 0.0f, 0.0f)
            : glm::vec3(0.0f, 0.0f, 1.0f);
        targetPos = spawnPos_ + patrolAxis * offset;
        moveSpeed = speed_ * 0.45f; // Wolniejszy krok patrolowy
        activeStopDist = 0.25f;
    }

    glm::vec3 toTarget = targetPos - position_;
    toTarget.y = 0.0f;
    const float dist = glm::length(toTarget);

    // 1. Płynny obrót w stronę aktualnego celu (gracza lub punktu patrolu)
    if (dist > 0.05f) {
        const float targetYaw = std::atan2(-toTarget.x, -toTarget.z);
        const float twoPi = 6.2831853f;
        float diff = targetYaw - yaw_;
        while (diff > 3.14159265f) diff -= twoPi;
        while (diff < -3.14159265f) diff += twoPi;
        yaw_ += diff * std::min(1.0f, deltaTime * turnSpeed);
    }

    // 2. Jeśli jest w pościgu i dotarł do gracza -> atakuje
    if (alerted_ && distToPlayer <= stopDistance) {
        animPhase_ = 0.0f;
        if (currentCooldown_ <= 0.0f) {
            playerHealth = std::max(0.0f, playerHealth - attackDamage_);
            currentCooldown_ = attackCooldown_;
        }
        return;
    }

    if (dist <= activeStopDist) {
        animPhase_ = 0.0f;
        return;
    }

    // 3. Identyczny, płynny ruch jak w Runnerze (najpierw 0 rad, potem lekkie omijanie przeszkód)
    glm::vec3 desired = toTarget / dist;

    for (const Enemy& other : allEnemies) {
        if (&other == this || !other.isAlive()) continue;
        glm::vec3 away = position_ - other.position_;
        away.y = 0.0f;
        const float d = glm::length(away);
        if (d > 0.001f && d < 0.75f) {
            desired = glm::normalize(desired + (away / d) * 0.4f);
        }
    }

    const float step = std::min(moveSpeed * deltaTime, dist - activeStopDist);
    if (step <= 0.0001f) {
        animPhase_ = 0.0f;
        return;
    }

    const std::array<float, 7> angles{0.0f, 0.35f, -0.35f, 0.75f, -0.75f, 1.25f, -1.25f};

    for (const float a : angles) {
        const float c = std::cos(a);
        const float s = std::sin(a);
        const glm::vec3 dir(desired.x * c - desired.z * s, 0.0f,
                            desired.x * s + desired.z * c);

        if (!scene.blocked(position_ + dir * step, collisionRadius, 1.8f)) {
            position_ += dir * step;
            const float animSpeed = (type_ == EnemyType::Tank) ? 2.2f : 3.2f;
            animPhase_ += step * animSpeed;
            return;
        }
    }

    const glm::vec3 fallback = scene.move(position_, desired * step, collisionRadius, 1.8f);
    const float moved = glm::length(fallback - position_);
    if (moved > 0.0001f) {
        position_ = fallback;
        const float animSpeed = (type_ == EnemyType::Tank) ? 2.2f : 3.2f;
        animPhase_ += moved * animSpeed;
    } else {
        animPhase_ = 0.0f;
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
