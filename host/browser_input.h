// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "projection_geometry.h"
#include <algorithm>
#include <cmath>

namespace browser_input {
struct Hit {
    float u = -1, v = -1, depth = 0;
    constexpr bool inside() const { return u >= 0 && u <= 1 && v >= 0 && v <= 1; }
};

constexpr Hit panelHit(XrPosef panel, float width, float height, XrPosef aim) {
    using namespace browser_geometry;
    const V origin = inEye(panel, aim.position);
    const auto q = panel.orientation;
    const V worldDirection = rotate(aim.orientation, {0, 0, -1});
    const V direction = rotate({-q.x, -q.y, -q.z, q.w}, worldDirection);
    // A panel faces local +Z. Reject grazing / rear hits, including NaNs.
    if (!(origin.z > 0 && direction.z < -0.001f && width > 0 && height > 0)) return {};
    const float distance = -origin.z / direction.z;
    if (!(distance > 0 && distance < 20.0f)) return {};
    const V p = add(origin, mul(direction, distance));
    // Touch has a top-left origin. The GL panel shader uses a bottom-left origin.
    return {0.5f + p.x / width, 0.5f - p.y / height, distance};
}

struct PanelHit {
    Hit local;
    int panel = -1;
    constexpr Hit atlas(const browser_geometry::Panel& source, int w, int h) const {
        return {source.atlasU(local.u, w), source.atlasV(local.v, h), local.depth};
    }
};

constexpr float cinemaCornerRadius = 105;
constexpr float dockPaddingX = 30, dockPaddingY = 15;

constexpr bool withinRoundedPanel(Hit hit, browser_geometry::Panel panel, float xPad, float yPad) {
    if (!hit.inside()) return false;
    const float x = xPad - std::min(hit.u, 1 - hit.u) * panel.columns;
    const float y = yPad - std::min(hit.v, 1 - hit.v) * panel.rows;
    if (x >= 0 || y >= 0) return false;
    const float dx = std::max(x + cinemaCornerRadius, 0.0f);
    const float dy = std::max(y + cinemaCornerRadius, 0.0f);
    return dx * dx + dy * dy < cinemaCornerRadius * cinemaCornerRadius;
}

constexpr PanelHit cinemaHit(browser_geometry::Panel main, browser_geometry::Panel dock,
                             bool showDock, XrPosef aim, bool roundPicker = false) {
    const auto screen = panelHit(main.pose, main.width, main.height, aim);
    const bool hitsScreen = screen.inside() && (!roundPicker || withinRoundedPanel(screen, main, 0, 0));
    if (showDock) {
        const auto menu = panelHit(dock.pose, dock.width, dock.height, aim);
        if (withinRoundedPanel(menu, dock, dockPaddingX, dockPaddingY) &&
                (!hitsScreen || menu.depth < screen.depth)) return {menu, 1};
    }
    return hitsScreen ? PanelHit{screen, 0} : PanelHit{};
}

enum class CinemaMode { Browse = 0, Playback = 1, Picker = 3 };

struct CinemaVisibility {
    static constexpr int idleMs = 2000;
    static constexpr int introMs = 3000;
    CinemaMode mode = CinemaMode::Browse;
    bool page = true, dock = false, insideDock = false;
    long long lastActivity = 0;
    bool awaitingIntro = false;
    long long introUntil = 0;

    constexpr void update(CinemaMode next, bool aimValid, bool overDock, bool active, long long now) {
        if (mode != next) {
            mode = next;
            page = true;
            dock = mode == CinemaMode::Picker || mode == CinemaMode::Playback;
            insideDock = false;
            lastActivity = now;
            awaitingIntro = dock;
            introUntil = 0;
        }
        if (mode == CinemaMode::Browse || !page) return;
        if (dock && (active || overDock || insideDock)) lastActivity = now;
        if (dock && !awaitingIntro && now >= introUntil && now - lastActivity >= idleMs) dock = false;
        if (aimValid) {
            if (overDock && !insideDock && !dock) showDock(now);
        }
        insideDock = overDock;
    }

