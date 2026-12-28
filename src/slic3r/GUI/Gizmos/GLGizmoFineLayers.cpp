#include "GLGizmoFineLayers.hpp"

#include "libslic3r/Color.hpp"
#include "libslic3r/FineLayerSuggestion.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include "slic3r/GUI/3DScene.hpp"
#include "slic3r/GUI/Event.hpp"
#include "slic3r/GUI/Field.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/format.hpp"
#include "slic3r/GUI/ImGuiWrapper.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Selection.hpp"
#include "slic3r/GUI/Gizmos/GLGizmoPaintedModifier.hpp"
#include "slic3r/GUI/Gizmos/GLGizmoPainterBase.hpp"
#include "slic3r/GUI/Gizmos/GLGizmosCommon.hpp"
#include "slic3r/Utils/UndoRedo.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glad/gl.h>
#include <imgui.h>
#include <wx/busycursor.h>

namespace Slic3r::GUI {

// Heat map colours: faces not suggested, then from a small to a large gain. A function, as GLVolume::NEUTRAL_COLOR is
// a static of another translation unit.
static std::vector<ColorRGBA> heat_map_colors()
{
    return { GLVolume::NEUTRAL_COLOR,
             ColorRGBA(0.20f, 0.40f, 1.00f, 1.f),
             ColorRGBA(0.20f, 0.80f, 0.90f, 1.f),
             ColorRGBA(0.30f, 0.85f, 0.30f, 1.f),
             ColorRGBA(1.00f, 0.85f, 0.20f, 1.f),
             ColorRGBA(1.00f, 0.30f, 0.20f, 1.f) };
}

GLGizmoFineLayers::GLGizmoFineLayers(GLCanvas3D &parent, const std::string &icon_filename, unsigned int sprite_id)
    : GLGizmoPaintedModifier(parent, icon_filename, sprite_id)
{
}

bool GLGizmoFineLayers::is_fine_layer_modifier(const ModelVolume &volume)
{
    return volume.is_painted_modifier() && volume.config.has("fine_layer_height") &&
           volume.config.opt_float("fine_layer_height") > 0.;
}

std::string GLGizmoFineLayers::on_get_name() const
{
    return _u8L("Fine layers");
}

bool GLGizmoFineLayers::on_init()
{
    GLGizmoPaintedModifier::on_init();
    m_desc["mode"]             = _L("Suggest");
    m_desc["mode_paint"]       = _L("Nothing, paint only");
    m_desc["mode_outward"]     = _L("All outward-facing walls");
    m_desc["mode_slope"]       = _L("Walls with visible layer steps");
    m_desc["pass_height"]      = _L("Fine layer height");
    m_desc["flow_ratio"]       = _L("Flow ratio");
    m_desc["flow_ratio_tooltip"] = _L("Flow ratio of the fine layers. Raise it if their thin lines come out under-extruded, lower it if they bulge.");
    m_desc["min_step"]         = _L("Minimum step");
    m_desc["min_step_tooltip"] = _L("Suggests the walls where a layer leaves a step at least this wide on the surface, as on slopes and domes.");
    m_desc["max_slope_angle"]  = _L("Maximum slope angle");
    m_desc["max_slope_angle_tooltip"] = _L("Suggests surfaces facing up only if they lean at most this far from upright. 0° is an upright wall, 90° a flat top.");
    m_desc["max_overhang_angle"] = _L("Maximum overhang angle");
    m_desc["max_overhang_angle_tooltip"] = _L("Suggests overhangs only if they lean at most this far from upright. Steep overhangs often print better with normal layers. "
                                              "0° leaves out all overhangs, 90° includes all of them.");
    m_desc["visible_only"]     = _L("Only faces seen from outside");
    m_desc["heat_map"]         = _L("Heat map");
    m_desc["heat_map_tooltip"] = _L("Colours the suggested faces from blue, where fine layers gain little, to red, where they gain the most. "
                                    "Grey faces are not suggested. The heat map shows the suggestion, not the painted area.");
    m_desc["apply"]            = _L("Apply suggestion");
    m_desc["apply_tooltip"]    = _L("Replaces the painted fine layer area of each part with the suggestion. You can edit it with the brush afterwards.");
    return true;
}

double GLGizmoFineLayers::layer_height(const ModelObject &mo) const
{
    if (mo.config.has("layer_height"))
        return mo.config.opt_float("layer_height");
    return wxGetApp().preset_bundle->prints.get_edited_preset().config.opt_float("layer_height");
}

void GLGizmoFineLayers::make_fine_layer_modifier(ModelVolume &painted_modifier) const
{
    painted_modifier.name = _u8L("Fine layers");
    painted_modifier.config.set("fine_layer_height", double(m_pass_height));
    if (m_flow_ratio != 1.f)
        painted_modifier.config.set("fine_layer_flow_ratio", double(m_flow_ratio));
}

void GLGizmoFineLayers::set_target_option(const std::string &opt_key, double value)
{
    ModelObject *mo = m_c->selection_info()->model_object();
    ModelVolume *painted_modifier = mo == nullptr ? nullptr : target(*mo);
    if (painted_modifier == nullptr || ! is_fine_layer_modifier(*painted_modifier) ||
        (painted_modifier->config.has(opt_key) && std::abs(painted_modifier->config.opt_float(opt_key) - value) < 1e-6))
        return;
    Plater::TakeSnapshot snapshot(wxGetApp().plater(), _u8L("Fine layers editing"), UndoRedo::SnapshotType::GizmoAction);
    painted_modifier->config.set(opt_key, value);
    const ModelObjectPtrs &objects = wxGetApp().model().objects;
    wxGetApp().obj_list()->changed_object(int(std::find(objects.begin(), objects.end(), mo) - objects.begin()));
    wxGetApp().obj_list()->update_and_show_object_settings_item();
    m_parent.post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
}

void GLGizmoFineLayers::update_from_model_object(bool first_update)
{
    if (const ModelObject *mo = m_c->selection_info()->model_object(); first_update && mo != nullptr) {
        // Opened from the toolbar: keep the fine layer modifier chosen in the object list, else continue with the last
        // one of the object, or start a new one.
        const ModelVolume *current = target(*mo);
        if (current == nullptr || ! is_fine_layer_modifier(*current)) {
            m_target_id = ObjectID();
            auto it = std::find_if(mo->volumes.rbegin(), mo->volumes.rend(), [](const ModelVolume *v) { return is_fine_layer_modifier(*v); });
            if (it != mo->volumes.rend())
                m_target_id = (*it)->id();
        }
    }
    GLGizmoPaintedModifier::update_from_model_object(false);
    m_heat_map_dirty = true;
    // The sliders show the values of the fine layer modifier being painted.
    if (const ModelObject *mo = m_c->selection_info()->model_object(); mo != nullptr)
        if (const ModelVolume *current = target(*mo); current != nullptr && is_fine_layer_modifier(*current)) {
            m_pass_height = float(current->config.opt_float("fine_layer_height"));
            m_flow_ratio  = current->config.has("fine_layer_flow_ratio") ? float(current->config.opt_float("fine_layer_flow_ratio")) : 1.f;
        }
}

void GLGizmoFineLayers::update_model_object()
{
    const ObjectID target_before = m_target_id;
    GLGizmoPaintedModifier::update_model_object();
    ModelObject *mo = m_c->selection_info()->model_object();
    if (mo == nullptr || m_target_id == target_before)
        return;
    // The first stroke created a painted modifier: it sets the fine layer height.
    if (ModelVolume *painted_modifier = target(*mo); painted_modifier != nullptr && ! is_fine_layer_modifier(*painted_modifier)) {
        make_fine_layer_modifier(*painted_modifier);
        const ModelObjectPtrs &objects = wxGetApp().model().objects;
        wxGetApp().obj_list()->changed_object(int(std::find(objects.begin(), objects.end(), mo) - objects.begin()));
        wxGetApp().obj_list()->update_and_show_object_settings_item();
    }
}

void GLGizmoFineLayers::update_heat_map()
{
    const ModelObject *mo = m_c->selection_info()->model_object();
    if (! m_heat_map_dirty || mo == nullptr)
        return;
    m_heat_map_dirty = false;

    wxBusyCursor wait;
    m_rules.layer_height   = layer_height(*mo);
    m_rules.min_step       = m_min_step;
    m_rules.max_slope_angle    = m_max_slope_angle;
    m_rules.max_overhang_angle = m_max_overhang_angle;
    const int         instance_idx = std::max(0, m_parent.get_selection().get_instance_idx());
    const Transform3d instance     = mo->instances[instance_idx]->get_transformation().get_matrix();

    m_suggestions.clear();
    m_heat_selectors.clear();
    const std::vector<ColorRGBA> colors = heat_map_colors();
    const int                    num_buckets = int(colors.size()) - 1;
    for (const ModelVolume *mv : mo->volumes) {
        if (! mv->is_model_part())
            continue;
        const TriangleMesh &mesh = mv->mesh();
        m_suggestions.emplace_back(suggest_fine_layers(mesh.its, instance * mv->get_matrix(), m_rules));
        const FineLayerSuggestion &suggestion = m_suggestions.back();

        auto selector = std::make_unique<TriangleSelectorPatch>(mesh, colors);
        for (size_t idx = 0; idx < suggestion.score.size(); ++ idx) {
            // Without a suggestion, the heat map shows the gain of every face.
            if (! suggestion.selected[idx] && m_rules.mode != FineLayerMode::Paint)
                continue;
            if (m_rules.mode == FineLayerMode::Paint && suggestion.score[idx] <= 0.f)
                continue;
            const int bucket = 1 + std::min(num_buckets - 1, int(suggestion.score[idx] * float(num_buckets)));
            selector->set_facet(int(idx), static_cast<EnforcerBlockerType>(bucket));
        }
        selector->request_update_render_data();
        m_heat_selectors.emplace_back(std::move(selector));
    }
}

void GLGizmoFineLayers::render_painter_gizmo()
{
    if (! m_show_heat_map) {
        GLGizmoPaintedModifier::render_painter_gizmo();
        return;
    }
    update_heat_map();
    if (m_heat_selectors.size() != m_triangle_selectors.size()) {
        GLGizmoPaintedModifier::render_painter_gizmo();
        return;
    }

    const Selection &selection = m_parent.get_selection();
    glsafe(::glEnable(GL_BLEND));
    glsafe(::glEnable(GL_DEPTH_TEST));
    // The heat map is drawn by the base renderer with the heat map selectors in place of the paint ones.
    std::swap(m_triangle_selectors, m_heat_selectors);
    render_triangles(selection);
    std::swap(m_triangle_selectors, m_heat_selectors);
    m_c->object_clipper()->render_cut();
    m_c->instances_hider()->render_cut();
    render_cursor();
    glsafe(::glDisable(GL_BLEND));
}

void GLGizmoFineLayers::apply_suggestion()
{
    ModelObject *mo = m_c->selection_info()->model_object();
    if (mo == nullptr)
        return;
    m_heat_map_dirty = true;
    update_heat_map();

    std::vector<ModelVolume *> parts;
    for (ModelVolume *mv : mo->volumes)
        if (mv->is_model_part())
            parts.push_back(mv);
    if (parts.size() != m_suggestions.size())
        return;

    Plater::TakeSnapshot   snapshot(wxGetApp().plater(), _u8L("Apply fine layer suggestion"), UndoRedo::SnapshotType::GizmoAction);
    const ModelObjectPtrs &objects = wxGetApp().model().objects;
    const int              obj_idx = int(std::find(objects.begin(), objects.end(), mo) - objects.begin());
    ModelVolume           *last    = nullptr;
    for (size_t part_idx = 0; part_idx < parts.size(); ++ part_idx) {
        const ModelVolume        &part       = *parts[part_idx];
        const FineLayerSuggestion &suggestion = m_suggestions[part_idx];
        TriangleSelector          selector(part.mesh());
        bool                      any = false;
        for (size_t idx = 0; idx < suggestion.selected.size(); ++ idx)
            if (suggestion.selected[idx]) {
                selector.set_facet(int(idx), EnforcerBlockerType::ENFORCER);
                any = true;
            }
        auto it = std::find_if(mo->volumes.begin(), mo->volumes.end(), [mo, &part](const ModelVolume *v) {
            return is_fine_layer_modifier(*v) && mo->painted_modifier_host(*v) == &part;
        });
        if (it != mo->volumes.end()) {
            (*it)->painted_modifier_facets.set(selector);
            last = *it;
        } else if (any) {
            last = wxGetApp().obj_list()->add_painted_modifier(obj_idx, part, &selector);
            make_fine_layer_modifier(*last);
        }
    }
    wxGetApp().obj_list()->changed_object(obj_idx);
    if (last != nullptr) {
        m_target_id = last->id();
        wxGetApp().obj_list()->select_item(ObjectVolumeID{mo, last});
    }
    GLGizmoPaintedModifier::update_from_model_object(false);
    // Show the paint, which the heat map hides, so that it can be edited and erased with the brush.
    m_show_heat_map = false;
    m_parent.post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
    m_parent.set_as_dirty();
}

float GLGizmoFineLayers::extra_labels_width() const
{
    float width = 0.f;
    for (const char *key : {"mode", "pass_height", "flow_ratio", "min_step", "max_slope_angle", "max_overhang_angle"})
        width = std::max(width, m_imgui->calc_text_size(m_desc.at(key)).x);
    return width;
}

void GLGizmoFineLayers::on_render_extra_input(float sliders_left_width, float sliders_width)
{
    ImGui::Separator();

    const float slider_icon_width = m_imgui->get_slider_icon_size().x;
    const float space_size        = m_imgui->get_style_scaling() * 8;
    const float drag_left_width   = ImGui::GetStyle().WindowPadding.x + sliders_width - space_size;
    // A slider with the value to type in next to it, as the brush size has.
    const auto slider = [&](const char *id, float *value, float min, float max, const char *format) {
        ImGui::SameLine(sliders_left_width);
        ImGui::PushItemWidth(sliders_width);
        bool changed = m_imgui->bbl_slider_float_style((std::string("##") + id).c_str(), value, min, max, format, 1.0f, true);
        ImGui::SameLine(drag_left_width + sliders_left_width);
        ImGui::PushItemWidth(1.5f * slider_icon_width);
        changed |= ImGui::BBLDragFloat((std::string("##") + id + "_input").c_str(), value, 0.05f, min, max, format);
        *value = std::clamp(*value, min, max);
        return changed;
    };

    std::vector<std::string> modes = {into_u8(m_desc["mode_paint"]), into_u8(m_desc["mode_outward"]), into_u8(m_desc["mode_slope"])};
    float                    combo_width = sliders_width + slider_icon_width * 1.5f + space_size;
    for (const std::string &mode : modes)
        combo_width = std::max(combo_width, ImGui::CalcTextSize(mode.c_str()).x + ImGui::GetFrameHeight() * 2.f);
    int mode = int(m_rules.mode);
    ImGuiWrapper::push_combo_style(m_parent.get_scale());
    if (m_imgui->combo(m_desc["mode"], modes, mode, 0, sliders_left_width, combo_width)) {
        m_rules.mode     = static_cast<FineLayerMode>(mode);
        m_heat_map_dirty = true;
    }
    ImGuiWrapper::pop_combo_style();

    ImGui::AlignTextToFramePadding();
    m_imgui->text(m_desc["pass_height"]);
    m_pass_height_edited |= slider("fine_layer_pass_height", &m_pass_height, 0.02f, 0.2f, "%.3f");
    // Once released, the value jumps to the height the fine layers really get, a whole number of them per layer.
    const ModelObject *mo               = m_c->selection_info()->model_object();
    const double       obj_layer_height = mo == nullptr ? 0. : layer_height(*mo);
    if (m_pass_height_edited && ! ImGui::IsAnyItemActive()) {
        m_pass_height_edited = false;
        if (obj_layer_height > 0.)
            m_pass_height = float(fine_layer_rounded_height(obj_layer_height, m_pass_height));
        set_target_option("fine_layer_height", m_pass_height);
    }
    if (const int count = fine_layer_pass_count(obj_layer_height, m_pass_height); count > 1)
        // TRN: %1% is the number of fine layers, %2% the height of one, %3% the layer height, both in mm.
        m_imgui->text_wrapped(format_wxstr(_L_PLURAL("%1% fine layer of %2% mm per layer of %3% mm",
                                                     "%1% fine layers of %2% mm per layer of %3% mm", count),
                                           count, double_to_string(obj_layer_height / count, 3), double_to_string(obj_layer_height, 3)),
                              sliders_left_width + sliders_width + slider_icon_width * 1.5f + space_size);

    ImGui::AlignTextToFramePadding();
    m_imgui->text(m_desc["flow_ratio"]);
    if (ImGui::IsItemHovered())
        m_imgui->tooltip(m_desc["flow_ratio_tooltip"], ImGui::GetFontSize() * 20.0f);
    m_flow_ratio_edited |= slider("fine_layer_flow_ratio", &m_flow_ratio, 0.5f, 1.5f, "%.2f");
    if (m_flow_ratio_edited && ! ImGui::IsAnyItemActive()) {
        m_flow_ratio_edited = false;
        set_target_option("fine_layer_flow_ratio", m_flow_ratio);
    }

    if (m_rules.mode == FineLayerMode::Slope) {
        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc["min_step"]);
        if (ImGui::IsItemHovered())
            m_imgui->tooltip(m_desc["min_step_tooltip"], ImGui::GetFontSize() * 20.0f);
        if (slider("fine_layer_min_step", &m_min_step, 0.f, 1.f, "%.2f"))
            m_heat_map_dirty = true;

        const std::string format_str = std::string("%.f") + I18N::translate_utf8("°", "Face angle threshold,"
                                                                                      "placed after the number with no whitespace in between.");
        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc["max_slope_angle"]);
        if (ImGui::IsItemHovered())
            m_imgui->tooltip(m_desc["max_slope_angle_tooltip"], ImGui::GetFontSize() * 20.0f);
        if (slider("fine_layer_max_slope_angle", &m_max_slope_angle, 0.f, 90.f, format_str.data()))
            m_heat_map_dirty = true;

