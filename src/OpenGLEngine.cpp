#define MINIAUDIO_IMPLEMENTATION
#include "external/miniaudio.h"

#include "OpenGLEngine.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include "Enemy.hpp"
#include "DeveloperConsole.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <random>
#include <utility>
#include <vector>

static float floorLuminance(const glm::vec3& color)
{
    return glm::dot(
        color,
        glm::vec3(0.299f, 0.587f, 0.114f)
    );
}

static glm::vec3 sampleImageLinear(
    const Image& image,
    float u,
    float v)
{
    if (image.w <= 0 || image.h <= 0 ||
        image.rgba.size() <
            static_cast<std::size_t>(image.w) *
            static_cast<std::size_t>(image.h) * 4)
    {
        return glm::vec3(0.45f);
    }

    const float fx = u * image.w - 0.5f;
    const float fy = v * image.h - 0.5f;

    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));

    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);

    auto wrap = [](int index, int size) {
        index %= size;
        return index < 0 ? index + size : index;
    };

    auto texel = [&](int x, int y) -> glm::vec3 {
        x = wrap(x, image.w);
        y = wrap(y, image.h);

        const std::size_t index =
            (static_cast<std::size_t>(y) * image.w + x) * 4;

        constexpr float inv255 = 1.0f / 255.0f;

        return glm::vec3(
            image.rgba[index]     * inv255,
            image.rgba[index + 1] * inv255,
            image.rgba[index + 2] * inv255
        );
    };

    const glm::vec3 c00 = texel(x0,     y0);
    const glm::vec3 c10 = texel(x0 + 1, y0);
    const glm::vec3 c01 = texel(x0,     y0 + 1);
    const glm::vec3 c11 = texel(x0 + 1, y0 + 1);

    const glm::vec3 bottom = glm::mix(c00, c10, tx);
    const glm::vec3 top    = glm::mix(c01, c11, tx);

    return glm::mix(bottom, top, ty);
}

static float sampleLocalFloorLight(
    const Image& image,
    float averageLuminance,
    const glm::vec3& playerPos,
    bool brushFloor)
{
    if (image.w <= 0 || image.h <= 0 || image.rgba.empty()) {
        return 1.0f;
    }

    constexpr float radius = 0.45f;
    float totalLuminance = 0.0f;
    int sampleCount = 0;

    const float reference = std::max(averageLuminance, 0.05f);

    for (int ix = -1; ix <= 1; ++ix) {
        for (int iz = -1; iz <= 1; ++iz) {
            const float x = playerPos.x + ix * radius;
            const float z = playerPos.z + iz * radius;

            const float u = (brushFloor ? z : x) * 0.25f;
            const float v = (brushFloor ? x : z) * 0.25f;

            const glm::vec3 color =
                sampleImageLinear(image, u, v);

            float luminance = floorLuminance(color);

            if (glm::length(color) < 0.05f) {
                luminance = 0.4f;
            }

            totalLuminance += luminance;
            ++sampleCount;
        }
    }

    if (sampleCount == 0) {
        return 1.0f;
    }

    const float localLuminance =
        totalLuminance / static_cast<float>(sampleCount);

    return std::clamp(
        localLuminance / reference,
        0.45f,
        1.35f
    );
}

static GLuint makeShader(std::string_view vertexSource, std::string_view fragmentSource) {
    struct ShaderGuard {
        GLuint id = 0;
        ~ShaderGuard() {
            if (id != 0) {
                glDeleteShader(id);
            }
        }
    };

    auto compile = [](GLenum type, std::string_view source) -> GLuint {
        const GLuint shader = glCreateShader(type);
        if (shader == 0) {
            throw std::runtime_error("OpenGL could not create a shader.");
        }

        const char* sourcePtr = source.data();
        const auto length = static_cast<GLint>(source.size());
        glShaderSource(shader, 1, &sourcePtr, &length);
        glCompileShader(shader);

        GLint compiled = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (compiled == GL_FALSE) {
            GLint logLength = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLength);

            std::string log(static_cast<std::size_t>(std::max(logLength, 1)), '\0');
            glGetShaderInfoLog(shader, logLength, nullptr, log.data());
            glDeleteShader(shader);

            const char* stage = (type == GL_VERTEX_SHADER) ? "Vertex"
                              : (type == GL_FRAGMENT_SHADER) ? "Fragment"
                              : "Unknown";
            throw std::runtime_error(std::string(stage) + " shader compile error: " + log);
        }

        return shader;
    };

    const ShaderGuard vertexShader{compile(GL_VERTEX_SHADER, vertexSource)};
    const ShaderGuard fragmentShader{compile(GL_FRAGMENT_SHADER, fragmentSource)};

    const GLuint program = glCreateProgram();
    if (program == 0) {
        throw std::runtime_error("OpenGL could not create a shader program.");
    }

    glAttachShader(program, vertexShader.id);
    glAttachShader(program, fragmentShader.id);
    glLinkProgram(program);

    glDetachShader(program, vertexShader.id);
    glDetachShader(program, fragmentShader.id);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
        GLint logLength = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLength);

        std::string log(static_cast<std::size_t>(std::max(logLength, 1)), '\0');
        glGetProgramInfoLog(program, logLength, nullptr, log.data());
        glDeleteProgram(program);

        throw std::runtime_error("Shader link error: " + log);
    }

    return program;
}



static void makeCubeVAO(GLuint& vao, GLuint& vbo) {
    struct V { glm::vec3 pos, nrm; glm::vec2 uv; };
    constexpr float h = 0.5f;
    constexpr std::array<V, 36> verts = {{
        // +X
        {{ h,-h,-h}, { 1,0,0}, {0,0}}, {{ h,-h, h}, { 1,0,0}, {1,0}}, {{ h, h, h}, { 1,0,0}, {1,1}},
        {{ h,-h,-h}, { 1,0,0}, {0,0}}, {{ h, h, h}, { 1,0,0}, {1,1}}, {{ h, h,-h}, { 1,0,0}, {0,1}},
        // -X
        {{-h,-h, h}, {-1,0,0}, {0,0}}, {{-h,-h,-h}, {-1,0,0}, {1,0}}, {{-h, h,-h}, {-1,0,0}, {1,1}},
        {{-h,-h, h}, {-1,0,0}, {0,0}}, {{-h, h,-h}, {-1,0,0}, {1,1}}, {{-h, h, h}, {-1,0,0}, {0,1}},
        // +Y
        {{-h, h, h}, {0, 1,0}, {0,0}}, {{ h, h, h}, {0, 1,0}, {1,0}}, {{ h, h,-h}, {0, 1,0}, {1,1}},
        {{-h, h, h}, {0, 1,0}, {0,0}}, {{ h, h,-h}, {0, 1,0}, {1,1}}, {{-h, h,-h}, {0, 1,0}, {0,1}},
        // -Y
        {{-h,-h,-h}, {0,-1,0}, {0,0}}, {{ h,-h,-h}, {0,-1,0}, {1,0}}, {{ h,-h, h}, {0,-1,0}, {1,1}},
        {{-h,-h,-h}, {0,-1,0}, {0,0}}, {{ h,-h, h}, {0,-1,0}, {1,1}}, {{-h,-h, h}, {0,-1,0}, {0,1}},
        // +Z
        {{-h,-h, h}, {0,0, 1}, {0,0}}, {{ h,-h, h}, {0,0, 1}, {1,0}}, {{ h, h, h}, {0,0, 1}, {1,1}},
        {{-h,-h, h}, {0,0, 1}, {0,0}}, {{ h, h, h}, {0,0, 1}, {1,1}}, {{-h, h, h}, {0,0, 1}, {0,1}},
        // -Z
        {{ h,-h,-h}, {0,0,-1}, {0,0}}, {{-h,-h,-h}, {0,0,-1}, {1,0}}, {{-h, h,-h}, {0,0,-1}, {1,1}},
        {{ h,-h,-h}, {0,0,-1}, {0,0}}, {{-h, h,-h}, {0,0,-1}, {1,1}}, {{ h, h,-h}, {0,0,-1}, {0,1}},
    }};

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(V), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)offsetof(V, pos));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)offsetof(V, nrm));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)offsetof(V, uv));
    glBindVertexArray(0);
}

static void makeQuadVAO(GLuint& vao, GLuint& vbo) {
    static constexpr float verts[] = {
        -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f
    };
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2*sizeof(float), (void*)0);
    glBindVertexArray(0);
}

static GLuint makeTexture(const Image& image, bool pixelated = false) {
    if (image.w <= 0 || image.h <= 0) {
        return 0;
    }

    const auto expectedBytes =
        static_cast<std::size_t>(image.w) * static_cast<std::size_t>(image.h) * 4;
    if (image.rgba.size() < expectedBytes) {
        return 0;
    }

    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (texture == 0) {
        return 0;
    }

    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_SRGB8_ALPHA8,
        image.w,
        image.h,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        image.rgba.data()
    );
    glGenerateMipmap(GL_TEXTURE_2D);

    const GLint minFilter = pixelated ? GL_NEAREST_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_LINEAR;
    const GLint magFilter = pixelated ? GL_NEAREST : GL_LINEAR;

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

#ifdef GL_TEXTURE_MAX_ANISOTPY_EXT
    if (!pixelated) {
        GLfloat maxAniso = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(maxAniso, 8.0f));
    }
#endif

    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}


// ── Shadery ──
static const char* SKYBOX_VS = R"(
#version 330 core
layout(location=0) in vec2 aPos;
uniform mat4 uInvViewProj;
out vec4 vWorldPos;
void main() {
    vWorldPos = uInvViewProj * vec4(aPos, 1.0, 1.0);
    gl_Position = vec4(aPos, 1.0, 1.0);
}
)";

static const char* SKYBOX_FS = R"(
#version 330 core
in vec4 vWorldPos;
out vec4 FragColor;
uniform vec3 uCamPos;
uniform sampler2D uBg;

const float PI = 3.14159265359;
const float INV_TWO_PI = 0.15915494309;
const float INV_PI = 0.31830988618;

void main() {
    vec3 dir = normalize(vWorldPos.xyz / vWorldPos.w - uCamPos);
    float yaw   = atan(dir.x, dir.z);
    float pitch = asin(clamp(dir.y, -1.0, 1.0));
    vec2 uv = vec2(yaw * INV_TWO_PI + 0.5, 0.5 - pitch * INV_PI);
    FragColor = vec4(textureLod(uBg, uv, 0.0).rgb, 1.0);
}
)";


static const char* SCENE_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNrm;
layout(location=2) in vec2 aUV;
layout(location=3) in vec3 aVertexColor;

uniform mat4 uVP;
uniform mat4 uView;
uniform mat4 uModel;
uniform vec3 uOffset;
uniform vec3 uScale;
uniform vec4 uColor;
uniform float uUseVertexMaterial;
uniform float uUseSolidColor;
uniform float uUseModelMatrix;
uniform float uModelYaw;
uniform float uAnimPhase;

