// What the upscalers are told about the picture (engine/upscale_inputs.h): the direction of the motion, the
// sub-pixel offset, the camera cut. Until 2026-12-06 both FSR paths got the motion the wrong way round.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "engine/upscale_inputs.h"
#include <algorithm>

using namespace vibe;
using Catch::Approx;

TEST_CASE("upscale inputs: FSR finds a moving pixel's history where the pixel was", "[upscale]") {
    using namespace upscale_inputs;
    const float w = 1280.0f, h = 720.0f;
    // a point that was at pixel (100, 200) and is at (110, 195) now; the engine's motion is current - previous, in uv
    const V2 prev{ 100.0f / w, 200.0f / h }, cur{ 110.0f / w, 195.0f / h };
    const V2 motion{ cur.x - prev.x, cur.y - prev.y };
    const V2 hist = fsr_history_uv(cur, motion, fsr_motion_scale(w, h), w, h);
    CHECK(hist.x == Approx(prev.x).margin(1e-6));
    CHECK(hist.y == Approx(prev.y).margin(1e-6));
    // ... and the scale as it was (+size) looked on the other side, twice the motion away
    const V2 wrong = fsr_history_uv(cur, motion, V2{ w, h }, w, h);
    CHECK(wrong.x * w == Approx(120.0f).margin(1e-3));
    CHECK(wrong.y * h == Approx(190.0f).margin(1e-3));
    // DLSS takes the same direction, in parts of the picture
    CHECK(dlss_motion_scale().x == -1.0f);
    CHECK(dlss_motion_scale().y == -1.0f);
}

TEST_CASE("upscale inputs: the sub-pixel offset in render pixels", "[upscale]") {
    using namespace upscale_inputs;
    // the projection's offset j moves the picture by -j in NDC: half a pixel to the left is jitter = +1 / width
    const V2 j = jitter_pixels(1.0f / 1280.0f, -1.0f / 720.0f, 1280.0f, 720.0f);
    CHECK(j.x == Approx(-0.5f));
    CHECK(j.y == Approx(0.5f));
    CHECK(jitter_pixels(0.0f, 0.0f, 1280.0f, 720.0f).x == 0.0f);
}

TEST_CASE("upscale inputs: a camera cut starts the history again", "[upscale]") {
    using namespace upscale_inputs;
    const float dt = 1.0f / 60.0f;
    CHECK(camera_cut(false, 0.0f, 0.0f, 0.0f, dt));            // no frame before
    CHECK_FALSE(camera_cut(true, 0.0f, 0.0f, 0.0f, dt));       // standing still
    CHECK_FALSE(camera_cut(true, 1.0f, 0.0f, 0.5f, dt));       // a car at 240 km/h
    CHECK_FALSE(camera_cut(true, 12.0f, 0.0f, 0.0f, dt));      // an aircraft at 720 m/s
    CHECK_FALSE(camera_cut(true, 0.0f, 130.0f, 0.0f, dt));     // the rocket at 7.8 km/s
    CHECK_FALSE(camera_cut(true, 70.0f, 0.0f, 0.0f, 0.1f));    // the aircraft over one very slow frame
    CHECK(camera_cut(true, 900.0f, 0.0f, 400.0f, dt));         // travel to another place
    CHECK(camera_cut(true, 0.0f, 0.0f, 250.0f, dt));           // a respawn 250 m away
    CHECK_FALSE(camera_cut(true, 30.0f, 0.0f, 0.0f, dt));      // a short hop keeps most of the view
    // free flight high up (40 m/s x height / 60, three times that with the burst key): never a cut, at any frame rate
    for (float h : { 18000.0f, 37000.0f, 120000.0f, 1.0e6f })
        for (float fdt : { 1.0f / 180.0f, 1.0f / 60.0f, 1.0f / 20.0f }) {
            const float v = 120.0f * std::min(h / 60.0f, 2000.0f);
            CHECK_FALSE(camera_cut(true, 0.7f * v * fdt, 0.7f * v * fdt, 0.0f, fdt, h));
        }
    CHECK(camera_cut(true, 20000.0f, 0.0f, 0.0f, dt, 37000.0f));       // travel from up there to another place
}
