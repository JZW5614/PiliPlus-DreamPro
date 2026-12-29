// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

constexpr char sceneVertex[] = R"(#version 300 es
out vec2 uv;
void main() {
    uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
})";

constexpr char sceneFragment[] = R"(#version 300 es
precision highp float;
in vec2 uv;
out vec4 color;
uniform vec3 uOrigin;
uniform mat3 uEyeToRoom;
uniform vec4 uFov;
uniform int uScene;

float wallHit(float origin, float ray, float lo, float hi) {
    if (abs(ray) < 1e-4) return 1e4;
    float hit = ((ray > 0.0 ? hi : lo) - origin) / ray;
    return hit > 0.0 ? hit : 1e4;
}

vec3 theater(vec3 ray) {
    vec3 distance = vec3(wallHit(uOrigin.x, ray.x, -4.2, 4.2),
                         wallHit(uOrigin.y, ray.y, -1.55, 2.1),
                         wallHit(uOrigin.z, ray.z, -6.5, 6.0));
    float t = min(distance.x, min(distance.y, distance.z));
    vec3 p = uOrigin + ray * t;
    float ambient = 0.75 + 0.25 * exp(-0.12 * dot(p.xz, p.xz));
    if (distance.y == t) {
        if (ray.y > 0.0) {
            float rows = 1.0 - smoothstep(0.07, 0.13, abs(fract(p.z * 0.63) - 0.5));
            float lights = rows * (1.0 - smoothstep(0.05, 0.13, abs(abs(p.x) - 2.8)));
            return vec3(0.012, 0.016, 0.021) + lights * vec3(0.21, 0.15, 0.08);
        }
        float aisle = 1.0 - smoothstep(0.01, 0.045, abs(abs(p.x) - 1.7));
        return (vec3(0.017, 0.018, 0.023) + aisle * vec3(0.09, 0.055, 0.027)) * ambient;
    }
    float ribs = smoothstep(0.39, 0.49, abs(fract((distance.x == t ? p.z : p.x) * 1.5) - 0.5));
    float trim = 1.0 - smoothstep(0.015, 0.055, abs(p.y + 0.94));
    return (vec3(0.028, 0.020, 0.027) * (1.0 - 0.35 * ribs)
            + trim * vec3(0.11, 0.06, 0.025)) * ambient;
}

float hash(vec2 cell) {
    vec3 p = fract(vec3(cell.xyx) * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

vec3 night(vec3 ray) {
    float horizon = exp(-5.5 * abs(ray.y));
    vec3 sky = mix(vec3(0.004, 0.008, 0.021), vec3(0.021, 0.044, 0.065), horizon);
    if (ray.y < -0.06) return sky * 0.42;
    vec2 sphere = vec2(atan(ray.z, ray.x) * 0.159155 + 0.5, asin(ray.y) * 0.31831 + 0.5);
    vec2 grid = sphere * vec2(640.0, 320.0);
    vec2 cell = floor(grid);
    float seed = hash(cell);
    vec2 center = 0.24 + 0.52 * vec2(hash(cell + 11.0), hash(cell + 19.0));
    float star = step(0.986, seed) * (1.0 - smoothstep(0.04, 0.24, length(fract(grid) - center)));
    return sky + vec3(0.62, 0.75, 1.0) * star * (0.35 + 0.45 * hash(cell + 47.0));
}

void main() {
    vec3 ray = normalize(uEyeToRoom * vec3(mix(uFov.xz, uFov.yw, uv), -1.0));
    color = vec4(uScene == 1 ? theater(ray) : night(ray), 1.0);
})";