    constexpr bool onDockPresented(long long now, bool outputReady = true) {
        if (!awaitingIntro || !outputReady) return false;
        awaitingIntro = false;
        introUntil = now + introMs;
        return true;
    }

    constexpr void showDock(long long now) {
        dock = true;
        lastActivity = now;
    }

    constexpr void togglePicker(long long now) {
        page = !page;
        if (page) showDock(now);
        else {
            dock = false;
            awaitingIntro = false;
            introUntil = 0;
        }
    }
};

enum class GrabEvent { None, Start, Move, End };
struct GrabGate {
    enum class State { WaitRelease, Ready, Held } state = State::WaitRelease;
    constexpr GrabEvent step(bool usable, float grip, bool hit) {
        if (!usable || grip <= 0.20f) {
            const bool ended = state == State::Held;
            state = usable ? State::Ready : State::WaitRelease;
            return ended ? GrabEvent::End : GrabEvent::None;
        }
        if (state == State::Held) return GrabEvent::Move;
        if (state == State::Ready && grip >= 0.35f) {
            state = hit ? State::Held : State::WaitRelease;
            if (hit) return GrabEvent::Start;
        }
        return GrabEvent::None;
    }
    constexpr bool held() const { return state == State::Held; }
    constexpr bool blocksPage() const { return state != State::Ready; }
};

enum class StickMode { Off, Wheel, Resize };
struct StickGate {
    StickMode mode = StickMode::Off;
    bool armed = false;
    constexpr float step(StickMode next, float y) {
        if (mode != next) armed = false;
        mode = next;
        if (mode == StickMode::Off) return 0;
        constexpr float deadZone = 0.23f;
        if (y >= -deadZone && y <= deadZone) {
            armed = true;
            return 0;
        }
        if (!armed) return 0;
        y = std::clamp(y, -1.0f, 1.0f);
        return (y > 0 ? y - deadZone : y + deadZone) / (1 - deadZone);
    }
};

struct SeekFlick {
    bool armed = false;
    static constexpr float magnitude(float value) { return value < 0 ? -value : value; }
    constexpr int step(bool usable, float x, float y) {
        if (!usable) armed = false;
        else if (magnitude(x) <= 0.25f && magnitude(y) <= 0.25f) armed = true;
        else if (armed && magnitude(x) >= 0.57f && magnitude(x) > magnitude(y) * 1.2f) {
            armed = false;
            return x > 0 ? 1 : -1;
        }
        return 0;
    }
};

constexpr bool testSeekFlick() {
    SeekFlick gate;
    return gate.step(true, 1, 0) == 0 && gate.step(true, 0, 0) == 0 &&
           gate.step(true, 0.5f, 0) == 0 && gate.step(true, 0.7f, 0.7f) == 0 &&
           gate.step(true, 0.7f, 0.1f) == 1 && gate.step(true, 1, 0) == 0 &&
           gate.step(true, -1, 0) == 0 && gate.step(true, 0, 0) == 0 &&
           gate.step(true, -0.8f, 0.1f) == -1 && gate.step(true, 0, 0) == 0 &&
           gate.step(false, 0, 0) == 0 && gate.step(true, 0.8f, 0) == 0;
}
static_assert(testSeekFlick());

struct SpeedBoost {
    bool held = false, armed = false;

    constexpr bool step(bool usable, float x, float y) {
        const bool wasHeld = held;
        if (!usable) {
            held = armed = false;
        } else if (held) {
            if (y <= 0.45f) held = false;
        } else if (SeekFlick::magnitude(x) <= 0.25f && SeekFlick::magnitude(y) <= 0.25f) {
            armed = true;
        } else if (armed && y >= 0.65f && y > SeekFlick::magnitude(x) * 1.2f) {
            held = true;
            armed = false;
        }
        return wasHeld != held;
    }
};

constexpr bool testSpeedBoost() {
    SpeedBoost boost;
    return !boost.step(true, 0, 1) && !boost.step(true, 0, 0) &&
           !boost.step(true, 0.8f, 0.7f) && !boost.step(true, 0, -1) &&
           boost.step(true, 0, 0.7f) && boost.held &&
           !boost.step(true, 0, 0.5f) && boost.held &&
           boost.step(true, 0, 0.4f) && !boost.held &&
           !boost.step(true, 0, 0.8f) && !boost.step(true, 0, 0) &&
           boost.step(true, 0, 1) && boost.held &&
           boost.step(false, 0, 0) && !boost.held &&
           !boost.step(true, 0, 1);
}
static_assert(testSpeedBoost());

constexpr float resized(float scale, float stick, float seconds) {
    return std::clamp(scale * (1 + 0.75f * stick * std::clamp(seconds, 0.0f, 0.05f)), 0.65f, 1.60f);
}

constexpr XrVector3f pointOnRay(XrPosef aim, float depth) {
    using namespace browser_geometry;
    return add(aim.position, rotate(aim.orientation, {0, 0, -depth}));
}

struct PanelOrbit {
    XrVector3f viewer{};
    float radius = 0, yaw = 0, pitch = 0;

