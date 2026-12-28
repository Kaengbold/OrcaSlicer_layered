#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/FineLayerSuggestion.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace Slic3r;
using Catch::Matchers::WithinAbs;

namespace {
// How many facets of `its` the rules select whose normal points along `axis` (0 x, 1 y, 2 z) with `sign`.
size_t selected_facing(const indexed_triangle_set &its, const FineLayerSuggestion &suggestion, int axis, double sign)
{
    size_t count = 0;
    for (size_t idx = 0; idx < its.indices.size(); ++ idx) {
        const Vec3f n = its_face_normal(its, int(idx));
        if (suggestion.selected[idx] && n[axis] * sign > 0.9f)
            ++ count;
    }
    return count;
}
} // namespace

TEST_CASE("The step of a layer grows as a face leans over", "[FineLayerSuggestion]")
{
    constexpr double layer_height = 0.2;
    // An upright face leaves no step, a face at 45 degrees one of the layer height.
    CHECK_THAT(fine_layer_step(0., layer_height), WithinAbs(0., 1e-9));
    CHECK_THAT(fine_layer_step(std::sqrt(0.5), layer_height), WithinAbs(layer_height, 1e-9));
    CHECK_THAT(fine_layer_step(-std::sqrt(0.5), layer_height), WithinAbs(layer_height, 1e-9));
    // A flat top or bottom is a surface of its own, not a wall.
    CHECK_THAT(fine_layer_step(1., layer_height), WithinAbs(0., 1e-9));
    // A face 2 degrees off flat is not: it leaves a step of almost 6 mm.
    CHECK(fine_layer_step(std::cos(2. * 3.14159265358979 / 180.), layer_height) > 5.);
}

TEST_CASE("Outward walls selects the sides of a cube but not its top and bottom", "[FineLayerSuggestion]")
{
    const TriangleMesh mesh = make_cube(10., 10., 10.);
    FineLayerRules      rules;
    rules.mode = FineLayerMode::OutwardWalls;
    const FineLayerSuggestion suggestion = suggest_fine_layers(mesh.its, Transform3d::Identity(), rules);
    REQUIRE(suggestion.selected.size() == mesh.its.indices.size());
    // Two facets per side.
    CHECK(selected_facing(mesh.its, suggestion, 0, 1.) == 2);
    CHECK(selected_facing(mesh.its, suggestion, 0, -1.) == 2);
    CHECK(selected_facing(mesh.its, suggestion, 1, 1.) == 2);
    CHECK(selected_facing(mesh.its, suggestion, 1, -1.) == 2);
    CHECK(selected_facing(mesh.its, suggestion, 2, 1.) == 0);
    CHECK(selected_facing(mesh.its, suggestion, 2, -1.) == 0);
}

TEST_CASE("Slope mode leaves the upright sides of a cube alone", "[FineLayerSuggestion]")
{
    const TriangleMesh mesh = make_cube(10., 10., 10.);
    FineLayerRules      rules;
    rules.mode     = FineLayerMode::Slope;
    rules.min_step = 0.1;
    const FineLayerSuggestion suggestion = suggest_fine_layers(mesh.its, Transform3d::Identity(), rules);
    for (size_t idx = 0; idx < suggestion.selected.size(); ++ idx)
        CHECK_FALSE(suggestion.selected[idx]);
}

TEST_CASE("Slope mode selects the sides of a pyramid", "[FineLayerSuggestion]")
{
    // A pyramid 20 mm wide and 10 mm high: its sides lean 45 degrees and step by the layer height.
    const indexed_triangle_set its { { {0, 1, 2}, {0, 3, 4}, {3, 1, 4}, {1, 3, 2}, {3, 0, 2}, {4, 1, 0} },
                                     { {10.f, 10.f, 10.f}, {0.f, 0.f, 0.f}, {20.f, 0.f, 0.f}, {20.f, 20.f, 0.f}, {0.f, 20.f, 0.f} } };
    FineLayerRules rules;
    rules.mode         = FineLayerMode::Slope;
    rules.layer_height = 0.2;
    rules.min_step     = 0.1;
    const FineLayerSuggestion suggestion = suggest_fine_layers(its, Transform3d::Identity(), rules);
    size_t selected = 0;
    for (size_t idx = 0; idx < suggestion.selected.size(); ++ idx)
        if (suggestion.selected[idx]) {
            ++ selected;
            CHECK(suggestion.score[idx] > 0.f);
        }
    // The four sides, not the bottom.
    CHECK(selected == 4);
}

