// src/main.cpp

#define GLFW_INCLUDE_NONE

#include "Minimap.hpp"
#include "InputManager.hpp"
#include "Camera.hpp"
#include "OpenGLEngine.hpp"
#include "player/PlayerController.h"
#include "GameLogic.hpp"
#include "Enemy.hpp"
#include "PhysicsScene.hpp"
#include "PropInteraction.hpp"
#include "DeveloperConsole.hpp"
#include "Model.hpp"
#include <algorithm>
#include <exception>
#include <filesystem>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>
#include <glad/glad.h>
#include <vector>

namespace {
std::vector<DynamicPropDesc> buildDynamicProps(const Scene& scene,
                                               const std::filesystem::path& contentRoot,
                                               OpenGLEngine& engine) {
    std::vector<DynamicPropDesc> descs;
    descs.reserve(scene.modelProps.size());
    for (const SceneModelProp& source : scene.modelProps) {
        DynamicPropDesc desc;
        desc.name = source.name;
        desc.spawnPosition = source.position;
        desc.yawRadians = glm::radians(source.yawDegrees);
        desc.scale = source.scale;
        desc.mass = source.mass;
        desc.interactable = source.interactable;

        std::filesystem::path modelPath = source.modelPath;
        if (!modelPath.is_absolute()) modelPath = contentRoot / modelPath;
        desc.modelPath = modelPath.lexically_normal().string();

        glm::vec3 aabbMin{0.f}, aabbMax{0.f};
        if (!Model::computeLocalAabb(desc.modelPath, aabbMin, aabbMax)) {
            std::cerr << "Prop AABB failed for '" << desc.name << "': " << desc.modelPath << '\n';
            continue;
        }
        desc.localAabbMin = aabbMin;
        desc.localAabbMax = aabbMax;

        // prop_model positions represent the mesh's ground-contact point.
        // OBJ vertices are kept in their authored local coordinates, so move
        // the spawn origin by the scaled local bottom offset to ensure the
        // lowest point of the mesh starts exactly at the requested floor Y.
        desc.spawnPosition.y -= aabbMin.y * desc.scale;

        if (!engine.ensurePropModel(desc.modelPath)) {
            // Do not create an invisible physics-only prop: it would still block
            // the player and participate in raycasts despite having no render mesh.
            std::cerr << "Skipping prop '" << desc.name
                      << "' because its render model could not be loaded: "
                      << desc.modelPath << '\n';
            continue;
        }
        descs.push_back(std::move(desc));
    }
    return descs;
}

void syncDynamicObstacles(Scene& scene,
                          const PhysicsScene& physics,
                          std::uint32_t ignorePropId) {
    scene.dynamicObstacles.clear();
    for (const DynamicPropState& prop : physics.dynamicProps()) {
        if (prop.id == ignorePropId || prop.held) continue;
        scene.dynamicObstacles.push_back(prop.worldAabb);
    }
}
}