out vec3 vColor;
out vec3 vWorldPos;
out vec3 vNormal;
out vec3 vViewNormal;
out vec2 vUV;
flat out float vMaterial;

vec3 rotateY(vec3 v, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

vec3 rotateX(vec3 v, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return vec3(v.x, c * v.y - s * v.z, s * v.y + c * v.z);
}

void main() {
    vec3 localPos = aPos;
    vec3 localNrm = aNrm;
    vec3 world;
    vec3 worldNrm;

    if (uUseModelMatrix > 0.5) {
        world = (uModel * vec4(localPos, 1.0)).xyz;
        worldNrm = mat3(uModel) * localNrm;
    } else {
        // Procedural enemy walk animation (uUseSolidColor >= 1.5)
        if (uUseSolidColor >= 1.5 && abs(uAnimPhase) > 0.0001) {
            float swing = sin(uAnimPhase);
            float side = (localPos.x < 0.0) ? 1.0 : -1.0;

            // Head vertical bob on each step
            if (localPos.y > 1.35) {
                localPos.y -= abs(swing) * 0.055;
            }
            // Arms swing around shoulder pivot (y = 1.25), strictly above hips
            else if (abs(localPos.x) > 0.36 && localPos.y >= 0.72 && localPos.y <= 1.35) {
                vec3 pivot = vec3(0.0, 1.25, 0.0);
                float armAngle = -side * swing * 0.45;
                localPos = pivot + rotateX(localPos - pivot, armAngle);
                localNrm = rotateX(localNrm, armAngle);
            }
            // Legs swing around hip pivot (y = 0.65)
            else if (localPos.y < 0.65) {
                vec3 pivot = vec3(0.0, 0.65, 0.0);
                float legAngle = side * swing * 0.55;
                localPos = pivot + rotateX(localPos - pivot, legAngle);
                localNrm = rotateX(localNrm, legAngle);
            }
        }

        // Apply facing yaw rotation for models
        if (uUseSolidColor >= 1.5) {
            localPos = rotateY(localPos, uModelYaw);
            localNrm = rotateY(localNrm, uModelYaw);
        }

        world = uOffset + localPos * uScale;
        worldNrm = localNrm / max(abs(uScale), vec3(0.0001));
    }

    vWorldPos = world;
    vNormal = normalize(worldNrm);
    vViewNormal = normalize(mat3(uView) * vNormal);

    vMaterial = uUseVertexMaterial > 0.5 ? aVertexColor.x : (uColor.a > 0.5 ? 1.0 : 0.0);
    vColor = (uUseSolidColor > 1.5) ? aVertexColor : uColor.rgb;
    
    if (uUseVertexMaterial > 0.5) {
        vUV = aUV;
    } else if (abs(vNormal.y) > 0.5) {
        vUV = world.xz * 0.25;
    } else if (abs(vNormal.x) > 0.5) {
        vUV = world.zy * 0.25;
    } else {
        vUV = world.xy * 0.25;
    }
    
    gl_Position = uVP * vec4(world, 1.0);
}
)"; 

static const char* SCENE_FS = R"(
#version 330 core

in vec3 vColor;
in vec3 vWorldPos;
in vec3 vNormal;
in vec3 vViewNormal;
in vec2 vUV;
flat in float vMaterial;

layout(location = 0) out vec4 FragColor;
layout(location = 1) out vec4 NormalColor;

uniform sampler2D uFloorTex;
uniform sampler2D uWallTex;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uUseSolidColor;

void main() {
    vec3 viewN = normalize(vViewNormal);

    // Mode 1.0: Unlit flat solid color
    if (uUseSolidColor > 0.5 && uUseSolidColor < 1.5) {
        FragColor = vec4(vColor, 1.0);
        NormalColor = vec4(viewN, 1.0);
        return;
    }

    bool isModelColor = (uUseSolidColor >= 1.5);
    bool isFloor = (!isModelColor && vMaterial > 0.5 && vMaterial < 1.5);

    vec3 baseColor;
    if (isModelColor) {
        // Convert .mtl sRGB diffuse color to linear space to match textures
        baseColor = pow(max(vColor, vec3(0.0)), vec3(2.2));
    } else if (isFloor) {
        baseColor = texture(uFloorTex, vUV).rgb;
    } else {
        baseColor = texture(uWallTex, vUV).rgb;
        if (vMaterial > 1.5 && vMaterial < 2.5) {
            baseColor *= vec3(0.82, 0.88, 0.98);
        } else if (vMaterial >= 2.5) {
            baseColor = mix(baseColor, vec3(0.82, 0.88, 0.96), 0.18);
        }
    }

    vec3 N = normalize(vNormal);
    float NdotL = max(dot(N, uSunDir), 0.0);

    vec3 ambient = baseColor * vec3(0.18, 0.19, 0.22);
    vec3 sunlight = baseColor * uSunColor * NdotL * 0.55;
    float bounce = max(N.y, 0.0) * 0.05;

    vec3 finalColor = ambient + sunlight + baseColor * bounce;

    if (!isFloor && !isModelColor) {
        float wallShade = mix(0.65, 1.0, smoothstep(-1.0, 2.0, vWorldPos.y));
        finalColor *= wallShade;
    }

    finalColor = finalColor / (finalColor + vec3(0.75));
    finalColor = pow(max(finalColor, vec3(0.0)), vec3(1.0 / 2.2));

    FragColor = vec4(finalColor, 1.0);
    NormalColor = vec4(viewN, 1.0);
}
)";


static const char* SSAO_VS = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
out vec2 vUV;
void main() { vUV = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }
)";

static const char* SSAO_FS = R"(
#version 330 core
in vec2 vUV;
out float FragColor;
uniform sampler2D uDepth;
uniform sampler2D uNormal;
uniform mat4 uProjection;
uniform mat4 uInvProjection;
uniform vec3 uSamples[16];
uniform float uRadius;
uniform float uBias;

vec3 reconstructViewPosition(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 view = uInvProjection * clip;
    return view.xyz / view.w;
}

float reconstructViewZ(float depth) {
    float ndcZ = depth * 2.0 - 1.0;
    float z = uInvProjection[2][2] * ndcZ + uInvProjection[3][2];
    float w = uInvProjection[2][3] * ndcZ + uInvProjection[3][3];
    return z / w;
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    float depth = texture(uDepth, vUV).r;
    if (depth >= 0.999999) { FragColor = 0.0; return; }

    vec3 fragPos = reconstructViewPosition(vUV, depth);
    vec3 normal = normalize(texture(uNormal, vUV).xyz);

    vec2 seed = floor(gl_FragCoord.xy);
    vec3 randomVec = normalize(vec3(hash12(seed), hash12(seed + vec2(17.0, 31.0)), 0.0) * 2.0 - 1.0);

    vec3 tangent = randomVec - normal * dot(randomVec, normal);
    if (dot(tangent, tangent) < 0.0001) {
        tangent = cross(normal, vec3(0.0, 1.0, 0.0));
        if (dot(tangent, tangent) < 0.0001) tangent = cross(normal, vec3(1.0, 0.0, 0.0));
    }
    tangent = normalize(tangent);
    vec3 bitangent = normalize(cross(normal, tangent));
    mat3 tbn = mat3(tangent, bitangent, normal);

    float occlusion = 0.0;
    for (int i = 0; i < 16; ++i) {
        vec3 samplePos = fragPos + tbn * uSamples[i] * uRadius;
        vec4 projected = uProjection * vec4(samplePos, 1.0);
        projected.xyz /= projected.w;
        vec2 sampleUV = projected.xy * 0.5 + 0.5;
        if (sampleUV.x < 0.0 || sampleUV.x > 1.0 || sampleUV.y < 0.0 || sampleUV.y > 1.0) continue;

        float sampleDepth = texture(uDepth, sampleUV).r;
        if (sampleDepth >= 0.999999) continue;

        float sampleViewZ = reconstructViewZ(sampleDepth);
        float rangeCheck = smoothstep(0.0, 1.0, uRadius / max(abs(fragPos.z - sampleViewZ), 0.0001));
        if (sampleViewZ >= samplePos.z + uBias) occlusion += rangeCheck;
    }

    FragColor = clamp(occlusion / 16.0, 0.0, 1.0);
}
)";


static const char* COMPOSITE_FS = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uSceneColor;
uniform sampler2D uAO;
uniform sampler2D uDepth;
uniform vec2 uTexelSize;
uniform float uStrength;
uniform float uMotionBlurEnabled;
uniform float uMotionBlurIntensity;
uniform mat4 uCurrentInvViewProjection;
uniform mat4 uPreviousViewProjection;
void main() {
    float ao=0.0;
    for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x)
        ao += texture(uAO,vUV+vec2(float(x),float(y))*uTexelSize).r;
    ao /= 9.0;
    vec4 color=texture(uSceneColor,vUV);
    color.rgb *= 1.0-clamp(ao*uStrength,0.0,0.85);
    // Camera-only velocity: reconstruct this pixel's world position and
    // compare its current/previous projection. Dynamic objects are not
    // rendered into the velocity source and are intentionally excluded.
    if (uMotionBlurEnabled > 0.5) {
        float depth = texture(uDepth, vUV).r;
        if (depth < 0.99999) {
            vec4 world = uCurrentInvViewProjection * vec4(vUV * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
            world /= max(world.w, 0.00001);
            vec4 previous = uPreviousViewProjection * world;
            vec2 previousUV = previous.xy / max(previous.w, 0.00001) * 0.5 + 0.5;
            vec2 velocity = clamp((vUV - previousUV) * uMotionBlurIntensity, vec2(-0.035), vec2(0.035));
            vec3 accumulated = color.rgb;
            for (int i = 1; i <= 4; ++i) {
                float t = float(i) / 4.0;
                accumulated += texture(uSceneColor, clamp(vUV - velocity * t, 0.001, 0.999)).rgb;
                accumulated += texture(uSceneColor, clamp(vUV + velocity * t, 0.001, 0.999)).rgb;
            }
            color.rgb = accumulated / 9.0;
        }
    }
    FragColor=color;
}
)";

