#pragma once

#include "GLGizmoPaintedModifier.hpp"

#include "libslic3r/FineLayerSuggestion.hpp"
#include "slic3r/GUI/I18N.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <wx/string.h>

namespace Slic3r {
class ModelObject;
class ModelVolume;
} // namespace Slic3r

namespace Slic3r::GUI {

class GLCanvas3D;
class TriangleSelectorGUI;

// Orca: Chooses where fine layers go, see the "Suggestions" section of docs/HLSD/fine-layers.md. It paints painted
// modifiers that set a fine layer height, and shows a heat map of where fine layers gain the most and which faces
// the current rules suggest.
class GLGizmoFineLayers : public GLGizmoPaintedModifier
{
public:
    GLGizmoFineLayers(GLCanvas3D &parent, const std::string &icon_filename, unsigned int sprite_id);

    void render_painter_gizmo() override;

    // Whether `volume` is a painted modifier made by this tool: one that sets a fine layer height.
    static bool is_fine_layer_modifier(const ModelVolume &volume);

protected:
    std::string on_get_name() const override;
    void        on_render_extra_input(float sliders_left_width, float sliders_width) override;
    float       extra_labels_width() const override;

    std::string get_gizmo_entering_text() const override { return _u8L("Entering fine layers"); }
    std::string get_gizmo_leaving_text() const override { return _u8L("Leaving fine layers"); }
    std::string get_action_snapshot_name() const override { return _u8L("Fine layers editing"); }

private:
    bool on_init() override;
    void update_model_object() override;
    void update_from_model_object(bool first_update) override;

    // Recomputes the suggestion and the heat map when the rules or the object changed.
    void update_heat_map();
    // Paints the suggestion into the fine layer modifier of each part, creating it where there is none.
    void apply_suggestion();
    // Turns a new painted modifier into a fine layer one.
    void make_fine_layer_modifier(ModelVolume &painted_modifier) const;
    // Sets `opt_key` of the fine layer modifier being painted, if there is one, to `value`.
    void set_target_option(const std::string &opt_key, double value);
    double layer_height(const ModelObject &mo) const;

    FineLayerRules m_rules;
    float         m_pass_height { 0.05f };
    float         m_flow_ratio { 1.f };
    // The fine layer height or the flow ratio edited and not yet rounded or applied to the modifier.
    bool          m_pass_height_edited { false };
    bool          m_flow_ratio_edited { false };
    float         m_min_step { 0.1f };
    float         m_max_slope_angle { 90.f };
    float         m_max_overhang_angle { 0.f };
    bool          m_show_heat_map { true };
    // The heat map dirty since the rules or the object changed.
    bool          m_heat_map_dirty { true };

    std::vector<FineLayerSuggestion>                   m_suggestions;
    std::vector<std::unique_ptr<TriangleSelectorGUI>> m_heat_selectors;
    std::map<std::string, wxString>                   m_desc;
};

} // namespace Slic3r::GUI