        ImGui::AlignTextToFramePadding();
        m_imgui->text(m_desc["max_overhang_angle"]);
        if (ImGui::IsItemHovered())
            m_imgui->tooltip(m_desc["max_overhang_angle_tooltip"], ImGui::GetFontSize() * 20.0f);
        if (slider("fine_layer_max_overhang_angle", &m_max_overhang_angle, 0.f, 90.f, format_str.data()))
            m_heat_map_dirty = true;
    }
    if (m_rules.mode != FineLayerMode::Paint && m_imgui->bbl_checkbox(m_desc["visible_only"], m_rules.visible_only))
        m_heat_map_dirty = true;

    m_imgui->bbl_checkbox(m_desc["heat_map"], m_show_heat_map);
    if (ImGui::IsItemHovered())
        m_imgui->tooltip(m_desc["heat_map_tooltip"], ImGui::GetFontSize() * 20.0f);

    m_imgui->disabled_begin(m_rules.mode == FineLayerMode::Paint);
    if (m_imgui->button(m_desc["apply"]))
        apply_suggestion();
    if (ImGui::IsItemHovered())
        m_imgui->tooltip(m_desc["apply_tooltip"], ImGui::GetFontSize() * 20.0f);
    m_imgui->disabled_end();
}

} // namespace Slic3r::GUI