TEST_CASE("Slopes and overhangs each have their own maximum angle", "[FineLayerSuggestion]")
{
    // Two pyramids on top of each other, point up and point down: four slopes and four overhangs, all leaning 45 degrees.
    const indexed_triangle_set its { { {0, 2, 3}, {0, 3, 4}, {0, 4, 5}, {0, 5, 2}, {1, 3, 2}, {1, 4, 3}, {1, 5, 4}, {1, 2, 5} },
                                     { {10.f, 10.f, 20.f}, {10.f, 10.f, 0.f}, {0.f, 0.f, 10.f}, {20.f, 0.f, 10.f}, {20.f, 20.f, 10.f}, {0.f, 20.f, 10.f} } };
    FineLayerRules rules;
    rules.mode         = FineLayerMode::Slope;
    rules.layer_height = 0.2;
    rules.min_step     = 0.1;
    // The first four facets are the slopes, the others the overhangs.
    const auto num_selected = [&its, &rules](bool overhangs) {
        const FineLayerSuggestion suggestion = suggest_fine_layers(its, Transform3d::Identity(), rules);
        const auto                begin      = suggestion.selected.begin() + (overhangs ? 4 : 0);
        return std::count(begin, begin + 4, true);
    };

    // By default, all slopes and no overhangs, not even with a minimum step of 0.
    CHECK(num_selected(false) == 4);
    CHECK(num_selected(true) == 0);
    rules.min_step = 0.;
    CHECK(num_selected(true) == 0);
    rules.min_step = 0.1;

    // A face at the maximum angle is within it.
    rules.max_overhang_angle = 45.;
    CHECK(num_selected(true) == 4);
    rules.max_overhang_angle = 40.;
    CHECK(num_selected(true) == 0);
    CHECK(num_selected(false) == 4);

    rules.max_overhang_angle = 90.;
    rules.max_slope_angle    = 40.;
    CHECK(num_selected(false) == 0);
    CHECK(num_selected(true) == 4);

    // The minimum step holds for both.
    rules.max_slope_angle = 90.;
    rules.min_step        = 0.3;
    CHECK(num_selected(false) == 0);
    CHECK(num_selected(true) == 0);
}

TEST_CASE("The walls of a closed cavity are left out as hidden", "[FineLayerSuggestion]")
{
    // A 10 mm cube with a closed 4 mm cavity in its middle, whose faces point into the cavity.
    TriangleMesh mesh   = make_cube(10., 10., 10.);
    TriangleMesh cavity = make_cube(4., 4., 4.);
    cavity.translate(3.f, 3.f, 3.f);
    its_flip_triangles(cavity.its);
    mesh.merge(cavity);
    FineLayerRules rules;
    rules.mode         = FineLayerMode::OutwardWalls;
    rules.visible_only = false;
    const FineLayerSuggestion all = suggest_fine_layers(mesh.its, Transform3d::Identity(), rules);
    rules.visible_only = true;
    const FineLayerSuggestion visible = suggest_fine_layers(mesh.its, Transform3d::Identity(), rules);
    size_t num_all = 0;
    size_t num_visible = 0;
    for (size_t idx = 0; idx < mesh.its.indices.size(); ++ idx) {
        num_all     += all.selected[idx] ? 1 : 0;
        num_visible += visible.selected[idx] ? 1 : 0;
    }
    // Two facets on each of the four sides, outside and in the cavity.
    CHECK(num_all == 16);
    CHECK(num_visible == 8);
}
