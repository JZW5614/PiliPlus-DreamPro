// SPDX-License-Identifier: AGPL-3.0-only
#include "browser_input.h"
#include <cassert>
#include <limits>

int main() {
    using namespace browser_input;
    using namespace browser_geometry;
    const V viewer{0.2f, 1.56f, 0.1f};
    const XrPosef start{identity, add(viewer, {0, 0, -2})};
    const auto near = [](V a, V b) {
        const V d = sub(a, b);
        return std::hypot(d.x, d.y, d.z) < 0.0001f;
    };
    PanelOrbit orbit;
    assert(orbit.begin(viewer, start.position));

    XrPosef panel = start;
    orbit.move({0, 0, 0.8f}, panel);
    assert(near(panel.position, start.position));

    for (const V delta : {V{1, 0, 0}, V{0, 0.85f, 0}, V{0.9f, 0.7f, 0}, V{-1, -0.75f, 0}}) {
        orbit.move(delta, panel);
        assert(delta.x == 0 || (panel.position.x - viewer.x) * delta.x > 0);
        assert(delta.y == 0 || (panel.position.y - viewer.y) * delta.y > 0);
        assert(near(add(panel.position, rotate(panel.orientation, {0, 0, 2})), viewer));
        assert(std::abs(rotate(panel.orientation, {1, 0, 0}).y) < 0.0001f);
        const auto main = mainPanel(panel, 3, 3.0f * 1920 / 3664, 3664, 1920);
        assert(panelRoundTrip(main, 0, 0.77f, 0.25f));
        assert(panelRoundTrip(main, 1, 0.61f, 0.62f));
    }

    orbit.move({0, 12, 0}, panel);
    assert(panel.position.y - viewer.y < 1.95f);
    assert(near(add(panel.position, rotate(panel.orientation, {0, 0, 2})), viewer));
    assert(orbit.begin(viewer, panel.position));
    const XrPosef beforeRegrab = panel;
    orbit.move({}, panel);
    assert(near(panel.position, beforeRegrab.position));
    orbit.move({std::numeric_limits<float>::quiet_NaN(), 1, 0}, panel);
    assert(near(panel.position, beforeRegrab.position));
    assert(!orbit.begin(viewer, viewer));
    assert(!orbit.begin({std::numeric_limits<float>::infinity(), 0, 0}, start.position));

    const auto samePoint = [](Hit a, Hit b) { return a.u == b.u && a.v == b.v; };
    constexpr int atlasWidth = 3664, atlasHeight = 1920 + cinemaAtlasRows;
    const Hit origin{0.6f, 0.9f, 2.4f};
    const Hit jitter{origin.u + 32.0f / atlasWidth, origin.v - 18.0f / atlasHeight, 2.4f};
    const Hit drag{origin.u, origin.v - 70.0f / atlasHeight, 2.4f};
    TouchMotion tap{origin};
    assert(samePoint(tap.sample(jitter, true, true, atlasWidth, atlasHeight), origin));
    assert(samePoint(tap.sample(drag, true, false, atlasWidth, atlasHeight), origin));
    assert(!tap.moving);
    assert(samePoint(tap.sample(jitter, false, true, atlasWidth, atlasHeight), origin));
    assert(!tap.sample(drag, false, true, atlasWidth, atlasHeight).inside());
    assert(!tap.sample({}, false, true, atlasWidth, atlasHeight).inside());
    assert(samePoint(tap.sample(drag, true, true, atlasWidth, atlasHeight), drag));
    assert(tap.moving);
    assert(samePoint(tap.sample(jitter, true, false, atlasWidth, atlasHeight), jitter));
    assert(!tap.sample(jitter, false, true, atlasWidth, atlasHeight).inside());

    const auto full = mainPanel({identity, {0, 0, -3.25f}}, 5.6f,
                                5.6f * 1920 / 3664, 3664, 1920);
    for (const auto video : {fittedPanel(full, 1292, 0, 2372, 1920),
                             fittedPanel(full, 0, 579, 3664, 1341),
                             fittedPanel(full, 126, 0, 3538, 1920)}) {
        const auto dock = dockBelowVideo(full, video);
        assert(near(video.point(0, 0), full.point(video.atlasU(0, 3664), video.atlasV(0, 1920))));
        assert(near(video.point(1, 1), full.point(video.atlasU(1, 3664), video.atlasV(1, 1920))));
        assert(std::abs(video.point(0.5f, 1).y - dock.point(0.5f, 0).y -
                        full.height * cinemaGapRows / full.rows) < 0.0001f);
        assert(dock.columns == 3000 && dock.rows == 480 && dock.y == 1992);
        const V target = video.point(0.25f, 0.75f);
        const auto hit = cinemaHit(video, dock, true, {identity, add(target, {0, 0, 3.25f})});
        assert(hit.panel == 0);
        assert(std::abs(hit.atlas(video, atlasWidth, atlasHeight).u -
                        video.atlasU(0.25f, atlasWidth)) < 0.0001f);
    }
    const auto danmaku = danmakuStrip(atlasWidth, full.rows);
    assert(danmaku.y == 2472 && danmaku.y + danmaku.rows == atlasHeight);
    const auto packed = fittedPanel(full, 103, 91, 3500, 1800);
    const auto left = videoEyeRegion(packed, 1, 0);
    const auto right = videoEyeRegion(packed, 1, 1);
    assert(left.x == packed.x && right.x + right.columns == packed.x + packed.columns);
    assert(left.x + left.columns + 1 == right.x);
    assert(videoEyeRegion(packed, 3, 0).x == right.x);
    assert(videoEyeRegion(packed, 3, 1).x == left.x);
    const auto top = videoEyeRegion(packed, 2, 0);
    const auto bottom = videoEyeRegion(packed, 2, 1);
    assert(top.y == packed.y && bottom.y + bottom.rows == packed.y + packed.rows);
    assert(top.y + top.rows + 1 == bottom.y);
    const auto portrait = fittedPanel(full, 1292, 0, 2372, 1920);
    assert(cinemaHit(portrait, dockBelowVideo(full, portrait), true,
                     {identity, {2, 0, 0}}).panel == -1);
    assert(fittedPanel(full, 0, 0, 0, 0).columns == 3664);

    const auto dock = dockPanel(full);
    const auto aimAt = [](const Panel& panel, float u, float v) {
        return XrPosef{identity, add(panel.point(u, v), {0, 0, 3.25f})};
    };
    assert(cinemaHit(full, dock, true, aimAt(full, 0.005f, 0.01f), true).panel == -1);
    assert(cinemaHit(full, dock, true, aimAt(full, 0.005f, 0.01f)).panel == 0);
    assert(cinemaHit(full, dock, true, aimAt(full, 0.02f, 0.04f), true).panel == 0);
    assert(cinemaHit(full, dock, true, aimAt(dock, 0.005f, 0.1f), true).panel == -1);
    assert(cinemaHit(full, dock, true, aimAt(dock, 0.5f, 0.5f), true).panel == 1);
    assert(cinemaHit(full, dock, false, aimAt(dock, 0.5f, 0.5f), true).panel == -1);

    CinemaVisibility visibility;
    visibility.update(CinemaMode::Picker, false, false, false, 100);
    assert(visibility.page && visibility.dock);
    assert(!visibility.onDockPresented(100, false));
    visibility.update(CinemaMode::Picker, false, false, false, 5500);
    assert(visibility.dock);
    assert(visibility.onDockPresented(5500, true));
    visibility.update(CinemaMode::Picker, false, false, false, 8499);
    assert(visibility.dock);
    assert(!visibility.onDockPresented(8499, true));
    visibility.update(CinemaMode::Picker, false, false, false, 8500);
    assert(visibility.page && !visibility.dock);

    visibility = {};
    visibility.update(CinemaMode::Picker, true, true, false, 100);
    assert(visibility.page && visibility.dock);
    visibility.onDockPresented(100);
    visibility.update(CinemaMode::Picker, true, true, false, 3100);
    assert(visibility.page && visibility.dock);
    visibility.update(CinemaMode::Picker, true, false, false, 3200);
    visibility.update(CinemaMode::Picker, true, false, false, 5199);
    assert(visibility.dock);
    visibility.update(CinemaMode::Picker, true, false, false, 5200);
    assert(visibility.page && !visibility.dock);
    visibility.update(CinemaMode::Picker, true, true, false, 7500);
    assert(visibility.dock);
    visibility.togglePicker(7600);
    visibility.update(CinemaMode::Picker, true, true, false, 7700);
    assert(!visibility.page && !visibility.dock);
    visibility.togglePicker(7800);
    assert(visibility.page && visibility.dock);
    visibility.update(CinemaMode::Picker, true, false, false, 7900);
    visibility.update(CinemaMode::Picker, true, false, false, 9900);
    assert(!visibility.dock);

    visibility.update(CinemaMode::Playback, true, false, false, 10000);
    assert(visibility.page && visibility.dock);
    visibility.onDockPresented(10100);
    visibility.update(CinemaMode::Playback, true, false, false, 13099);
    assert(visibility.dock);
    visibility.update(CinemaMode::Playback, true, false, false, 13100);
    assert(visibility.page && !visibility.dock);
    visibility.update(CinemaMode::Playback, true, true, false, 13200);
    assert(visibility.dock);
    visibility.update(CinemaMode::Playback, true, false, false, 14000);
    visibility.update(CinemaMode::Playback, true, false, true, 15999);
    assert(visibility.dock);
    visibility.update(CinemaMode::Playback, true, false, false, 17998);
    assert(visibility.dock);
    visibility.update(CinemaMode::Playback, true, false, false, 17999);
    assert(!visibility.dock);
    visibility.update(CinemaMode::Picker, true, false, false, 23100);
    assert(visibility.page && visibility.dock);
    visibility.onDockPresented(23100);
    visibility.update(CinemaMode::Picker, true, false, false, 26100);
    assert(!visibility.dock);
}