static const char* UI_VS = R"(
#version 330 core
layout(location=0) in vec2 aPos;
out vec2 vUV;
uniform vec2 uCenter;
uniform vec2 uHalfSize;
uniform float uMode;
uniform float uArrowCos;
uniform float uArrowSin;
const vec2 QUAD[6]  = vec2[](vec2(-1,-1), vec2(1,-1), vec2(1,1), vec2(-1,-1), vec2(1,1), vec2(-1,1));
const vec2 ARROW[3] = vec2[](vec2(0.0,-0.14), vec2(-0.09,0.10), vec2(0.09,0.10));
void main() {
    vec2 c;
    if (uMode < 0.5) {
        c = QUAD[gl_VertexID]; // Minimap
    } else if (uMode < 1.5) {
        vec2 a = ARROW[gl_VertexID]; // arrow
        c = vec2(uArrowCos * a.x + uArrowSin * a.y, -uArrowSin * a.x + uArrowCos * a.y);
    } else {
        c = QUAD[gl_VertexID]; // crosshair
    }
    vUV = c * 0.5;
    
    if (uMode > 1.5) {
        // Aspect-correct using the minimap's square uHalfSize ratio!
        float aspect = (uHalfSize.y > 0.0001) ? (uHalfSize.x / uHalfSize.y) : 1.0;
        gl_Position = vec4(c.x * 0.06 * aspect, c.y * 0.06, 0.0, 1.0);
    } else {
        gl_Position = vec4(uCenter.x + c.x * uHalfSize.x, uCenter.y - c.y * uHalfSize.y, 0.0, 1.0);
    }
}
)";


static const char* UI_FS = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;

uniform sampler2D uMap;
uniform float uMode;
uniform vec2 uPlayerXZ;
uniform float uMapCos;
uniform float uMapSin;
uniform float uWorldRadius;
uniform vec2 uMapOrigin;
uniform float uMapWorldSize;

void main() {
    // CROSSHAIR
    if (uMode > 1.5) {
        vec2 p = abs(vUV);

        bool verticalArm =
            p.x < 0.035 &&
            p.y > 0.10 &&
            p.y < 0.65;

        bool horizontalArm =
            p.y < 0.035 &&
            p.x > 0.10 &&
            p.x < 0.65;

        if (verticalArm || horizontalArm) {
            FragColor = vec4(0.38, 0.80, 1.0, 1.0);
        } else {
            discard;
        }
        return;
    }

    float dist = length(vUV);
    if (dist > 0.505) discard;

    // Player arrow in minimap
    if (uMode > 0.5) {
        FragColor = vec4(0.30, 0.76, 1.0, 1.0);
        return;
    }

    // Map texture
    vec2 l = vUV * 2.0 * uWorldRadius;
    vec2 w = uPlayerXZ + vec2(
        uMapCos * l.x + uMapSin * l.y,
        -uMapSin * l.x + uMapCos * l.y
    );

    vec2 t = (w - uMapOrigin) / uMapWorldSize;
    vec4 tex = texture(uMap, clamp(t, 0.0, 1.0));

    float inside =
        (all(greaterThanEqual(t, vec2(0.0))) &&
         all(lessThanEqual(t, vec2(1.0))))
        ? tex.a : 0.0;

    vec3 col = mix(vec3(0.04, 0.05, 0.07), tex.rgb, inside);
    col = mix(col, vec3(0.9), smoothstep(0.455, 0.47, dist));

    float edgeAlpha = 1.0 - smoothstep(0.492, 0.502, dist);
    FragColor = vec4(col, 0.85 * edgeAlpha);
}
)";

static const char* INTRO_FS = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform float uTime;
void main() {
    vec2 p = vUV * 2.0 - 1.0;
    float vignette = 1.0 - smoothstep(0.25, 1.35, dot(p, p));
    float pulse = 0.55 + 0.45 * sin(uTime * 3.0);
    vec3 colour = mix(vec3(0.015, 0.01, 0.04), vec3(0.21, 0.02, 0.36), vignette);
    float band = smoothstep(0.035, 0.0, abs(p.y + 0.10 * sin(p.x * 8.0 + uTime * 2.0)));
    colour += vec3(0.10, 0.55, 0.90) * band * pulse;
    // A native graphic mark: two lens-like circles and a warm center.
    float l = smoothstep(0.24, 0.21, length(p - vec2(-0.16, 0.05)));
    float r = smoothstep(0.24, 0.21, length(p - vec2( 0.16, 0.05)));
    colour += vec3(0.20, 0.85, 0.92) * (l + r) * 0.8;
    float fadeIn = smoothstep(0.0, 0.55, uTime);
    float fadeOut = 1.0 - smoothstep(3.75, 4.5, uTime);
    FragColor = vec4(colour * fadeIn * fadeOut, 1.0);
}
)";


static const char* GUN_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNrm;
layout(location=2) in vec2 aUV;

uniform mat4 uProj;
uniform mat4 uView;
uniform vec3 uGunOffset;
uniform mat4 uGunRot;

out vec3 vNormal;
out vec2 vUV;
out vec3 vViewPos; // NOWE

void main() {
    vec4 localPos = uGunRot * vec4(aPos * 0.001, 1.0);
    vec4 viewPos = localPos + vec4(uGunOffset, 0.0);

    gl_Position = uProj * viewPos;
    vViewPos = viewPos.xyz; // Przekazujemy pozycję do fragmentów

    vNormal = normalize(mat3(uView) * mat3(uGunRot) * aNrm);
    vUV = aUV;
}
)";

static const char* GUN_FS = R"(
#version 330 core

in vec3 vNormal;
in vec2 vUV;
in vec3 vViewPos;

out vec4 FragColor;

uniform sampler2D uTex;
uniform float uFlash;
uniform vec3 uAmbientColor;
uniform float uMuzzleLight;
uniform vec3 uSunColor;
uniform vec3 uSunDirView;

void main() {
    vec3 texColor = texture(uTex, vUV).rgb;

    vec3 N = normalize(vNormal);
    vec3 L = normalize(uSunDirView);
    vec3 V = normalize(-vViewPos);

    // Ambient
    vec3 ambient = max(
        uAmbientColor,
        vec3(0.12)
    ) * 0.75;

    // Sunlight
    float NdotL = max(dot(N, L), 0.0);

    vec3 diffuse = uSunColor *
        NdotL * 0.75;

    // Specular
    vec3 H = normalize(L + V);

    float specular = pow(
        max(dot(N, H), 0.0),
        48.0
    ) * NdotL;

    vec3 specularColor =
        vec3(0.22, 0.25, 0.30) * specular;

    // Fill lighting
    vec3 fillDir = normalize(
        vec3(-0.4, -0.8, -0.5)
    );

    float fill = max(dot(N, fillDir), 0.0);

    vec3 fillLight =
        vec3(0.20, 0.23, 0.28) * fill;

    vec3 lighting = ambient + diffuse + fillLight;

    vec3 color = texColor * lighting;
    color += specularColor;

    // Muzzle flash
    vec3 flashPos = vec3(0.25, -0.15, -0.5);

    float dist = length(vViewPos - flashPos);

    float flashIntensity =
        clamp(uMuzzleLight, 0.0, 1.0) *
        (1.0 - smoothstep(0.0, 1.5, dist));

    color += texColor *
        vec3(1.0, 0.48, 0.16) *
        flashIntensity * 1.8;

    // Weapon flash
    color *= 1.0 + clamp(uFlash, 0.0, 1.0) * 0.65;

    // Tone mapping
    color = color / (color + vec3(0.45));

    color = pow(
        max(color, vec3(0.0)),
        vec3(1.0 / 2.2)
    );

    FragColor = vec4(color, 1.0);
}
)";

static const char* MUZZLE_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
out vec2 vUV;
uniform mat4 uProj;
uniform vec3 uOffset;
uniform float uScale;

void main() {
    // aPos to wierzchołki trójkąta (-1,-1), (1,-1), (0,1)
    // Przekazujemy je jako UV (zakres -1 do 1)
    vUV = aPos.xy; 
    
    // Przesuwamy i skalujemy wierzchołki
    vec3 worldPos = uOffset + aPos * uScale;
    gl_Position = uProj * vec4(worldPos, 1.0);
}
)";

static const char* MUZZLE_FS = R"(
#version 330 core

in vec2 vUV;
out vec4 FragColor;

void main() {
    float dist = length(vUV);

    // Core
    float core = exp(-dist * 10.0);

    // Outer glow
    float halo = exp(-dist * 3.2) * 0.48;

    float intensity = clamp(
        core + halo,
        0.0,
        1.0
    );

    // Colors
    vec3 centerColor = vec3(1.0, 0.97, 0.82);
    vec3 outerColor = vec3(1.0, 0.24, 0.045);

    vec3 color = mix(
        outerColor,
        centerColor,
        smoothstep(0.05, 0.85, core)
    );

    FragColor = vec4(
        color * intensity,
        intensity
    );
}
)";

static const char* MENU_VS = R"(
#version 330 core
layout(location=0) in vec2 aPos;
uniform vec2 uCenter;
uniform vec2 uHalfSize;
out vec2 vUV;
void main() {
    vUV = aPos * 0.5 + 0.5;
    gl_Position = vec4(uCenter + aPos * uHalfSize, 0.0, 1.0);
}
)";

static const char* MENU_FS = R"(
#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uTexture;
uniform vec4 uColor;
uniform float uUseTex;
void main() {
    if (uUseTex > 0.5) {
        // Odwrócenie osi Y — stbi ładuje od góry, OpenGL oczekuje od dołu
        vec2 uv = vec2(vUV.x, 1.0 - vUV.y);
        FragColor = texture(uTexture, uv);
    } else {
        FragColor = uColor;
    }
}
)";

OpenGLEngine::OpenGLEngine(
    const std::string& title,
    uint32_t width,
    uint32_t height,
    std::filesystem::path shaderDir
)
    : shaderDir_(std::move(shaderDir)) {
    if (!glfwInit()) {
        throw std::runtime_error("glfwInit failed");
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    window_ = glfwCreateWindow(
        static_cast<int>(width),
        static_cast<int>(height),
        title.c_str(),
        nullptr,
        nullptr
    );
    if (!window_) {
        glfwTerminate();
        throw std::runtime_error("glfwCreateWindow failed");
    }

    glfwMakeContextCurrent(window_);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        glfwTerminate();
        throw std::runtime_error("glad load failed");
    }

    glfwSwapInterval(1);
    setupGL();

    if (ma_engine_init(nullptr, &audioEngine_) == MA_SUCCESS) {
        audioInitialized_ = true;
        const auto soundPath =
            (shaderDir_.parent_path() / "content" / "sounds" / "shot.wav").string();

        if (ma_sound_init_from_file(
                &audioEngine_, soundPath.c_str(), 0, nullptr, nullptr, &shotSound_
            ) == MA_SUCCESS) {
            shotSoundInitialized_ = true;
        } else {
            std::cerr << "Nie można wczytać dźwięku: " << soundPath << '\n';
        }
    } else {
        std::cerr << "Nie można zainicjalizować silnika audio.\n";
    }
}