int main(int argc, char** argv) {
    try {
        const auto exeDir = std::filesystem::absolute(argv[0]).parent_path();
        const auto contentRoot = exeDir / "content";
        OpenGLEngine engine("VcustEngine", 1280, 720, exeDir / "shaders");
        
        InputManager input(engine.window());
        input.setCursorCaptured(false);

        SceneManager scenes(exeDir);
        if (scenes.maps().empty()) throw std::runtime_error("Brak map w content/ i mods/");
        Minimap minimap;
        Scene scene;
        PhysicsScene physicsScene;
        PropInteraction propInteraction;
        PlayerController playerController;
        DeveloperConsole console;

        engine.loadMenu((exeDir / "content" / "ui" / "menu.txt").string());

        const auto enemyObjPath =
            exeDir / "content" / "models" / "enemy" / "enemies.obj";
        if (std::filesystem::exists(enemyObjPath)) {
            engine.setEnemyAssets(enemyObjPath.string());
        } else {
            std::cerr << "Enemy model file not found: "
                      << enemyObjPath.string() << '\n';
        }

        auto applyScene = [&](const std::string& id, bool resetPlayer) {
            propInteraction.reset();
            Scene s = scenes.load(id);
            const Image bg = loadImageRGBA(s.background);
            s.renderSize = {bg.w, bg.h};
            const Image map = minimap.bake(s);
            
            Image floorTex, wallTex;
            if (!s.floorTexture.empty() && std::filesystem::exists(s.floorTexture)) floorTex = loadImageRGBA(s.floorTexture);
            if (!s.wallTexture.empty()  && std::filesystem::exists(s.wallTexture))  wallTex = loadImageRGBA(s.wallTexture);
            
            engine.setSceneAssets(bg, map, floorTex, wallTex);
            
            const auto gunObjPath = exeDir / "content" / "models" / "gun" / "model.obj";
            const auto gunTexPath = exeDir / "content" / "models" / "gun" / "diffuse.jpg";
            
            if (std::filesystem::exists(gunObjPath) && std::filesystem::exists(gunTexPath)) {
                const Image gunTex = loadImageRGBA(gunTexPath);
                engine.setGunAssets(gunObjPath.string(), gunTex);
            }
            
            scene = std::move(s);
            engine.clearPropModels();
            const auto dynamicProps = buildDynamicProps(scene, contentRoot, engine);
            physicsScene.rebuild(scene, dynamicProps);
            syncDynamicObstacles(scene, physicsScene, 0);
            std::cout << "ReactPhysics3D: rebuilt " << physicsScene.staticColliderCount()
                      << " static colliders and " << physicsScene.dynamicPropCount()
                      << " dynamic props for map '" << scene.id << "'\n";
            if (resetPlayer) playerController.reset(scene.playerStart);
        };
        
        applyScene(argc > 1 ? argv[1] : scenes.maps().begin()->first, true);

        float displayedFps = 0.0f;
        console.registerCommand("help", "List available commands.", [&](const auto&) {
            for (const auto& command : console.commands()) console.print(command.name + " - " + command.description);
        });
        console.registerCommand("maps", "List available maps.", [&](const auto&) {
            for (const auto& [name, path] : scenes.maps()) { (void)path; console.print(name); }
        });
        console.registerCommand("map", "Load a map: map <name>.", [&](const auto& args) {
            if (args.size() != 1) { console.print("Usage: map <name>"); return; }
            if (!scenes.maps().contains(args[0])) { console.print("Map not found: " + args[0]); return; }
            console.print("Loading map: " + args[0] + "...");
            applyScene(args[0], true);
            console.print("Map loaded successfully.");
        });
        console.registerCommand("clear", "Clear console output.", [&](const auto&) { console.clearOutput(); });
        console.registerCommand("status", "Show current map and engine state.", [&](const auto&) {
            console.print("Map: " + scene.id + " | Physics colliders: " + std::to_string(physicsScene.staticColliderCount())
                          + " | Props: " + std::to_string(physicsScene.dynamicPropCount()));
            console.print(std::string("Motion blur: ") + (engine.motionBlurConfig().enabled ? "on" : "off"));
            console.print(std::string("Carry state: ") + (propInteraction.isHolding() ? "holding" : "none"));
        });
        console.registerCommand("fps", "Show current frames per second.", [&](const auto&) {
            console.print("FPS: " + std::to_string(static_cast<int>(displayedFps + 0.5f)));
        });
        console.registerCommand("version", "Show engine version.", [&](const auto&) { console.print("VCUST Engine 0.3.0"); });
        console.registerCommand("quit", "Exit the game cleanly.", [&](const auto&) { glfwSetWindowShouldClose(engine.window(), GLFW_TRUE); });

        double prev = glfwGetTime(), reloadAt = 0.0;

        Camera camera;
        camera.fovY = glm::radians(70.f);
        camera.nearZ = 0.05f;

        bool inMenu = true; 
        // Native intro precedes the menu.  It can always be skipped with Enter,
        // Escape, or a mouse click and never blocks initialization.
        bool inIntro = true;
        const double introStartedAt = glfwGetTime();
        bool mouseWasPressed = false;
        bool restoreMouseCapture = false;
        GameLogic gameLogic(engine.health);

        std::vector<Enemy> enemies;
        enemies.emplace_back(EnemyType::Grunt, glm::vec3(5.0f, 0.5f, 5.0f));
        enemies.emplace_back(EnemyType::Runner, glm::vec3(-5.0f, 0.5f, -5.0f));
        enemies.emplace_back(EnemyType::Tank, glm::vec3(8.0f, 0.5f, -8.0f));

        while (!engine.shouldClose()) {
            const double now = glfwGetTime();
            const float dt = std::min(float(now - prev), 0.05f);
            prev = now;
            if (dt > 0.0001f) displayedFps = 1.0f / dt;

            glfwPollEvents();

            if (inIntro) {
                const bool skip = glfwGetKey(engine.window(), GLFW_KEY_ENTER) == GLFW_PRESS ||
                                  glfwGetKey(engine.window(), GLFW_KEY_ESCAPE) == GLFW_PRESS ||
                                  glfwGetMouseButton(engine.window(), GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
                if (skip || now - introStartedAt >= 4.5) inIntro = false;
            } else {
                const bool toggleConsole = input.keyPressed(GLFW_KEY_GRAVE_ACCENT) || input.keyPressed(GLFW_KEY_F1);
                if (toggleConsole) {
                    const bool opening = !console.visible();
                    if (opening) { restoreMouseCapture = input.captured(); input.setCursorCaptured(false); }
                    console.toggle();
                    input.consumeText();
                    if (!console.visible()) input.setCursorCaptured(restoreMouseCapture);
                }
                if (console.visible()) {
                    console.update(input);
                } else if (inMenu) {
                bool mouseIsPressed = (glfwGetMouseButton(engine.window(), GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);
                if (mouseIsPressed && !mouseWasPressed) {
                    double mx, my;
                    glfwGetCursorPos(engine.window(), &mx, &my);
                    int w, h;
                    glfwGetWindowSize(engine.window(), &w, &h);
                    
                    if (w > 0 && h > 0) {
                        float ndcX = (2.0f * float(mx)) / float(w) - 1.0f;
                        float ndcY = 1.0f - (2.0f * float(my)) / float(h);
                        const float aspect = float(w) / float(h);
                        const float xScale = (16.0f / 9.0f) / aspect;

                        for (const auto& btn : engine.getMenuButtons()) {
                            const float cx = btn.center.x * xScale;
                            const float hx = btn.halfSize.x * xScale;
                            if (ndcX >= (cx - hx) && ndcX <= (cx + hx) &&
                                ndcY >= (btn.center.y - btn.halfSize.y) && ndcY <= (btn.center.y + btn.halfSize.y)) {
                                
                                if (btn.action == "new_game") {
                                    inMenu = false;
                                    input.setCursorCaptured(true);
                                } else if (btn.action == "quit") {
                                    glfwSetWindowShouldClose(engine.window(), GLFW_TRUE);
                                }
                            }
                        }
                    }
                }
                mouseWasPressed = mouseIsPressed;
                } else {
                gameLogic.OnGameUpdate(dt);
                if (input.keyPressed(GLFW_KEY_ESCAPE)) glfwSetWindowShouldClose(engine.window(), GLFW_TRUE);
                if (input.keyPressed(GLFW_KEY_TAB)) input.setCursorCaptured(!input.captured());
                if (input.keyPressed(GLFW_KEY_F7)) {
                    auto blur = engine.motionBlurConfig();
                    blur.enabled = !blur.enabled;
                    engine.setMotionBlurConfig(blur);
                }
                if (input.keyPressed(GLFW_KEY_F8)) {
                    auto blur = engine.motionBlurConfig();
                    blur.intensity = std::min(2.0f, blur.intensity + 0.15f);
                    engine.setMotionBlurConfig(blur);
                }
                if (input.keyPressed(GLFW_KEY_F9)) {
                    auto blur = engine.motionBlurConfig();
                    blur.intensity = std::max(0.0f, blur.intensity - 0.15f);
                    engine.setMotionBlurConfig(blur);
                }

                if (now >= reloadAt) {
                    reloadAt = now + 0.5;
                    if (scenes.changed()) {
                        try { applyScene(scene.id, false); }
                        catch (const std::exception& e) { std::cerr << "Hot-reload: " << e.what() << '\n'; }
                    }
                }

                syncDynamicObstacles(scene, physicsScene, propInteraction.heldPropId());
                playerController.update(input, scene, dt);
                playerController.applyCamera(camera);

                // Interaction writes hold velocities before the physics step consumes them.
                propInteraction.update(input, camera, physicsScene, dt, input.captured());
                physicsScene.step(dt);
                syncDynamicObstacles(scene, physicsScene, propInteraction.heldPropId());

                for (auto& enemy : enemies) {
                    enemy.update(playerController.position(), dt, engine.health, scene);
                }

                }
            }

            // ── RYSOWANIE ──
            int w, h;
            glfwGetFramebufferSize(engine.window(), &w, &h);
            glViewport(0, 0, w, h);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f); 
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            if (inIntro) {
                engine.drawIntro(float(now - introStartedAt));
            } else if (inMenu) {
                engine.drawMenu(); 
            } else {
                const bool isShooting = input.captured()
                    && !propInteraction.isHolding()
                    && input.mouseDown(GLFW_MOUSE_BUTTON_LEFT);
                
                engine.drawFrame(scene,
                                 playerController.position(),
                                 playerController.yaw(),
                                 minimap,
                                 camera,
                                 isShooting,
                                 enemies,
                                 physicsScene.dynamicProps(),
                                 propInteraction.weaponHolster(),
                                 propInteraction.hintText());
            }
            if (!inIntro) engine.drawDeveloperConsole(console);

            glfwSwapBuffers(engine.window());
            input.endFrame();
        }
    } catch (const std::exception& e) {
        std::cerr << "Błąd krytyczny: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
