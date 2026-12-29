// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

constexpr char panoramaFragment[] = R"(#version 300 es
precision highp float;
in vec2 uv;
out vec4 color;
uniform sampler2D uPage;
uniform mat3 uEyeToScreen;
uniform vec4 uFov;
uniform vec4 uEyeRect;
uniform int uProjection;

void main() {
    const float pi = 3.14159265359;
    vec3 ray = normalize(uEyeToScreen * vec3(mix(uFov.xz, uFov.yw, uv), -1.0));
    float yaw = atan(ray.x, -ray.z);
    if (uProjection != 2 && abs(yaw) >= pi * 0.5) {
        color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec2 videoUV = vec2(yaw / (uProjection == 2 ? 2.0 * pi : pi) + 0.5,
                        asin(clamp(ray.y, -1.0, 1.0)) / pi + 0.5);
    if (uProjection == 3) {
        float angle = acos(clamp(-ray.z, 0.0, 1.0));
        videoUV = vec2(0.5) + ray.xy * (angle / (pi * max(length(ray.xy), 1e-6)));
    }
    vec2 halfTexel = 0.5 / vec2(textureSize(uPage, 0));
    vec2 sampleUV = clamp(uEyeRect.xy + videoUV * uEyeRect.zw,
                          uEyeRect.xy + halfTexel, uEyeRect.xy + uEyeRect.zw - halfTexel);
    color = vec4(texture(uPage, sampleUV).rgb, 1.0);
}
)";