OpenGLEngine::~OpenGLEngine() {
    // All GL resources must be released while the context still exists.
    if (window_) {
        glfwMakeContextCurrent(window_);
    }

    if (audioInitialized_) {
        if (shotSoundInitialized_) {
            ma_sound_uninit(&shotSound_);
            shotSoundInitialized_ = false;
        }
        ma_engine_uninit(&audioEngine_);
        audioInitialized_ = false;
    }

    destroySsaoTargets();

    for (auto& button : menuButtons_) {
        if (button.textureID != 0) {
            const GLuint texture = static_cast<GLuint>(button.textureID);
            glDeleteTextures(1, &texture);
            button.textureID = 0;
        }
    }

    const GLuint textures[] = {
        bgTex_, mapTex_, floorTex_, wallTex_, menuBgTex_, gunTexture_
    };
    for (const GLuint texture : textures) {
        if (texture != 0) {
            glDeleteTextures(1, &texture);
        }
    }

    const GLuint programs[] = {
        skyboxShader_, sceneShader_, uiShader_, ssaoShader_, compositeShader_,
        gunShader_, muzzleShader_, menuShader_, introShader_
    };
    for (const GLuint program : programs) {
        if (program != 0) {
            glDeleteProgram(program);
        }
    }

    const GLuint vertexArrays[] = {skyboxVAO_, cubeVAO_, quadVAO_, muzzleVAO_, brushVAO_};
    for (const GLuint vertexArray : vertexArrays) {
        if (vertexArray != 0) {
            glDeleteVertexArrays(1, &vertexArray);
        }
    }

    const GLuint buffers[] = {skyboxVBO_, cubeVBO_, quadVBO_, muzzleVBO_, brushVBO_};
    for (const GLuint buffer : buffers) {
        if (buffer != 0) {
            glDeleteBuffers(1, &buffer);
        }
    }

    auto releaseModel = [](Model& model) {
        if (model.ebo) { glDeleteBuffers(1, &model.ebo); model.ebo = 0; }
        if (model.vbo) { glDeleteBuffers(1, &model.vbo); model.vbo = 0; }
        if (model.vao) { glDeleteVertexArrays(1, &model.vao); model.vao = 0; }
        model.indexCount = 0;
    };
    releaseModel(enemyGruntModel_);
    releaseModel(enemyRunnerModel_);
    releaseModel(enemyTankModel_);

    // Model's destructor runs after this destructor body; zero the handles first
    // so it does not try to delete them after the GLFW context has been destroyed.
    if (gunModel_.ebo != 0) {
        glDeleteBuffers(1, &gunModel_.ebo);
        gunModel_.ebo = 0;
    }
    if (gunModel_.vbo != 0) {
        glDeleteBuffers(1, &gunModel_.vbo);
        gunModel_.vbo = 0;
    }
    if (gunModel_.vao != 0) {
        glDeleteVertexArrays(1, &gunModel_.vao);
        gunModel_.vao = 0;
    }
    gunModel_.indexCount = 0;

    if (window_) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
    }
    glfwTerminate();
}

