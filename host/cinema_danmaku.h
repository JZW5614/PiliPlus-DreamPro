// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Like ABPlayer's arc placement, project a world-space surface into each eye.
// Intersect the complete cylinder so scrolling can continue around the viewer.
constexpr char danmakuFragment[] = R"(#version 300 es
precision highp float;
in vec2 uv;
out vec4 color;
uniform sampler2D uPage;
uniform vec3 uOrigin;
uniform mat3 uEyeToRoom;
uniform vec4 uFov;
uniform vec4 uSourceRect;
uniform float uBandHeight;

void main() {
    const float radius = 2.55;
    const float turn = 6.28318530718;
    vec3 ray = normalize(uEyeToRoom * vec3(mix(uFov.xz, uFov.yw, uv), -1.0));
    float a = dot(ray.xz, ray.xz);
    if (a < 1e-5) discard;
    float b = dot(uOrigin.xz, ray.xz);
    float c = dot(uOrigin.xz, uOrigin.xz) - radius * radius;
    float discriminant = b * b - a * c;
    if (discriminant <= 0.0) discard;
    float root = sqrt(discriminant);
    float t = (-b + root) / a;
    if (t <= 0.0) discard;
    vec3 p = uOrigin + ray * t;
    vec2 strip = vec2(atan(p.x, -p.z) / turn + 0.5, (p.y - 0.14) / uBandHeight);
    if (strip.y < 0.0 || strip.y > 1.0) discard;
    vec2 margin = 0.5 / vec2(textureSize(uPage, 0));
    vec2 pos = clamp(uSourceRect.xy + strip * uSourceRect.zw,
                     uSourceRect.xy + margin, uSourceRect.xy + uSourceRect.zw - margin);
    vec3 rgb = texture(uPage, pos).rgb;
    float alpha = max(rgb.r, max(rgb.g, rgb.b));
    // Taper only at the rear where the scroll band wraps.
    float edge = smoothstep(0.0, 0.025, min(strip.x, 1.0 - strip.x));
    color = vec4(rgb, sqrt(alpha)) * edge;
}
)";