    bool begin(XrVector3f eye, XrVector3f center) {
        using namespace browser_geometry;
        const V inward = sub(eye, center);
        const float horizontal = std::hypot(inward.x, inward.z);
        radius = std::hypot(horizontal, inward.y);
        if (!std::isfinite(radius) || radius < 0.10f) return false;
        viewer = eye;
        yaw = std::atan2(inward.x, inward.z);
        pitch = std::atan2(-inward.y, horizontal);
        return true;
    }

    void move(XrVector3f delta, XrPosef& pose) const {
        using namespace browser_geometry;
        const auto dot = [](V a, V b) { return a.x*b.x + a.y*b.y + a.z*b.z; };
        const auto orientation = [](float azimuth, float elevation) {
            const float sy = std::sin(azimuth / 2), cy = std::cos(azimuth / 2);
            const float sp = std::sin(elevation / 2), cp = std::cos(elevation / 2);
            return XrQuaternionf{cy*sp, sy*cp, -sy*sp, cy*cp};
        };
        const auto initial = orientation(yaw, pitch);
        // Map the controller's lateral and vertical movement onto the sphere.
        const float azimuth = yaw - dot(delta, rotate(initial, {1, 0, 0})) / radius;
        const float elevation = pitch + dot(delta, rotate(initial, {0, 1, 0})) / radius;
        if (!std::isfinite(azimuth) || !std::isfinite(elevation)) return;
        constexpr float pitchLimit = 1.309f; // 75 degrees, keeping the panel upright near the poles.
        const auto facing = orientation(azimuth, std::clamp(elevation,
            std::min(-pitchLimit, pitch), std::max(pitchLimit, pitch)));
        pose = {facing, add(viewer, rotate(facing, {0, 0, -radius}))};
    }
};

enum class Touch { None = -1, Down = 0, Up = 1, Move = 2, Cancel = 3 };

struct TouchMotion {
    static constexpr float slopPixels = 44.0f;
    Hit origin;
    bool moving = false;