void OpenGLEngine::setupGL() {
    skyboxShader_ = makeShader(SKYBOX_VS, SKYBOX_FS);
    sceneShader_  = makeShader(SCENE_VS, SCENE_FS);
    ssaoShader_ = makeShader(SSAO_VS, SSAO_FS);
    compositeShader_ = makeShader(SSAO_VS, COMPOSITE_FS);
    uiShader_     = makeShader(UI_VS, UI_FS);
    gunShader_    = makeShader(GUN_VS, GUN_FS);
    muzzleShader_ = makeShader(MUZZLE_VS, MUZZLE_FS);
    menuShader_ = makeShader(MENU_VS, MENU_FS);
    introShader_ = makeShader(SSAO_VS, INTRO_FS);

    makeQuadVAO(skyboxVAO_, skyboxVBO_);
    makeQuadVAO(quadVAO_, quadVBO_);
    makeCubeVAO(cubeVAO_, cubeVBO_);

    // Stable cosine-weighted hemisphere samples for SSAO.
    std::array<glm::vec3,16> kernel{};
    std::mt19937 rng(1337);
    std::uniform_real_distribution<float> unit(0.0f,1.0f);
    for(std::size_t i=0;i<kernel.size();++i) {
        glm::vec3 sample(unit(rng)*2.0f-1.0f,unit(rng)*2.0f-1.0f,unit(rng));
        sample=glm::normalize(sample);
        float t=static_cast<float>(i)/static_cast<float>(kernel.size());
        kernel[i]=sample*glm::mix(0.1f,1.0f,t*t);
    }
    std::array<float, 16 * 3> kernelData{};
    for (std::size_t i = 0; i < kernel.size(); ++i) {
        kernelData[i * 3 + 0] = kernel[i].x;
        kernelData[i * 3 + 1] = kernel[i].y;
        kernelData[i * 3 + 2] = kernel[i].z;
    }
    glUseProgram(ssaoShader_);
    glUniform3fv(glGetUniformLocation(ssaoShader_,"uSamples[0]"),
                 static_cast<GLsizei>(kernel.size()),kernelData.data());
    glUniform1f(glGetUniformLocation(ssaoShader_,"uRadius"),0.65f);
    glUniform1f(glGetUniformLocation(ssaoShader_,"uBias"),0.025f);
    glUseProgram(0);

    // Dynamic world mesh generated by SceneManager from convex brush planes.
    glGenVertexArrays(1, &brushVAO_);
    glGenBuffers(1, &brushVBO_);
    glBindVertexArray(brushVAO_);
    glBindBuffer(GL_ARRAY_BUFFER, brushVBO_);
    glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SceneVertex), reinterpret_cast<void*>(offsetof(SceneVertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(SceneVertex), reinterpret_cast<void*>(offsetof(SceneVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(SceneVertex), reinterpret_cast<void*>(offsetof(SceneVertex, uv)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(SceneVertex), reinterpret_cast<void*>(offsetof(SceneVertex, material)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // --- NOWY BLOK DLA MUZZLE FLASH ---
    glGenVertexArrays(1, &muzzleVAO_);
    glGenBuffers(1, &muzzleVBO_);
    glBindVertexArray(muzzleVAO_);
    glBindBuffer(GL_ARRAY_BUFFER, muzzleVBO_);
    
    // Używamy QUADA (6 wierzchołków) zamiast trójkąta, żeby bloom był okrągły
    float muzzleVerts[] = {
        -1.0f, -1.0f, 0.0f, 
         1.0f, -1.0f, 0.0f, 
         1.0f,  1.0f, 0.0f, 
        -1.0f, -1.0f, 0.0f, 
         1.0f,  1.0f, 0.0f, 
        -1.0f,  1.0f, 0.0f
    };
    glBufferData(GL_ARRAY_BUFFER, sizeof(muzzleVerts), muzzleVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    glBindVertexArray(0);
    
}


void OpenGLEngine::destroySsaoTargets() {
    if(ssaoColorTex_) glDeleteTextures(1,&ssaoColorTex_);
    if(sceneDepthTex_) glDeleteTextures(1,&sceneDepthTex_);
    if(sceneNormalTex_) glDeleteTextures(1,&sceneNormalTex_);
    if(sceneColorTex_) glDeleteTextures(1,&sceneColorTex_);
    if(ssaoFbo_) glDeleteFramebuffers(1,&ssaoFbo_);
    if(sceneFbo_) glDeleteFramebuffers(1,&sceneFbo_);
    ssaoColorTex_=sceneDepthTex_=sceneNormalTex_=sceneColorTex_=0;
    ssaoFbo_=sceneFbo_=0;
    ssaoWidth_=ssaoHeight_=0;
}

bool OpenGLEngine::ensureSsaoTargets(int width,int height) {
    if(width<=0||height<=0) return false;
    if(sceneFbo_&&ssaoFbo_&&ssaoWidth_==width&&ssaoHeight_==height) return true;
    destroySsaoTargets();
    auto configure=[](GLenum target) {
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    };
    glGenFramebuffers(1,&sceneFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER,sceneFbo_);
    glGenTextures(1,&sceneColorTex_);
    glBindTexture(GL_TEXTURE_2D,sceneColorTex_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,width,height,0,GL_RGBA,GL_FLOAT,nullptr);
    configure(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,sceneColorTex_,0);
    glGenTextures(1,&sceneNormalTex_);
    glBindTexture(GL_TEXTURE_2D,sceneNormalTex_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,width,height,0,GL_RGBA,GL_FLOAT,nullptr);
    configure(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,sceneNormalTex_,0);
    glGenTextures(1,&sceneDepthTex_);
    glBindTexture(GL_TEXTURE_2D,sceneDepthTex_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,width,height,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
    configure(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,sceneDepthTex_,0);
    const GLenum drawBuffers[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2,drawBuffers);
    const bool sceneOK=glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;

    glGenFramebuffers(1,&ssaoFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER,ssaoFbo_);
    glGenTextures(1,&ssaoColorTex_);
    glBindTexture(GL_TEXTURE_2D,ssaoColorTex_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_R16F,width,height,0,GL_RED,GL_FLOAT,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,ssaoColorTex_,0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    const bool aoOK=glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glBindTexture(GL_TEXTURE_2D,0);
    if(!sceneOK||!aoOK) {
        std::cerr<<"SSAO framebuffer creation failed; falling back to the regular renderer.\n";
        destroySsaoTargets();
        return false;
    }
    ssaoWidth_=width; ssaoHeight_=height;
    return true;
}

void OpenGLEngine::setSceneAssets(const Image& bg, const Image& map, const Image& floorTex, const Image& wallTex) {
    if (bgTex_) glDeleteTextures(1, &bgTex_);
    if (mapTex_) glDeleteTextures(1, &mapTex_);
    if (floorTex_) glDeleteTextures(1, &floorTex_);
    if (wallTex_) glDeleteTextures(1, &wallTex_);
    
    bgTex_ = makeTexture(bg);
    mapTex_ = makeTexture(map);
    floorTex_ = floorTex.rgba.empty() ? 0 : makeTexture(floorTex);
    wallTex_ = wallTex.rgba.empty() ? 0 : makeTexture(wallTex);

    floorLightImage_ = floorTex;

    float luminanceSum = 0.0f;
    std::size_t pixelCount = 0;

    for (std::size_t i = 0; i + 3 < floorTex.rgba.size(); i += 4) {
        glm::vec3 color(
            floorTex.rgba[i]     / 255.0f,
            floorTex.rgba[i + 1] / 255.0f,
            floorTex.rgba[i + 2] / 255.0f
        );

        if (glm::length(color) < 0.05f) {
            color = glm::vec3(0.4f);
        }

        luminanceSum += floorLuminance(color);
        ++pixelCount;
    }

    floorAverageLuminance_ = pixelCount > 0
        ? luminanceSum / static_cast<float>(pixelCount)
        : 0.45f;

    gunWorldLight_ = 1.0f;
}

void OpenGLEngine::drawFrame(const Scene& scene, const glm::vec3& playerPos,
                             float playerYaw, const Minimap& minimap,
                             const Camera& camera, bool isShooting,
                             const std::vector<Enemy>& enemies,
                             const std::vector<DynamicPropState>& physicsProps,
                             float weaponHolster,
                             const std::string& interactionHint) {
    int w,h;
    glfwGetFramebufferSize(window_,&w,&h);
    if(w==0||h==0){glfwWaitEvents();return;}
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glViewport(0,0,w,h);
    glClearColor(0,0,0,1);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    drawSkybox(camera,w,h);
    const glm::mat4 currentViewProjection = camera.projection(float(w) / float(h)) * camera.view();
    if (!hasPreviousViewProjection_) previousViewProjection_ = currentViewProjection;

    if(ensureSsaoTargets(w,h)) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
        glReadBuffer(GL_BACK);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,sceneFbo_);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glBlitFramebuffer(0,0,w,h,0,0,w,h,GL_COLOR_BUFFER_BIT,GL_NEAREST);

        glBindFramebuffer(GL_FRAMEBUFFER,sceneFbo_);
        glViewport(0,0,w,h);
        const GLenum drawBuffers[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};
        glDrawBuffers(2,drawBuffers);
        const GLfloat clearNormal[]={0,0,0,0};
        glClearBufferfv(GL_COLOR,1,clearNormal);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        drawScene(scene,camera,playerPos);

        glBindFramebuffer(GL_FRAMEBUFFER,ssaoFbo_);
        glViewport(0,0,w,h);
        glDisable(GL_DEPTH_TEST);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(ssaoShader_);
        const float aspect=static_cast<float>(w)/static_cast<float>(h);
        const glm::mat4 projection=camera.projection(aspect);
        const glm::mat4 inverseProjection=glm::inverse(projection);
        glUniformMatrix4fv(glGetUniformLocation(ssaoShader_,"uProjection"),1,GL_FALSE,glm::value_ptr(projection));
        glUniformMatrix4fv(glGetUniformLocation(ssaoShader_,"uInvProjection"),1,GL_FALSE,glm::value_ptr(inverseProjection));
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,sceneDepthTex_);
        glUniform1i(glGetUniformLocation(ssaoShader_,"uDepth"),0);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,sceneNormalTex_);
        glUniform1i(glGetUniformLocation(ssaoShader_,"uNormal"),1);
        glBindVertexArray(quadVAO_);
        glDrawArrays(GL_TRIANGLES,0,6);

        glBindFramebuffer(GL_FRAMEBUFFER,0);
        glViewport(0,0,w,h);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glUseProgram(compositeShader_);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,sceneColorTex_);
        glUniform1i(glGetUniformLocation(compositeShader_,"uSceneColor"),0);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,ssaoColorTex_);
        glUniform1i(glGetUniformLocation(compositeShader_,"uAO"),1);
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,sceneDepthTex_);
        glUniform1i(glGetUniformLocation(compositeShader_,"uDepth"),2);
        glUniform2f(glGetUniformLocation(compositeShader_,"uTexelSize"),1.0f/w,1.0f/h);
        glUniform1f(glGetUniformLocation(compositeShader_,"uStrength"),0.85f);
        glUniform1f(glGetUniformLocation(compositeShader_,"uMotionBlurEnabled"), motionBlur_.enabled ? 1.0f : 0.0f);
        glUniform1f(glGetUniformLocation(compositeShader_,"uMotionBlurIntensity"), motionBlur_.intensity);
        glUniformMatrix4fv(glGetUniformLocation(compositeShader_,"uCurrentInvViewProjection"),1,GL_FALSE,glm::value_ptr(glm::inverse(currentViewProjection)));
        glUniformMatrix4fv(glGetUniformLocation(compositeShader_,"uPreviousViewProjection"),1,GL_FALSE,glm::value_ptr(previousViewProjection_));
        glBindVertexArray(quadVAO_);
        glDrawArrays(GL_TRIANGLES,0,6);

        glBindFramebuffer(GL_READ_FRAMEBUFFER,sceneFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        glBlitFramebuffer(0,0,w,h,0,0,w,h,GL_DEPTH_BUFFER_BIT,GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        glBindVertexArray(0);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        glViewport(0,0,w,h);
        drawScene(scene,camera,playerPos);
    }

    glEnable(GL_DEPTH_TEST);
    drawPhysicsProps(physicsProps, camera);
    for(const auto& enemy:enemies) enemy.draw(*this,camera);
    drawGun(camera,w,h,isShooting,scene,playerPos,weaponHolster);
    drawMinimap(scene,minimap,minimap.build(scene,playerPos,playerYaw,camera.yaw,w,h));
    renderHealthbar(w,h);
    drawInteractionHint(interactionHint, w, h);
    previousViewProjection_ = currentViewProjection;
    hasPreviousViewProjection_ = true;
}

void OpenGLEngine::drawIntro(float elapsedSeconds) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.01f, 0.005f, 0.03f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(introShader_);
    glUniform1f(glGetUniformLocation(introShader_, "uTime"), std::max(0.0f, elapsedSeconds));
    glBindVertexArray(quadVAO_);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
}

namespace {
const char* consoleGlyph(char character) {
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    switch (c) {
        case 'A': return "01110100011000111111100011000110001"; case 'B': return "11110100011000111110100011000111110";
        case 'C': return "01111100001000010000100001000001111"; case 'D': return "11110100011000110001100011000111110";
        case 'E': return "11111100001000011110100001000011111"; case 'F': return "11111100001000011110100001000010000";
        case 'G': return "01111100001000010111100011000101111"; case 'H': return "10001100011000111111100011000110001";
        case 'I': return "11111001000010000100001000010011111"; case 'J': return "001110001000010000101001001100";
        case 'K': return "10001100101010011000101001001010001"; case 'L': return "10000100001000010000100001000011111";
        case 'M': return "10001110111010110101100011000110001"; case 'N': return "10001110011010110011100011000110001";
        case 'O': return "01110100011000110001100011000101110"; case 'P': return "11110100011000111110100001000010000";
        case 'Q': return "01110100011000110001101011001001101"; case 'R': return "11110100011000111110101001001010001";
        case 'S': return "01111100001000001110000010000111110"; case 'T': return "11111001000010000100001000010000100";
        case 'U': return "10001100011000110001100011000101110"; case 'V': return "10001100011000110001010100010000100";
        case 'W': return "10001100011000110101101011010101010"; case 'X': return "10001100010101000100010101000110001";
        case 'Y': return "10001100010101000100001000010000100"; case 'Z': return "11111000010001000100010001000011111";
        case '0': return "01110100011001110101110011000101110"; case '1': return "00100011000010000100001000010001110";
        case '2': return "011101000100001000100010001000011111"; case '3': return "11110000010000101110000010000111110";
        case '4': return "00010001100101010010111110001000010"; case '5': return "11111100001111000001000011000101110";
        case '6': return "00111010001000011110100011000101110"; case '7': return "11111000010001000100010000100001000";
        case '8': return "01110100011000101110100011000101110"; case '9': return "01110100011000101111000010001011100";
        case ':': return "00000001000000000000001000000000000"; case '.': return "00000000000000000000000000011000110";
        case '-': return "00000000000000001110000000000000000"; case '>': return "10000010000001000010000010000010000";
        case '/': return "00001000100010000100010001000010000"; case '_': return "00000000000000000000000000000011111";
        case ' ': return "00000000000000000000000000000000000"; default: return "11111100010001000100000000001000100";
    }
}
}

void OpenGLEngine::drawDeveloperConsole(const DeveloperConsole& console) {
    if (!console.visible()) return;
    int width = 0, height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    if (width <= 0 || height <= 0) return;
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(menuShader_);
    glBindVertexArray(quadVAO_);
    glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 0.0f);
    auto rect = [&](float x, float y, float halfWidth, float halfHeight, const glm::vec4& color) {
        glUniform2f(glGetUniformLocation(menuShader_, "uCenter"), x, y);
        glUniform2f(glGetUniformLocation(menuShader_, "uHalfSize"), halfWidth, halfHeight);
        glUniform4fv(glGetUniformLocation(menuShader_, "uColor"), 1, glm::value_ptr(color));
        glDrawArrays(GL_TRIANGLES, 0, 6);
    };
    rect(0.f, 0.34f, 0.98f, 0.64f, {0.008f, 0.012f, 0.020f, 0.88f});
    rect(0.f, -0.24f, 0.98f, 0.002f, {0.28f, 0.74f, 0.96f, 0.80f});
    const float pixelX = 2.0f / static_cast<float>(width);
    const float pixelY = 2.0f / static_cast<float>(height);
    auto text = [&](std::string_view value, float x, float y, glm::vec4 color) {
        constexpr float scale = 2.0f;
        for (const char character : value) {
            const char* glyph = consoleGlyph(character);
            for (int row = 0; row < 7; ++row) for (int column = 0; column < 5; ++column)
                if (glyph[row * 5 + column] == '1')
                    rect(x + (column * scale + scale * 0.5f) * pixelX,
                         y - (row * scale + scale * 0.5f) * pixelY,
                         scale * pixelX * 0.5f, scale * pixelY * 0.5f, color);
            x += 6.0f * scale * pixelX;
            if (x > 0.95f) break;
        }
    };
    text("VCUST DEVELOPER CONSOLE  |  ` OR F1 TO CLOSE", -0.95f, 0.94f, {0.38f, 0.84f, 1.0f, 1.0f});
    const auto& lines = console.output();
    const std::size_t first = lines.size() > 18 ? lines.size() - 18 : 0;
    float y = 0.86f;
    for (std::size_t index = first; index < lines.size(); ++index, y -= 0.055f)
        text(lines[index], -0.95f, y, {0.84f, 0.89f, 0.94f, 1.0f});
    rect(0.f, -0.88f, 0.97f, 0.075f, {0.015f, 0.045f, 0.070f, 0.96f});
    text("> " + console.input() + "_", -0.95f, -0.90f, {0.65f, 0.94f, 1.0f, 1.0f});
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void OpenGLEngine::setMotionBlurConfig(MotionBlurConfig config) {
    motionBlur_.enabled = config.enabled;
    motionBlur_.intensity = std::clamp(config.intensity, 0.0f, 2.0f);
}

void OpenGLEngine::drawSkybox(const Camera& camera, int w, int h) {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glUseProgram(skyboxShader_);

    const float aspect = float(w) / float(h);
    glm::mat4 invVP = glm::inverse(camera.projection(aspect) * camera.view());
    glUniformMatrix4fv(glGetUniformLocation(skyboxShader_, "uInvViewProj"), 1, GL_FALSE, glm::value_ptr(invVP));
    glUniform3fv(glGetUniformLocation(skyboxShader_, "uCamPos"), 1, glm::value_ptr(camera.eyePosition()));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, bgTex_);
    glUniform1i(glGetUniformLocation(skyboxShader_, "uBg"), 0);

    glBindVertexArray(quadVAO_);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);

    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void OpenGLEngine::drawScene(const Scene& scene, const Camera& camera, const glm::vec3& playerPos) {
    glUseProgram(sceneShader_);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseVertexMaterial"), 0.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseSolidColor"), 0.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseModelMatrix"), 0.0f);
    glUniformMatrix4fv(glGetUniformLocation(sceneShader_, "uModel"), 1, GL_FALSE, glm::value_ptr(glm::mat4(1.f)));
    int w, h;
    glfwGetFramebufferSize(window_, &w, &h);
    const float aspect = float(w) / float(h);
    const glm::mat4 view = camera.view();
    const glm::mat4 vp = camera.projection(aspect) * view;
    glUniformMatrix4fv(glGetUniformLocation(sceneShader_, "uVP"), 1, GL_FALSE, glm::value_ptr(vp));
    glUniformMatrix4fv(glGetUniformLocation(sceneShader_, "uView"), 1, GL_FALSE, glm::value_ptr(view));

    glm::vec3 sunDir = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
    glm::vec3 sunColor(1.0f, 0.95f, 0.85f);
    glUniform3fv(glGetUniformLocation(sceneShader_, "uSunDir"), 1, glm::value_ptr(sunDir));
    glUniform3fv(glGetUniformLocation(sceneShader_, "uSunColor"), 1, glm::value_ptr(sunColor));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, floorTex_);
    glUniform1i(glGetUniformLocation(sceneShader_, "uFloorTex"), 0);
    
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, wallTex_);
    glUniform1i(glGetUniformLocation(sceneShader_, "uWallTex"), 1);

    auto drawCube = [&](const glm::vec3& mn, const glm::vec3& mx, const glm::vec4& color) {
        glm::vec3 center = (mn + mx) * 0.5f;
        glm::vec3 scale = (mx - mn);

        glUniform3fv(glGetUniformLocation(sceneShader_, "uOffset"), 1, glm::value_ptr(center));
        glUniform3fv(glGetUniformLocation(sceneShader_, "uScale"), 1, glm::value_ptr(scale));
        glUniform4fv(glGetUniformLocation(sceneShader_, "uColor"),  1, glm::value_ptr(color));
        glDrawArrays(GL_TRIANGLES, 0, 36);
    };

    glBindVertexArray(cubeVAO_);
    
    for (const Aabb& f : scene.floors) {
        drawCube({f.min.x, f.min.y - 0.02f, f.min.z},
                 {f.max.x, f.min.y,        f.max.z},
                 {0.3f, 0.3f, 0.3f, 1.0f});
    }
    
    if (scene.floors.empty() && !scene.hasBrushFloorSurface) {
        drawCube({scene.bounds.min.x, scene.bounds.min.y - 0.02f, scene.bounds.min.z},
                 {scene.bounds.max.x, scene.bounds.min.y,        scene.bounds.max.z},
                 {0.3f, 0.3f, 0.3f, 1.0f});
    }
             
    for (const Aabb& w : scene.walls)
        drawCube(w.min, w.max, {0.72f, 0.28f, 0.22f, 0.0f});

    // Props are procedural cubes for now: they share the scene shader, receive
    // the existing sun/SSAO treatment, and have collision from Scene::blocked.
    for (const SceneProp& prop : scene.props)
        drawCube(prop.bounds.min, prop.bounds.max, prop.color);

    if (!scene.brushVertices.empty()) {
        if (brushMeshRevision_ != scene.brushMeshRevision) {
            glBindBuffer(GL_ARRAY_BUFFER, brushVBO_);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(scene.brushVertices.size() * sizeof(SceneVertex)),
                         scene.brushVertices.data(), GL_STATIC_DRAW);
            brushMeshRevision_ = scene.brushMeshRevision;
        }
        glUniform1f(glGetUniformLocation(sceneShader_, "uUseVertexMaterial"), 1.0f);
        glUniform3f(glGetUniformLocation(sceneShader_, "uOffset"), 0.0f, 0.0f, 0.0f);
        glUniform3f(glGetUniformLocation(sceneShader_, "uScale"), 1.0f, 1.0f, 1.0f);
        glUniform4f(glGetUniformLocation(sceneShader_, "uColor"), 1.0f, 1.0f, 1.0f, 0.0f);
        glBindVertexArray(brushVAO_);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(scene.brushVertices.size()));
        glBindVertexArray(cubeVAO_);
        glUniform1f(glGetUniformLocation(sceneShader_, "uUseVertexMaterial"), 0.0f);
    }
        
    if (!camera.firstPerson) {
        drawCube({playerPos.x - 0.25f, playerPos.y,        playerPos.z - 0.25f},
                 {playerPos.x + 0.25f, playerPos.y + 1.8f, playerPos.z + 0.25f},
                 {0.95f, 0.50f, 0.15f, 0.0f});
    }
    glBindVertexArray(0);
}

