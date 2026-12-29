// SPDX-License-Identifier: GPL-3.0-only
// GLES port of Lumi AmbientKawaseBlur.shader and AmbientEdgeGlow.shader.
#pragma once

constexpr char ambientSampleFragment[] = R"(#version 300 es
precision highp float;
in vec2 uv;
out vec4 color;
uniform sampler2D uInput;
uniform sampler2D uPrevious;
uniform vec4 uVideoRect;
uniform float uAspect;
uniform float uOffset;
uniform float uAlpha;
uniform float uMaxLumaDelta;
uniform int uPass;
uniform bool uReset;

vec3 extractEdge() {
    const float taps[4] = float[4](0.024, 0.064, 0.116, 0.176);
    const float weights[4] = float[4](0.28, 0.30, 0.24, 0.18);
    int row = int(uv.y * 4.0);
    vec3 edge = vec3(0);
    for (int i = 0; i < 4; ++i) {
        float x = taps[i] / max(uAspect, 1.0);
        float y = taps[i] * min(uAspect, 1.0);
        vec2 p;
        if (row == 0) p = vec2(uv.x, 1.0 - y);
        else if (row == 1) p = vec2(uv.x, y);
        else if (row == 2) p = vec2(x, uv.x);
        else p = vec2(1.0 - x, uv.x);
        edge += texture(uInput, uVideoRect.xy + p * uVideoRect.zw).rgb * weights[i];
    }
    return edge;
}

vec3 blurEdge() {
    const float weights[4] = float[4](0.24, 0.20, 0.12, 0.06);
    vec3 c = texture(uInput, uv).rgb * weights[0];
    for (int i = 1; i <= 3; ++i) {
        vec2 d = vec2(float(i) * uOffset / 64.0, 0.0);
        c += (texture(uInput, uv - d).rgb + texture(uInput, uv + d).rgb) * weights[i];
    }
    return c;
}

float peak(vec3 rgb) { return max(rgb.r, max(rgb.g, rgb.b)); }

vec3 smoothEdge() {
    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    const float maxPeak = 0.90;
    vec3 previous = uReset ? vec3(0) : texture(uPrevious, uv).rgb;
    vec3 blended = mix(previous, texture(uInput, uv).rgb, uAlpha);
    blended *= min(1.0, maxPeak / max(peak(blended), 1e-4));
    float before = dot(previous, weights);
    float after = dot(blended, weights);
    if (uMaxLumaDelta > 0.0 && abs(after - before) > uMaxLumaDelta) {
        float target = clamp(after, before - uMaxLumaDelta, before + uMaxLumaDelta);
        blended = after > 1e-4 ? blended * (target / after)
                               : previous * (target / max(before, 1e-4));
        if (peak(blended) > maxPeak) {
            float chroma = clamp((maxPeak - target) / max(peak(blended) - target, 1e-4), 0.0, 1.0);
            blended = mix(vec3(target), blended, chroma);
        }
    }
    return blended;
}

void main() {
    vec3 rgb = uPass == 0 ? extractEdge() : (uPass == 1 ? blurEdge() : smoothEdge());
    color = vec4(rgb, 1.0);
}
)";

constexpr char ambientGlowFragment[] = R"(#version 300 es
precision highp float;
in vec2 uv;
out vec4 color;
uniform sampler2D uNear;
uniform sampler2D uFar;
uniform vec3 uOrigin;
uniform mat3 uEyeToScreen;
uniform vec4 uFov;
uniform vec2 uScreenSize;
uniform bool uPassthrough;

vec3 edgeColors(sampler2D bands, vec2 p, vec2 halfSize, float avgMix) {
    vec2 lookup = clamp(p / (2.0 * halfSize) + 0.5, 0.0, 1.0);
    vec3 top = texture(bands, vec2(lookup.x, 0.125)).rgb;
    vec3 bottom = texture(bands, vec2(lookup.x, 0.375)).rgb;
    vec3 left = texture(bands, vec2(lookup.y, 0.625)).rgb;
    vec3 right = texture(bands, vec2(lookup.y, 0.875)).rgb;
    vec2 w = pow(max(abs(p) - halfSize + 0.24, 0.0) + 0.015, vec2(1.6));
    vec3 directional = mix(p.y > 0.0 ? top : bottom, p.x > 0.0 ? right : left,
                           w.x / (w.x + w.y));
    return mix(directional, (top + bottom + left + right) * 0.25, avgMix);
}

void main() {
    vec3 ray = normalize(uEyeToScreen * vec3(mix(uFov.xz, uFov.yw, uv), -1.0));
    if (ray.z >= -0.001) discard;
    vec2 p = (uOrigin.xy - uOrigin.z * ray.xy / ray.z) / min(uScreenSize.x, uScreenSize.y);
    vec2 halfSize = 0.5 * uScreenSize / min(uScreenSize.x, uScreenSize.y);
    vec2 q = abs(p) - halfSize;
    float dist = min(max(q.x, q.y), 0.0) + length(max(q, 0.0));
    if (dist < 0.0 || dist >= 1.2) discard;
    float outerFade = 1.0 - smoothstep(0.744, 1.2, dist);
    float nearW = 0.86 * exp2(-dist / 0.13) * outerFade;
    float farW = 0.60 * exp2(-dist / 0.40) * outerFade;
    float totalW = nearW + farW;
    vec3 near = edgeColors(uNear, p, halfSize, 0.12);
    vec3 far = edgeColors(uFar, p, halfSize, 0.38);
    vec3 rgb = (near * nearW + far * farW) / max(totalW, 1e-4);
    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    float visibility = smoothstep(0.015, 0.20, max(luma, max(rgb.r, max(rgb.g, rgb.b)) * 0.85));
    visibility *= outerFade;
    float mr = 1.0 - exp2(-2.1 * totalW);
    float strength = uPassthrough ? mr : min(1.0, totalW * 0.62);
    float alpha = uPassthrough ? mr : min(1.0, totalW * 0.56);
    color = vec4(clamp(rgb, 0.0, 1.0) * strength, alpha) * visibility;
}
)";
