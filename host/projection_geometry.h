// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <openxr/openxr.h>

namespace browser_geometry {
using V = XrVector3f;
constexpr V add(V a, V b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
constexpr V sub(V a, V b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
constexpr V mul(V v, float s) { return {v.x*s, v.y*s, v.z*s}; }
constexpr V cross(V a, V b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
constexpr V rotate(XrQuaternionf q, V v) {
    const V axis{q.x, q.y, q.z}, twiceCross = mul(cross(axis, v), 2);
    return add(add(v, mul(twiceCross, q.w)), cross(axis, twiceCross));
}
constexpr V inEye(XrPosef eye, V local) {
    const auto q = eye.orientation;
    return rotate({-q.x, -q.y, -q.z, q.w}, sub(local, eye.position));
}
constexpr int cinemaGapRows = 72;
constexpr int cinemaDockRows = 480;
constexpr int cinemaDockColumns = 3000;
constexpr int cinemaDanmakuRows = 480;
constexpr int cinemaDanmakuOffset = cinemaGapRows + cinemaDockRows;
constexpr int cinemaAtlasRows = cinemaDanmakuOffset + cinemaDanmakuRows;
// Panel and atlas coordinates both have a top-left origin.
struct Panel {
    XrPosef pose;
    float width, height;
    int x, y, columns, rows;
    constexpr V point(float u, float v) const {
        return add(pose.position, rotate(pose.orientation, {(u - 0.5f) * width, (0.5f - v) * height, 0}));
    }
    constexpr float atlasU(float u, int w) const { return (x + u * columns) / w; }
    constexpr float atlasV(float v, int h) const { return (y + v * rows) / h; }
};
constexpr Panel mainPanel(XrPosef pose, float width, float height, int columns, int rows) {
    return {pose, width, height, 0, 0, columns, rows};
}
constexpr Panel fittedPanel(Panel main, int left, int top, int right, int bottom) {
    if (left < 0 || top < 0 || right > main.columns || bottom > main.rows ||
        left >= right || top >= bottom) return main;
    main.pose.position = main.point(float(left + right) / (2 * main.columns),
                                    float(top + bottom) / (2 * main.rows));
    main.width *= float(right - left) / main.columns;
    main.height *= float(bottom - top) / main.rows;
    main.x += left;
    main.y += top;
    main.columns = right - left;
    main.rows = bottom - top;
    return main;
}
constexpr Panel dockPanel(Panel main) {
    const float metersPerRow = main.height / main.rows;
    const float height = metersPerRow * cinemaDockRows;
    const float offset = main.height / 2 + cinemaGapRows * metersPerRow + height / 2;
    const int columns = main.columns < cinemaDockColumns ? main.columns : cinemaDockColumns;
    return {{main.pose.orientation, add(main.pose.position, rotate(main.pose.orientation, {0, -offset, 0}))},
            main.width * columns / main.columns, height,
            (main.columns - columns) / 2, main.rows + cinemaGapRows, columns, cinemaDockRows};
}
constexpr Panel dockBelowVideo(Panel full, Panel video) {
    auto dock = dockPanel(full);
    const float lift = full.height * (full.rows - video.y - video.rows) / full.rows;
    dock.pose.position = add(dock.pose.position, rotate(full.pose.orientation, {0, lift, 0}));
    return dock;
}
constexpr Panel danmakuStrip(int atlasWidth, int pageRows) {
    return {{}, 0, 0, 0, pageRows + cinemaDanmakuOffset, atlasWidth, cinemaDanmakuRows};
}
constexpr Panel videoEyeRegion(Panel video, int stereo, int eye) {
    if (stereo == 2) {
        const int fullRows = video.rows;
        video.rows /= 2;
        if (eye == 1) video.y += fullRows - video.rows;
    } else if (stereo == 1 || stereo == 3) {
        const int fullColumns = video.columns;
        video.columns /= 2;
        if (eye == (stereo == 3 ? 0 : 1)) video.x += fullColumns - video.columns;
    }
    return video;
}
struct Clip { float x, y, z, w; };
constexpr Clip project(V v, float l, float r, float d, float u) {
    // OpenXR views face -Z; asymmetric FOV offset belongs in clip space.
    constexpr float n = 0.05f, f = 100.0f;
    return {(2*v.x + (r+l)*v.z)/(r-l), (2*v.y + (u+d)*v.z)/(u-d),
            (-(f+n)*v.z - 2*f*n)/(f-n), -v.z};
}
static_assert(project({-1, -2, -2}, -0.5f, 1, -1, 0.5f).x == -2);
static_assert(project({2, 1, -2}, -0.5f, 1, -1, 0.5f).y == 2);
static_assert(project({2, 1, -2}, -0.5f, 1, -1, 0.5f).x == 2);
static_assert(inEye({{0.5f, 0.5f, 0.5f, 0.5f}, {0, 1, 0}}, {-2, 1, 0}).z == -2);
static_assert(inEye({{0, 0, 0, 1}, {-0.03f, 0, 0}}, {0, 0, -2}).x > 0);
static_assert(inEye({{0, 0, 0, 1}, {+0.03f, 0, 0}}, {0, 0, -2}).x < 0);
} // namespace browser_geometry