glm::vec3 OpenGLEngine::calculateEnvironmentLight(const glm::vec3& playerPos, const Scene& scene) {
    // Bazowy kolor (ciemny, żeby w ciemnych miejscach broń była ciemna)
    glm::vec3 ambientColor(0.25f, 0.25f, 0.28f); 

    // 1. Wpływ podłogi (używamy starej funkcji)
    if (!floorLightImage_.rgba.empty()) {
        float floorLum = sampleLocalFloorLight(
            floorLightImage_, floorAverageLuminance_, playerPos, scene.hasBrushFloorSurface
        );
        ambientColor += glm::vec3(floorLum * 0.5f); // Podłoga dodaje światło
    }

    // 2. Wpływ najbliższej ściany (uproszczony)
    float closestDist = 999.0f;
    for (const Aabb& wall : scene.walls) {
        glm::vec3 closest = glm::clamp(playerPos, wall.min, wall.max);
        float dist = glm::length(playerPos - closest);
        if (dist < closestDist) closestDist = dist;
    }

    // Jeśli stoisz blisko ściany, broń dostaje jej odblask
    if (closestDist < 1.5f) {
        float influence = 1.0f - (closestDist / 1.5f);
        ambientColor += glm::vec3(0.3f, 0.3f, 0.3f) * influence; 
    }

    // Dodatkowe światło od "słońca" (żeby broń nie była czarna w otwartym polu)
    ambientColor += glm::vec3(0.1f, 0.1f, 0.1f);

    // Upewniamy się, że nie przekraczamy 1.0
    return glm::clamp(ambientColor, glm::vec3(0.0f), glm::vec3(1.5f));
}

void OpenGLEngine::drawGun(const Camera& camera, int w, int h, bool isShooting, const Scene& scene, const glm::vec3& playerPos, float weaponHolster) {
    glClear(GL_DEPTH_BUFFER_BIT);
    const float holster = std::clamp(weaponHolster, 0.f, 1.f);
    if (holster >= 0.995f) {
        // Fully holstered while carrying — keep weapon state alive, just skip draw.
        lastFrameTime_ = glfwGetTime();
        return;
    }

    glUseProgram(gunShader_);

    const double now = glfwGetTime();
    const float dt = lastFrameTime_ > 0.0
        ? std::clamp(static_cast<float>(now - lastFrameTime_), 0.0f, 0.05f)
        : (1.0f / 60.0f);
    lastFrameTime_ = now;

    // Carrying blocks fire so LMB can throw without shooting through the prop.
    const bool canShoot = isShooting && holster < 0.05f;

    // 1. Logika strzelania
    if (canShoot && fireCooldown_ <= 0.0f) {
        shotPulse_ = 1.0f;        
        fireCooldown_ = 0.1f;     
        muzzleLightPulse_ = 1.0f; // NOWE: Uruchamiamy błysk światła
        
        if (shotSoundInitialized_) {
            ma_sound_seek_to_pcm_frame(&shotSound_, 0);
            ma_sound_start(&shotSound_);
        }
    }
    if (fireCooldown_ > 0.0f) fireCooldown_ -= dt;
    
    if (shotPulse_ > 0.0f) {
        shotPulse_ -= dt * 10.0f; 
        if (shotPulse_ < 0.0f) shotPulse_ = 0.0f;
    }

    // Wygaszanie światła błysku (bardzo szybkie)
    if (muzzleLightPulse_ > 0.0f) {
        muzzleLightPulse_ -= dt * 15.0f; // Wygasa w ~0.06s
        if (muzzleLightPulse_ < 0.0f) muzzleLightPulse_ = 0.0f;
    }

    // 2. Recoil
    float targetRecoil = shotPulse_ > 0.5f ? 1.0f : 0.0f; 
    float speed = targetRecoil > currentRecoil_ ? 30.0f : 15.0f; 
    currentRecoil_ += (targetRecoil - currentRecoil_) * speed * dt;

    float recoilZ = currentRecoil_ * 0.08f; 
    float recoilY = currentRecoil_ * 0.03f;
    float flash = shotPulse_ > 0.0f ? 0.5f : 0.0f; 

    // 3. Macierze
    const float aspect = float(w) / float(h);
    glm::mat4 proj = camera.projection(aspect);
    glm::mat4 view = glm::mat4(glm::mat3(camera.view()));

    glUniformMatrix4fv(glGetUniformLocation(gunShader_, "uProj"), 1, GL_FALSE, glm::value_ptr(proj));
    glUniformMatrix4fv(glGetUniformLocation(gunShader_, "uView"), 1, GL_FALSE, glm::value_ptr(view));

    const float holsterY = holster * -0.55f;
    const float holsterZ = holster * 0.35f;
    glUniform3f(glGetUniformLocation(gunShader_, "uGunOffset"),
                0.25f, -0.25f + recoilY + holsterY, -0.5f + recoilZ + holsterZ);
    glm::mat4 gunRot = glm::rotate(glm::mat4(1.0f), glm::radians(180.f), glm::vec3(0.f, 1.f, 0.f)); 
    gunRot = glm::rotate(gunRot, glm::radians(currentRecoil_ * 3.0f + holster * 25.f), glm::vec3(1.f, 0.f, 0.f));
    glUniformMatrix4fv(glGetUniformLocation(gunShader_, "uGunRot"), 1, GL_FALSE, glm::value_ptr(gunRot));
    
    glUniform1f(glGetUniformLocation(gunShader_, "uFlash"), holster > 0.2f ? 0.f : flash);

    // 4. DYNAMICZNE OŚWIETLENIE OTOCZENIA
    glm::vec3 envLight = calculateEnvironmentLight(playerPos, scene);
    glUniform3fv(glGetUniformLocation(gunShader_, "uAmbientColor"), 1, glm::value_ptr(envLight));
    
    // Przekazujemy błysk
    glUniform1f(glGetUniformLocation(gunShader_, "uMuzzleLight"), muzzleLightPulse_);

    glm::vec3 sunDirWorld = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
    glm::mat3 viewRot = glm::mat3(camera.view());
    glm::vec3 sunDirView = viewRot * sunDirWorld; // Transformacja do przestrzeni kamery
    
    glUniform3f(glGetUniformLocation(gunShader_, "uSunColor"), 1.0f, 0.95f, 0.85f);
    glUniform3fv(glGetUniformLocation(gunShader_, "uSunDirView"), 1, glm::value_ptr(sunDirView));

    // 5. Rysowanie broni
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gunTexture_);
    glUniform1i(glGetUniformLocation(gunShader_, "uTex"), 0);

    glBindVertexArray(gunModel_.vao);
    glDrawElements(GL_TRIANGLES, gunModel_.indexCount, GL_UNSIGNED_INT, 0);
    glBindVertexArray(0);

    // 6. Rysowanie Muzzle Flash (Bloom)
    if (shotPulse_ > 0.0f && holster < 0.2f) {
        glUseProgram(muzzleShader_);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE); 
        
        glm::vec3 muzzleOffset = glm::vec3(0.25f, -0.15f + recoilY, -0.8f + recoilZ);
        glUniform3fv(glGetUniformLocation(muzzleShader_, "uOffset"), 1, glm::value_ptr(muzzleOffset));
        float flashScale = 0.03f + (shotPulse_ * 0.04f); 
        glUniform1f(glGetUniformLocation(muzzleShader_, "uScale"), flashScale);
        glUniformMatrix4fv(glGetUniformLocation(muzzleShader_, "uProj"), 1, GL_FALSE, glm::value_ptr(proj));

        glBindVertexArray(muzzleVAO_);
        glDisable(GL_CULL_FACE);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisable(GL_BLEND);
        glBindVertexArray(0);
    }
}

