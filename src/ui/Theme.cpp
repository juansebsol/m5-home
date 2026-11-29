#include "ui/Theme.h"

namespace hd {
namespace ui {
namespace theme {

void init(lv_display_t* disp) {
    lv_theme_t* th = lv_theme_default_init(disp, c(kLight), c(kFan), true, fBody());
    lv_display_set_theme(disp, th);
    lv_obj_t* scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, c(kBg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(scr, c(kText), 0);
    lv_obj_set_style_text_font(scr, fBody(), 0);
}

lv_obj_t* box(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    return o;
}

lv_obj_t* label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, c(color), 0);
    return l;
}

lv_obj_t* icon(lv_obj_t* parent, const char* glyph, const lv_font_t* font, uint32_t color) {
    lv_obj_t* l = label(parent, glyph, font, color);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}

lv_obj_t* surface(lv_obj_t* parent, int w, int h, int radius) {
    lv_obj_t* o = box(parent);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, c(kSurface), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, c(kSurfacePressed), LV_STATE_PRESSED);
    return o;
}

lv_obj_t* iconCircle(lv_obj_t* parent, int size, const char* glyph, const lv_font_t* font) {
    lv_obj_t* o = box(parent);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, c(kRaised), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_t* i = icon(o, glyph, font, kText2);
    lv_obj_center(i);
    return o;
}

lv_obj_t* pill(lv_obj_t* parent, const char* glyph, const char* text, int w, int h) {
    lv_obj_t* b = box(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, c(kRaised), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, c(kBorder), LV_STATE_PRESSED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 6, 0);
    if (glyph) icon(b, glyph, &hd_icons_16, kText2);
    if (text) {
        lv_obj_t* l = label(b, text, fCaption(), kText);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    }
    return b;
}

lv_obj_t* backButton(lv_obj_t* parent) {
    lv_obj_t* b = box(parent);
    lv_obj_set_size(b, 40, 40);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, 6);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, c(kSurface), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t* i = icon(b, HD_ICON_CHEVRON_LEFT, &hd_icons_24, kText);
    lv_obj_center(i);
    return b;
}

void styleSlider(lv_obj_t* s, uint32_t accent) {
    lv_obj_set_height(s, 8);
    lv_obj_set_ext_click_area(s, 14);
    lv_obj_set_style_bg_color(s, c(kRaised), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, c(accent), LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, c(kText), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 7, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s, 8, LV_PART_KNOB);
    lv_obj_set_style_shadow_color(s, c(0x000000), LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(s, LV_OPA_40, LV_PART_KNOB);
    lv_obj_set_style_outline_width(s, 0, LV_STATE_FOCUS_KEY);
}

void styleSwitch(lv_obj_t* sw, uint32_t accent) {
    lv_obj_set_size(sw, 48, 26);
    lv_obj_set_ext_click_area(sw, 8);
    lv_obj_set_style_bg_color(sw, c(kRaised), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, c(accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, c(kText), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -3, LV_PART_KNOB);
}

void setGradientTrack(lv_obj_t* slider, const uint32_t* colors, int count) {
    // The gradient descriptor must outlive the object; one per slider.
    lv_grad_dsc_t* g = static_cast<lv_grad_dsc_t*>(lv_malloc_zeroed(sizeof(lv_grad_dsc_t)));
    lv_color_t cols[LV_GRADIENT_MAX_STOPS];
    lv_opa_t opas[LV_GRADIENT_MAX_STOPS];
    uint8_t fracs[LV_GRADIENT_MAX_STOPS];
    if (count > LV_GRADIENT_MAX_STOPS) count = LV_GRADIENT_MAX_STOPS;
    for (int i = 0; i < count; ++i) {
        cols[i] = c(colors[i]);
        opas[i] = LV_OPA_COVER;
        fracs[i] = uint8_t(i * 255 / (count - 1));
    }
    lv_grad_init_stops(g, cols, opas, fracs, count);
    lv_grad_horizontal_init(g);
    lv_obj_set_style_bg_grad(slider, g, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_add_event_cb(
        slider, [](lv_event_t* e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, g);
}

void oneLine(lv_obj_t* l, int width) {
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    const lv_font_t* f = lv_obj_get_style_text_font(l, LV_PART_MAIN);
    lv_obj_set_height(l, lv_font_get_line_height(f));
}

void makeScrollable(lv_obj_t* obj) {
    lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(obj, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_width(obj, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(obj, c(kBorder), LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(obj, 0, LV_PART_SCROLLBAR);
}

}  // namespace theme
}  // namespace ui
}  // namespace hd