    constexpr Hit sample(Hit live, bool onPanel, bool held, int width, int height) {
        if (!moving && live.depth > 0) {
            const float dx = (live.u - origin.u) * width;
            const float dy = (live.v - origin.v) * height;
            if (dx * dx + dy * dy <= slopPixels * slopPixels) return origin;
            // A release-only jump does not start a drag.
            if (onPanel && !held) return origin;
            moving = onPanel;
        }
        return onPanel ? live : Hit{};
    }
};

struct Gesture {
    enum class State { WaitRelease, Ready, Dragging } state = State::WaitRelease;
    constexpr Touch step(bool usable, float strength, Hit hit) {
        if (!usable) {
            const bool wasDragging = state == State::Dragging;
            state = State::WaitRelease;
            return wasDragging ? Touch::Cancel : Touch::None;
        }
        if (state == State::Dragging) {
            if (!hit.inside()) {
                state = strength <= 0.20f ? State::Ready : State::WaitRelease;
                return Touch::Cancel;
            }
            if (strength > 0.20f) return Touch::Move;
            state = State::Ready;
            return Touch::Up;
        }
        if (strength <= 0.20f) state = State::Ready;
        if (state == State::Ready && strength >= 0.35f) {
            state = hit.inside() ? State::Dragging : State::WaitRelease;
            if (state == State::Dragging) return Touch::Down;
        }
        return Touch::None;
    }
};

struct BackPress {
    bool armed = false;
    constexpr bool step(bool usable, bool down) {
        const bool pressed = usable && armed && down;
        armed = usable && !down;
        return pressed;
    }
};

constexpr bool testBackPress() {
    BackPress b;
    return !b.step(true, true) && !b.step(true, false) && b.step(true, true) &&
           !b.step(true, true) && !b.step(false, true) && !b.step(true, true) &&
           !b.step(true, false) && b.step(true, true);
}
static_assert(testBackPress());

struct TriggerWake {
    bool armed = false, consumesPress = false;
    constexpr bool step(bool usable, bool hidden, float trigger) {
        if (!usable || trigger <= 0.20f) {
            armed = usable;
            consumesPress = false;
        } else if (armed && trigger >= 0.35f) {
            armed = false;
            consumesPress = hidden;
            return hidden;
        }
        return false;
    }
};

constexpr bool testTriggerWake() {
    TriggerWake wake;
    return !wake.step(true, true, 0.8f) && !wake.step(true, true, 0.0f) &&
           wake.step(true, true, 0.8f) && wake.consumesPress &&
           !wake.step(true, false, 0.6f) && wake.consumesPress &&
           !wake.step(true, false, 0.0f) && !wake.consumesPress &&
           !wake.step(true, false, 0.7f) && !wake.step(true, true, 0.8f) &&
           !wake.step(false, true, 0.8f) && !wake.step(true, true, 0.8f) &&
           !wake.step(true, true, 0.0f) && wake.step(true, true, 0.8f);
}
static_assert(testTriggerWake());

constexpr bool movedPixel(Hit from, Hit to, int width, int height) {
    const float dx = (to.u - from.u) * width, dy = (to.v - from.v) * height;
    return dx >= 1 || dx <= -1 || dy >= 1 || dy <= -1;
}
static_assert(!movedPixel({0.5f, 0.5f}, {0.5f, 0.5f}, 3664, 1920));
static_assert(movedPixel({0.5f, 0.5f}, {0.5f, 0.49f}, 3664, 1920));

constexpr XrQuaternionf identity{0, 0, 0, 1};
constexpr XrPosef frontPanel{identity, {0, 0, -2}};
static_assert(panelHit(frontPanel, 2, 1, {identity, {0, 0, 0}}).u == 0.5f);
static_assert(panelHit(frontPanel, 2, 1, {identity, {-1, 0.5f, 0}}).v == 0);
static_assert(panelHit(frontPanel, 2, 1, {identity, {1, -0.5f, 0}}).v == 1);
static_assert(!panelHit(frontPanel, 2, 1, {{0, 1, 0, 0}, {0, 0, 0}}).inside());
static_assert(!panelHit(frontPanel, 2, 1, {identity, {0, 0, -3}}).inside());
static_assert(!panelHit(frontPanel, 2, 1, {identity, {1.1f, 0, 0}}).inside());
constexpr XrQuaternionf reversed{0, 1, 0, 0};
static_assert(panelHit({reversed, {0, 0, 2}}, 2, 1, {reversed, {1, 0, 0}}).u == 0);
static_assert(panelHit(frontPanel, 2, 1, {identity, {0, 0, 0}}).depth == 2.0f);
constexpr auto testMain = browser_geometry::mainPanel(frontPanel, 2, 1, 3664, 1920);
constexpr auto testDock = browser_geometry::dockPanel(testMain);
static_assert(cinemaHit(testMain, testDock, true, {identity, {0, -0.52f, 0}}).panel == -1);
static_assert(cinemaHit(testMain, testDock, false, {identity, {0, -0.65f, 0}}).panel == -1);
static_assert(cinemaHit(testMain, testDock, true, {identity, {0.95f, -0.65f, 0}}).panel == -1);
constexpr bool panelRoundTrip(browser_geometry::Panel main, int index, float u, float v) {
    using namespace browser_geometry;
    const auto dock = dockPanel(main);
    const auto panel = index == 0 ? main : dock;
    const auto target = panel.point(u, v);
    const auto aim = XrPosef{main.pose.orientation, add(target, rotate(main.pose.orientation, {0, 0, 1.5f}))};
    const auto hit = cinemaHit(main, dock, true, aim);
    const auto close = [](float a, float b) { return a - b < 0.00001f && b - a < 0.00001f; };
    constexpr int atlasHeight = 1920 + cinemaAtlasRows;
    const auto uv = hit.atlas(panel, 3664, atlasHeight);
    const auto end = pointOnRay(aim, hit.local.depth);
    return hit.panel == index && close(hit.local.u, u) && close(hit.local.v, v) &&
           close(end.x, target.x) && close(end.y, target.y) && close(end.z, target.z) &&
           close(uv.u, (index == 0 ? 3664 * u : 332 + 3000 * u) / 3664) &&
           close(uv.v, (index == 0 ? 1920 * v : 1992 + 480 * v) / atlasHeight);
}
static_assert(panelRoundTrip(testMain, 0, 0.63f, 0.75f));
static_assert(panelRoundTrip(testMain, 1, 0.22f, 0.35f));
constexpr auto tiltedMain = browser_geometry::mainPanel({{0.5f, 0.5f, 0.5f, 0.5f}, {1, -0.3f, -2}}, 2.4f, 1.26f, 3664, 1920);
static_assert(panelRoundTrip(tiltedMain, 0, 0.09f, 0.82f));
static_assert(panelRoundTrip(tiltedMain, 1, 0.82f, 0.09f));
static_assert(pointOnRay({identity, {0.5f, 0, 0}}, 2).x == 0.5f);
static_assert(resized(1, 1, 0.01f) > 1 && resized(1, -1, 0.01f) < 1);
static_assert(resized(1.60f, 1, 0.05f) == 1.60f && resized(0.65f, -1, 0.05f) == 0.65f);

constexpr bool testModes() {
    GrabGate grip;
    StickGate stick;
    using E = GrabEvent;
    using M = StickMode;
    return grip.step(true, 0.7f, true) == E::None && grip.blocksPage() &&
           grip.step(true, 0, true) == E::None && !grip.blocksPage() &&
           grip.step(true, 0.7f, false) == E::None && grip.blocksPage() &&
           grip.step(true, 0.7f, true) == E::None &&
           grip.step(true, 0, true) == E::None &&
           grip.step(true, 0.7f, true) == E::Start && grip.blocksPage() &&
           grip.step(true, 0.7f, false) == E::Move &&
           grip.step(false, 0, true) == E::End &&
           grip.step(true, 0.7f, true) == E::None &&
           stick.step(M::Wheel, 0) == 0 && stick.step(M::Wheel, 1) == 1 &&
           stick.step(M::Resize, 1) == 0 && stick.step(M::Resize, 0.15f) == 0 &&
           stick.step(M::Resize, -1) == -1 && stick.step(M::Wheel, -1) == 0 &&
           stick.step(M::Off, 0) == 0 && stick.step(M::Wheel, 1) == 0;
}
static_assert(testModes());

constexpr bool testGesture() {
    Gesture g;
    const Hit center{0.5f, 0.5f}, outside{};
    return g.step(true, 0.7f, center) == Touch::None &&
           g.step(true, 0, center) == Touch::None &&
           g.step(true, 0.35f, center) == Touch::Down &&
           g.step(true, 0.30f, center) == Touch::Move &&
           g.step(true, 0.20f, center) == Touch::Up &&
           g.step(true, 0.6f, center) == Touch::Down &&
           g.step(false, 0, center) == Touch::Cancel &&
           g.step(false, 0, center) == Touch::None &&
           g.step(true, 0.6f, center) == Touch::None &&
           g.step(true, 0, center) == Touch::None &&
           g.step(true, 0.6f, outside) == Touch::None &&
           g.step(true, 0.6f, center) == Touch::None &&
           g.step(true, 0, center) == Touch::None &&
           g.step(true, 0.6f, center) == Touch::Down &&
           g.step(true, 0.6f, outside) == Touch::Cancel;
}
static_assert(testGesture());
} // namespace browser_input