void OpenGLEngine::setGunAssets(const std::string& objPath, const Image& texImage) {
    gunModel_ = Model();
    if (!gunModel_.load(objPath)) {
        std::cerr << "Failed to load gun model: " << objPath << '\n';
    }
    if (gunTexture_) glDeleteTextures(1, &gunTexture_);
    gunTexture_ = makeTexture(texImage);
}

bool OpenGLEngine::ensurePropModel(const std::string& modelPath) {
    if (modelPath.empty()) return false;
    auto existing = propModels_.find(modelPath);
    if (existing != propModels_.end()) return existing->second.vao != 0;
    Model model;
    if (!model.load(modelPath)) {
        std::cerr << "Failed to load prop model: " << modelPath << '\n';
        propModels_.emplace(modelPath, Model{});
        return false;
    }
    std::cout << "Loaded prop model: " << modelPath << '\n';
    propModels_.emplace(modelPath, std::move(model));
    return true;
}

void OpenGLEngine::clearPropModels() {
    propModels_.clear();
}

void OpenGLEngine::drawPhysicsProps(const std::vector<DynamicPropState>& props, const Camera& camera) {
    if (props.empty()) return;
    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    if (w <= 0 || h <= 0) return;

    const glm::mat4 view = camera.view();
    const glm::mat4 vp = camera.projection(static_cast<float>(w) / static_cast<float>(h)) * view;
    glUseProgram(sceneShader_);
    glUniformMatrix4fv(glGetUniformLocation(sceneShader_, "uVP"), 1, GL_FALSE, glm::value_ptr(vp));
    glUniformMatrix4fv(glGetUniformLocation(sceneShader_, "uView"), 1, GL_FALSE, glm::value_ptr(view));
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseVertexMaterial"), 0.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseSolidColor"), 2.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseModelMatrix"), 1.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uAnimPhase"), 0.0f);
    glUniform1f(glGetUniformLocation(sceneShader_, "uModelYaw"), 0.0f);
    glUniform3f(glGetUniformLocation(sceneShader_, "uOffset"), 0.f, 0.f, 0.f);
    glUniform3f(glGetUniformLocation(sceneShader_, "uScale"), 1.f, 1.f, 1.f);
    glUniform4f(glGetUniformLocation(sceneShader_, "uColor"), 0.55f, 0.35f, 0.18f, 1.0f);
    glUniform3f(glGetUniformLocation(sceneShader_, "uSunDir"), 0.45f, 0.80f, 0.38f);
    glUniform3f(glGetUniformLocation(sceneShader_, "uSunColor"), 1.0f, 0.96f, 0.90f);

    for (const DynamicPropState& prop : props) {
        auto it = propModels_.find(prop.modelPath);
        if (it == propModels_.end() || it->second.vao == 0 || it->second.indexCount <= 0) continue;
        glUniformMatrix4fv(
            glGetUniformLocation(sceneShader_, "uModel"), 1, GL_FALSE, glm::value_ptr(prop.modelMatrix));
        glBindVertexArray(it->second.vao);
        glDrawElements(GL_TRIANGLES, it->second.indexCount, GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
    glUniform1f(glGetUniformLocation(sceneShader_, "uUseModelMatrix"), 0.0f);
}

void OpenGLEngine::drawInteractionHint(const std::string& hint, int w, int h) {
    if (hint.empty() || w <= 0 || h <= 0) return;
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(menuShader_);
    glBindVertexArray(quadVAO_);
    glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 0.0f);

    auto rect = [&](float x, float y, float halfWidth, float halfHeight, const glm::vec4& color) {
        glUniform2f(glGetUniformLocation(menuShader_, "uCenter"), x, y);
        glUniform2f(glGetUniformLocation(menuShader_, "uHalfSize"), halfWidth, halfHeight);
        glUniform4fv(glGetUniformLocation(menuShader_, "uColor"), 1, glm::value_ptr(color));
        glDrawArrays(GL_TRIANGLES, 0, 6);
    };

    const float pixelX = 2.0f / static_cast<float>(w);
    const float pixelY = 2.0f / static_cast<float>(h);
    constexpr float scale = 2.0f;
    const float textWidth = static_cast<float>(hint.size()) * 6.0f * scale * pixelX;
    rect(0.f, -0.62f, textWidth * 0.5f + 0.03f, 0.045f, {0.02f, 0.03f, 0.05f, 0.55f});

    float x = -textWidth * 0.5f;
    const float y = -0.60f;
    for (const char character : hint) {
        const char* glyph = consoleGlyph(character);
        for (int row = 0; row < 7; ++row)
            for (int column = 0; column < 5; ++column)
                if (glyph[row * 5 + column] == '1')
                    rect(x + (column * scale + scale * 0.5f) * pixelX,
                         y - (row * scale + scale * 0.5f) * pixelY,
                         scale * pixelX * 0.5f, scale * pixelY * 0.5f,
                         {0.86f, 0.90f, 0.94f, 0.92f});
        x += 6.0f * scale * pixelX;
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void OpenGLEngine::setEnemyAssets(const std::string& objPath) {
    const bool gruntLoaded = enemyGruntModel_.load(objPath, "ENEMY_GRUNT");
    const bool runnerLoaded = enemyRunnerModel_.load(objPath, "ENEMY_RUNNER");
    const bool tankLoaded = enemyTankModel_.load(objPath, "ENEMY_TANK");

    if (!gruntLoaded || !runnerLoaded || !tankLoaded) {
        std::cerr << "Failed to load one or more enemy meshes from: "
                  << objPath << '\n';
    } else {
        std::cout << "Loaded Grunt, Runner and Tank meshes from "
                  << objPath << '\n';
    }
}

void OpenGLEngine::drawMinimap(const Scene&, const Minimap&, const UiPush& radar) {
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    // Aktywujemy jawnie jednostkę tekstury 0 przed użyciem UI
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mapTex_);

    glUseProgram(uiShader_);

    // --- RYSOWANIE MINIMAPY ---
    glUniform2fv(glGetUniformLocation(uiShader_, "uCenter"), 1, glm::value_ptr(radar.center));
    glUniform2fv(glGetUniformLocation(uiShader_, "uHalfSize"), 1, glm::value_ptr(radar.halfSize));
    glUniform1f(glGetUniformLocation(uiShader_, "uArrowCos"), radar.arrowCos);
    glUniform1f(glGetUniformLocation(uiShader_, "uArrowSin"), radar.arrowSin);
    glUniform2fv(glGetUniformLocation(uiShader_, "uPlayerXZ"), 1, glm::value_ptr(radar.playerXZ));
    glUniform1f(glGetUniformLocation(uiShader_, "uMapCos"), radar.mapCos);
    glUniform1f(glGetUniformLocation(uiShader_, "uMapSin"), radar.mapSin);
    glUniform1f(glGetUniformLocation(uiShader_, "uWorldRadius"), radar.worldRadius);
    glUniform2fv(glGetUniformLocation(uiShader_, "uMapOrigin"), 1, glm::value_ptr(radar.mapOrigin));
    glUniform1f(glGetUniformLocation(uiShader_, "uMapWorldSize"), radar.mapWorldSize);
    glUniform1i(glGetUniformLocation(uiShader_, "uMap"), 0);

    // Tło minimapy (uMode = 0)
    glUniform1f(glGetUniformLocation(uiShader_, "uMode"), 0.0f);
    glBindVertexArray(quadVAO_);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // Strzałka gracza (uMode = 1)
    glUniform1f(glGetUniformLocation(uiShader_, "uMode"), 1.0f);
    glDrawArrays(GL_TRIANGLES, 0, 6); 

    // --- RYSOWANIE CELOWNIKA (CROSSHAIR) ---
    glUniform1f(glGetUniformLocation(uiShader_, "uMode"), 2.0f);
    glDrawArrays(GL_TRIANGLES, 0, 6); 

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}


void OpenGLEngine::renderHealthbar(int w, int h) {
    if (w <= 0 || h <= 0) return;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(menuShader_);
    glBindVertexArray(quadVAO_);

    // Vcust HUD: Half-Life 1 x Portal
    constexpr float marginX = 0.045f;
    constexpr float marginY = 0.065f;
    constexpr float barHalfW = 0.22f;
    constexpr float barHalfH = 0.010f;

    const float barCenterX = -1.0f + marginX + barHalfW;
    const float barCenterY = -1.0f + marginY;

    const float healthNorm =
        glm::clamp(health / 100.0f, 0.0f, 1.0f);

    glUniform1f(
        glGetUniformLocation(menuShader_, "uUseTex"),
        0.0f
    );

    // Ciemne, półprzezroczyste tło.
    glUniform2f(
        glGetUniformLocation(menuShader_, "uCenter"),
        barCenterX, barCenterY
    );

    glUniform2f(
        glGetUniformLocation(menuShader_, "uHalfSize"),
        barHalfW, barHalfH
    );

    glUniform4f(
        glGetUniformLocation(menuShader_, "uColor"),
        0.015f, 0.035f, 0.055f, 0.82f
    );

    glDrawArrays(GL_TRIANGLES, 0, 6);

    // Błękitne wypełnienie zależne od zdrowia.
    if (healthNorm > 0.001f) {
        const float fillHalfW = barHalfW * healthNorm;
        const float fillCenterX =
            -1.0f + marginX + fillHalfW;

        glUniform2f(
            glGetUniformLocation(menuShader_, "uCenter"),
            fillCenterX, barCenterY
        );

        glUniform2f(
            glGetUniformLocation(menuShader_, "uHalfSize"),
            fillHalfW, barHalfH * 0.65f
        );

        glUniform4f(
            glGetUniformLocation(menuShader_, "uColor"),
            0.25f, 0.72f, 1.0f, 0.95f
        );

        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    // Cienka linia Aperture nad paskiem.
    glUniform2f(
        glGetUniformLocation(menuShader_, "uCenter"),
        barCenterX, barCenterY + barHalfH * 0.72f
    );

    glUniform2f(
        glGetUniformLocation(menuShader_, "uHalfSize"),
        barHalfW, 0.0012f
    );

    glUniform4f(
        glGetUniformLocation(menuShader_, "uColor"),
        0.42f, 0.84f, 1.0f, 0.75f
    );

    glDrawArrays(GL_TRIANGLES, 0, 6);

    
    // 3. Licznik HP — cyfry siedmiosegmentowe w błękicie Portal
    glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 0.0f);

    auto drawHpRect = [&](float x, float y, float halfW, float halfH) {
        glUniform2f(glGetUniformLocation(menuShader_, "uCenter"), x, y);
        glUniform2f(glGetUniformLocation(menuShader_, "uHalfSize"), halfW, halfH);
        glUniform4f(glGetUniformLocation(menuShader_, "uColor"),
                    0.38f, 0.80f, 1.0f, 1.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    };

    // Segmenty: góra, prawy-góra, prawy-dół, dół,
    // lewy-dół, lewy-góra, środek.
    const bool digits[10][7] = {
        {1,1,1,1,1,1,0}, // 0
        {0,1,1,0,0,0,0}, // 1
        {1,1,0,1,1,0,1}, // 2
        {1,1,1,1,0,0,1}, // 3
        {0,1,1,0,0,1,1}, // 4
        {1,0,1,1,0,1,1}, // 5
        {1,0,1,1,1,1,1}, // 6
        {1,1,1,0,0,0,0}, // 7
        {1,1,1,1,1,1,1}, // 8
        {1,1,1,1,0,1,1}  // 9
    };

    auto drawHpDigit = [&](int digit, float x, float y) {
        const float hw = 0.011f;
        const float hh = 0.003f;
        const float vx = 0.013f;
        const float vy = 0.010f;
        const float vw = 0.003f;
        const float vh = 0.009f;

        const bool* s = digits[digit];

        if (s[0]) drawHpRect(x,      y + 0.020f, hw, hh);
        if (s[1]) drawHpRect(x + vx, y + vy,     vw, vh);
        if (s[2]) drawHpRect(x + vx, y - vy,     vw, vh);
        if (s[3]) drawHpRect(x,      y - 0.020f, hw, hh);
        if (s[4]) drawHpRect(x - vx, y - vy,     vw, vh);
        if (s[5]) drawHpRect(x - vx, y + vy,     vw, vh);
        if (s[6]) drawHpRect(x,      y,          hw, hh);
    };

    const int hp = static_cast<int>(
        glm::clamp(health, 0.0f, 100.0f)
    );

    const std::string hpText = std::to_string(hp);
    const float hpY = barCenterY;
    const float hpStartX = -0.5f;
    const float hpSpacing = 0.036f;

    for (size_t i = 0; i < hpText.size(); ++i) {
        drawHpDigit(
            hpText[i] - '0',
            hpStartX + static_cast<float>(i) * hpSpacing,
            hpY
        );
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void OpenGLEngine::drawEnemyModel(
    const std::string& objectName,
    const glm::vec3& position,
    float yaw,
    float animPhase,
    const glm::vec4& color,
    const Camera& camera
) {
    Model* model = nullptr;
    float modelScale = 0.65f;

    if (objectName == "ENEMY_GRUNT") {
        model = &enemyGruntModel_;
        modelScale = 0.65f;
    } else if (objectName == "ENEMY_RUNNER") {
        model = &enemyRunnerModel_;
        modelScale = 0.75f;
    } else if (objectName == "ENEMY_TANK") {
        model = &enemyTankModel_;
        modelScale = 0.52f;
    }

    if (!model || model->vao == 0 || model->indexCount <= 0) return;

    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    if (w <= 0 || h <= 0) return;

    const glm::mat4 view = camera.view();
    const glm::mat4 vp = camera.projection(
        static_cast<float>(w) / static_cast<float>(h)
    ) * view;

    glUseProgram(sceneShader_);
    glUniformMatrix4fv(
        glGetUniformLocation(sceneShader_, "uVP"),
        1, GL_FALSE, glm::value_ptr(vp)
    );
    glUniformMatrix4fv(
        glGetUniformLocation(sceneShader_, "uView"),
        1, GL_FALSE, glm::value_ptr(view)
    );

    const glm::vec3 scale(modelScale);
    // Enemy positions are stored at the old cube center (Y = 0.5).
    // The OBJ meshes are authored with their feet at Y = 0.
    const glm::vec3 offset = position - glm::vec3(0.0f, 0.5f, 0.0f);
    glUniform3fv(
        glGetUniformLocation(sceneShader_, "uOffset"),
        1, glm::value_ptr(offset)
    );
    glUniform3fv(
        glGetUniformLocation(sceneShader_, "uScale"),
        1, glm::value_ptr(scale)
    );
    glUniform4fv(
        glGetUniformLocation(sceneShader_, "uColor"),
        1, glm::value_ptr(color)
    );
    glUniform1f(
        glGetUniformLocation(sceneShader_, "uUseVertexMaterial"), 0.0f
    );
    glUniform1f(
        glGetUniformLocation(sceneShader_, "uUseSolidColor"), 2.0f
    );
    glUniform1f(
        glGetUniformLocation(sceneShader_, "uUseModelMatrix"), 0.0f
    );
    glUniform1f(
        glGetUniformLocation(sceneShader_, "uModelYaw"), yaw
    );
    glUniform1f(
        glGetUniformLocation(sceneShader_, "uAnimPhase"), animPhase
    );

    
    glUniform3f(glGetUniformLocation(sceneShader_, "uSunDir"), 0.45f, 0.80f, 0.38f);
    glUniform3f(glGetUniformLocation(sceneShader_, "uSunColor"), 1.0f, 0.96f, 0.90f);
    glBindVertexArray(model->vao);
    glDrawElements(
        GL_TRIANGLES, model->indexCount, GL_UNSIGNED_INT, nullptr
    );
    glBindVertexArray(0);
}

void OpenGLEngine::drawMenu() {
    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    if (w <= 0 || h <= 0) return;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(menuShader_);

    // Proporcje względem okna GLFW (NDC); halfSize.x korygowany pod aspect,
    // żeby przyciski wyglądały tak samo na laptopie i szerokim monitorze.
    const float aspect = float(w) / float(h);
    const float refAspect = 16.0f / 9.0f;
    const float xScale = refAspect / aspect;

    // Rysowanie tła (pełny ekran w NDC)
    if (menuBgTex_) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, menuBgTex_);
        glUniform1i(glGetUniformLocation(menuShader_, "uTexture"), 0);
        glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 1.0f);
        glUniform2f(glGetUniformLocation(menuShader_, "uCenter"), 0.0f, 0.0f);
        glUniform2f(glGetUniformLocation(menuShader_, "uHalfSize"), 1.0f, 1.0f);
        glBindVertexArray(quadVAO_);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    } else {
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    for (const auto& btn : menuButtons_) {
        if (btn.textureID != 0) {
            // Rysowanie z teksturą
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, btn.textureID);
            glUniform1i(glGetUniformLocation(menuShader_, "uTexture"), 0);
            glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 1.0f);
        } else {
            // Rysowanie z kolorem
            glUniform1f(glGetUniformLocation(menuShader_, "uUseTex"), 0.0f);
            glUniform4fv(glGetUniformLocation(menuShader_, "uColor"), 1, glm::value_ptr(btn.color));
        }
        
        // Ustawiamy pozycję i rozmiar
        glUniform2f(glGetUniformLocation(menuShader_, "uCenter"), btn.center.x * xScale, btn.center.y);
        glUniform2f(glGetUniformLocation(menuShader_, "uHalfSize"), btn.halfSize.x * xScale, btn.halfSize.y);
        
        glBindVertexArray(quadVAO_);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void OpenGLEngine::loadMenu(const std::string& path) {
    for (auto& button : menuButtons_) {
        if (button.textureID != 0) {
            const GLuint texture = static_cast<GLuint>(button.textureID);
            glDeleteTextures(1, &texture);
            button.textureID = 0;
        }
    }
    menuButtons_.clear();
    std::ifstream file(path);
    if (!file) return;
    
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string type;
        ss >> type;

        if (type == "background") {
            std::string texPath;
            ss >> texPath;
            std::filesystem::path p(path);
            std::string fullPath = (p.parent_path() / texPath).string();
            Image bg = loadImageRGBA(fullPath);
            if (!bg.rgba.empty()) {
                if (menuBgTex_) glDeleteTextures(1, &menuBgTex_);
                menuBgTex_ = makeTexture(bg);
            }
        } else if (type == "button") {
            MenuButton btn;
            std::string quotedText;
            ss >> quotedText;
            
            if (!quotedText.empty() && quotedText.front() == '"') {
                while (quotedText.back() != '"' && !ss.eof()) {
                    std::string part;
                    ss >> part;
                    quotedText += " " + part;
                }
                btn.text = quotedText.substr(1, quotedText.length() - (quotedText.length() > 1 ? 2 : 1));
            } else {
                btn.text = quotedText;
            }

            // Wczytujemy współrzędne
            ss >> btn.center.x >> btn.center.y >> btn.halfSize.x >> btn.halfSize.y;

            // TERAZ deklarujemy i wczytujemy resztę linii
            std::string rest;
            std::getline(ss, rest);

            // Teraz parsujemy akcję
            if (rest.find("action:new_game") != std::string::npos) btn.action = "new_game";
            else if (rest.find("action:quit") != std::string::npos) btn.action = "quit";

            // Teraz parsujemy kolor
            if (rest.find("color:") != std::string::npos) {
                size_t cpos = rest.find("color:") + 6;
                std::istringstream css(rest.substr(cpos));
                css >> btn.color.r >> btn.color.g >> btn.color.b >> btn.color.a;
            } else {
                btn.color = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
            }

            // TERAZ parsujemy teksturę (kolejność nie ma znaczenia, byle po deklaracji rest)
            if (rest.find("texture:") != std::string::npos) {
                size_t tpos = rest.find("texture:") + 8;
                std::string texPath = rest.substr(tpos);
                while (!texPath.empty() && (texPath.back() == ' ' || texPath.back() == '\r')) texPath.pop_back();
                
                std::filesystem::path p(path);
                std::string fullPath = (p.parent_path() / texPath).string();
                Image texImg = loadImageRGBA(fullPath);
                if (!texImg.rgba.empty()) {
                    btn.textureID = makeTexture(texImg);
                }
            }

            menuButtons_.push_back(btn);
        }
    }
}

bool OpenGLEngine::shouldClose() const {
    return glfwWindowShouldClose(window_);
}
