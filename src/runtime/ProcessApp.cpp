/**
 * @file ProcessApp.cpp
 * @brief A process app on the screen: its widgets and its canvas, the encoder,
 *        the pads and their LEDs, and what is shown when it ends.
 *
 * One app is in front at a time, so there is one Screen; it lives from the
 * app's create to its destroy, on the LVGL thread. The root of a closed one
 * is deleted a moment later (lv_obj_delete_async), so every event asks for the
 * Screen there is now and finds its object there, or does nothing.
 */
#include "runtime/AppLink.hpp"
#include "runtime/RuntimeApps.hpp"

#include "crosspad-gui/app/App.hpp"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/theme/crosspad_theme.h"
#include "crosspad/pad/PadManager.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace pc_apps {

namespace {

constexpr const char* kPadLogic = "runtime-app";
constexpr uint32_t kTickMs = 5;
constexpr int kMessagesPerTick = 64;
constexpr uint32_t kEndGraceMs = 2000;      // from the end of its stdin to the kill
constexpr size_t kMaxWidgets = 64;
constexpr size_t kEndLogLines = 12;

std::weak_ptr<AppLink> s_closing;           // the process of the app closed last

lv_indev_t* encoder() { return crosspad_gui::getGuiPlatform().getNavigationEncoder(); }

/// An invisible container: a flex flow, a width of all its parent has.
lv_obj_t* box(lv_obj_t* parent, lv_flex_flow_t flow)
{
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_gap(o, CP_S(6), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);     // a press there is the canvas's
    return o;
}

lv_obj_t* text(lv_obj_t* parent, const char* s, lv_color_t color = lv_color_white())
{
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

class Screen {
public:
    Screen(InstalledApp& app, App& owner, lv_obj_t* parent);
    ~Screen();

    lv_obj_t* root() const { return root_; }
    void send(const JsonDocument& m) { if (link_) link_->send(m); }

    void padsOurs(bool ours);

private:
    struct Widget {
        std::string id, type;
        lv_obj_t* control;      // the label itself for a label
        lv_obj_t* label;        // the text; nullptr without one
    };

    void launch();
    void tick();
    void handle(Message& m);
    void makeColumn();
    void showUi(JsonArrayConst widgets);
    void addWidget(JsonObjectConst w);
    void setWidget(JsonObjectConst w);
    void apply(const Widget& w, JsonObjectConst from);
    void setEncoder(const std::string& focusId, bool take, bool editing);
    void draw(const Message& m);
    void makeCanvas();
    void setLeds(JsonArrayConst colors);
    void paintLeds();
    void note(int pad, int velocity);
    void releaseNotes();
    void showEnd(const std::string& why);

    static void onWidget(lv_event_t* e);
    static void onListOpens(lv_event_t* e);
    static void onCanvas(lv_event_t* e);
    static void onInput(lv_event_t* e);
    static bool onPowerBack(void* self);

    InstalledApp& app_;
    App& owner_;
    std::shared_ptr<AppLink> link_;
    lv_obj_t* const root_;
    lv_timer_t* const timer_;
    lv_group_t* const group_;
    uint32_t backToken_;
    lv_obj_t* input_ = nullptr;     // has the encoder while no widget takes it
    lv_obj_t* starting_ = nullptr;  // "<name> starts ...", until the app shows something
    lv_obj_t* column_ = nullptr;
    std::vector<Widget> widgets_;
    lv_obj_t* canvas_ = nullptr;
    lv_draw_buf_t* pixels_ = nullptr;
    bool restart_ = false;
    bool leaving_ = false;          // onPowerBack() takes the group out of edit mode
    bool padsOurs_ = false;
    std::array<int32_t, 16> leds_;  // 0xRRGGBB, -1: not set
    uint16_t held_ = 0;             // pads its notes hold down
};

std::unique_ptr<Screen> s_screen;

/// The pads go to the app; a note, whoever plays it, to the instrument
/// underneath.
class Pads : public crosspad::IPadLogicHandler {
public:
    void onActivate(crosspad::PadManager&) override { if (s_screen) s_screen->padsOurs(true); }
    void onDeactivate(crosspad::PadManager& pm) override
    {
        if (s_screen) s_screen->padsOurs(false);
        for (uint8_t i = 0; i < 16; i++) pm.clearPadColor(i);
    }
    // The pad logic goes before the screen does, and no callback outlives it.
    void onPadPress(crosspad::PadManager&, uint8_t pad, uint8_t velocity) override
    {
        send("pad", pad, "velocity", std::max<int>(velocity, 1));
    }
    void onPadRelease(crosspad::PadManager&, uint8_t pad) override { send("pad", pad, "velocity", 0); }
    void onPadPressure(crosspad::PadManager&, uint8_t pad, uint8_t pressure) override
    {
        send("pressure", pad, "value", pressure);
    }
    bool buttonsOnly() const override { return true; }

private:
    static void send(const char* type, int pad, const char* key, int value)
    {
        JsonDocument m;
        m["t"] = type;
        m["pad"] = pad;
        m[key] = value;
        if (s_screen) s_screen->send(m);
    }
};

Screen::Screen(InstalledApp& app, App& owner, lv_obj_t* parent)
    : app_(app), owner_(owner), root_(lv_obj_create(parent)),
      timer_(lv_timer_create([](lv_timer_t* t) { static_cast<Screen*>(lv_timer_get_user_data(t))->tick(); },
                             kTickMs, this)),
      group_(lv_group_create()), backToken_(crosspad_gui::ui_back_push(onPowerBack, this))
{
    lv_obj_remove_style_all(root_);
    lv_obj_set_size(root_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    if (encoder()) lv_indev_set_group(encoder(), group_);
    launch();
}

Screen::~Screen()
{
    lv_timer_delete(timer_);
    crosspad_gui::ui_back_remove(backToken_);
    lv_group_delete(group_);
    releaseNotes();
    if (!link_) return;
    link_->close();
    s_closing = link_;
    lv_timer_t* t = lv_timer_create([](lv_timer_t* timer) {
        std::unique_ptr<std::shared_ptr<AppLink>> link(
            static_cast<std::shared_ptr<AppLink>*>(lv_timer_get_user_data(timer)));
        if (!(*link)->waitEnded(0)) (*link)->kill();
    }, kEndGraceMs, new std::shared_ptr<AppLink>(link_));
    lv_timer_set_repeat_count(t, 1);
}

/* ── The process ─────────────────────────────────────────────────────── */

void Screen::launch()
{
    lv_obj_clean(root_);
    column_ = canvas_ = nullptr;
    widgets_.clear();
    leds_.fill(-1);

    // Turns and presses of the encoder land here while no widget wants them:
    // the group stays in edit mode, so a turn is a key and no move of focus.
    input_ = lv_obj_create(root_);
    lv_obj_remove_style_all(input_);
    lv_obj_set_size(input_, 1, 1);
    lv_obj_add_event_cb(input_, onInput, LV_EVENT_ALL, this);
    setEncoder("", true, false);

    const Package& p = app_.package;
    starting_ = text(root_, (p.manifest.name + " starts ...").c_str());
    lv_obj_center(starting_);

    const std::filesystem::path program = p.dir / p.manifest.entry;
    const std::string entry = program.string();
    std::vector<std::string> env;
    std::vector<std::vector<std::string>> commands{{entry}};
    const bool python = program.extension() == ".py";
    if (python) {
        commands = pythonCommands();
        for (auto& c : commands) c.push_back(entry);
        const char* path = std::getenv("PYTHONPATH");
#ifdef _WIN32
        const char* separator = ";";
#else
        const char* separator = ":";
#endif
        env = {"PYTHONUTF8=1", "PYTHONUNBUFFERED=1",
               std::string("PYTHONPATH=") + crosspad_gui::getGuiPlatform().assetPathPrefix() + "python" +
                   (path ? std::string(separator) + path : "")};
    }
    link_ = nullptr;
    for (size_t i = 0; i < commands.size() && !link_; i++) link_ = AppLink::start(commands[i], p.dir.string(), env);
    if (!link_) {
        showEnd(python ? "There is no Python 3 on this computer. Install it from python.org, then start this app again."
                       : "Its program does not start: " + p.manifest.entry);
        return;
    }

    lv_obj_update_layout(root_);
    JsonDocument m;
    m["t"] = "start";
    m["api"] = 1;
    m["w"] = cp_unscale(lv_obj_get_width(root_));
    m["h"] = cp_unscale(lv_obj_get_height(root_));
    m["pw"] = lv_obj_get_width(root_);
    m["ph"] = lv_obj_get_height(root_);
    send(m);
}

void Screen::tick()
{
    if (restart_) {
        restart_ = false;
        launch();
    }
    if (!link_) return;
    link_->flush();
    Message m;
    for (int i = 0; i < kMessagesPerTick && link_->next(m); i++) handle(m);
    int code = 0;
    if (!link_->ended(code)) return;
    link_ = nullptr;
    releaseNotes();
    if (code == 0) owner_.destroyAppAsync();
    else showEnd(code < 0 ? "It was killed." : "It ended with exit status " + std::to_string(code) + ".");
}

void Screen::handle(Message& m)
{
    if (starting_ && (m.type == "ui" || m.type == "canvas")) {
        lv_obj_delete(starting_);
        starting_ = nullptr;
    }
    if (m.type.empty()) app_.print(m.log);
    else if (m.type == "ui") showUi(m.doc["widgets"]);
    else if (m.type == "set") setWidget(m.doc.as<JsonObjectConst>());
    else if (m.type == "canvas") draw(m);
    else if (m.type == "leds") setLeds(m.doc["colors"]);
    else if (m.type == "note") note(m.doc["pad"] | -1, m.doc["velocity"] | 0);
}

/// The app is gone and its screen with it: why, its last words, and a way to
/// start it again.
void Screen::showEnd(const std::string& why)
{
    lv_obj_clean(root_);
    input_ = starting_ = canvas_ = column_ = nullptr;
    widgets_.clear();
    leds_.fill(-1);
    if (padsOurs_) paintLeds();

    makeColumn();
    text(column_, (app_.package.manifest.name + " stopped").c_str());
    lv_obj_t* l = text(column_, why.c_str(), lv_color_hex(0xFF8080));
    lv_obj_set_width(l, LV_PCT(100));
    JsonDocument again;
    again["type"] = "button";
    again["text"] = "Start again";
    addWidget(again.as<JsonObjectConst>());
    lv_obj_add_event_cb(widgets_[0].control, [](lv_event_t*) { if (s_screen) s_screen->restart_ = true; },
                        LV_EVENT_CLICKED, nullptr);
    std::string tail;
    const size_t lines = app_.log.size();
    for (size_t i = lines - std::min(lines, kEndLogLines); i < lines; i++) tail += app_.log[i] + "\n";
    l = text(column_, tail.c_str(), lv_color_hex(0xA0A0A0));
    lv_obj_set_style_text_font(l, &lv_font_montserrat_10, 0);
    lv_obj_set_width(l, LV_PCT(100));
    setEncoder("", true, false);
}

/* ── Widgets ─────────────────────────────────────────────────────────── */

void Screen::makeColumn()
{
    if (column_) return;
    // Rows of whatever fits side by side: buttons do, the others take a row.
    column_ = box(root_, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_height(column_, LV_PCT(100));
    lv_obj_set_style_pad_all(column_, CP_S(10), 0);
    lv_obj_set_scroll_dir(column_, LV_DIR_VER);
}

void Screen::showUi(JsonArrayConst widgets)
{
    lv_obj_t* focused = lv_group_get_focused(group_);
    std::string focusId;
    bool ours = !focused || focused == input_;      // else: on the top bar's keys, left there
    for (const Widget& w : widgets_)
        if (w.control == focused) {
            focusId = w.id;
            ours = true;
        }
    const bool editing = !focusId.empty() && lv_group_get_editing(group_);

    makeColumn();
    lv_obj_clean(column_);
    widgets_.clear();
    for (JsonObjectConst w : widgets)
        if (widgets_.size() < kMaxWidgets) addWidget(w);
    setEncoder(focusId, ours, editing);
}

void Screen::addWidget(JsonObjectConst w)
{
    Widget it{w["id"] | "", w["type"] | "", nullptr, nullptr};
    const char* words = w["text"] | "";
    if (it.type == "label") {
        it.control = it.label = text(column_, "");
        lv_obj_set_width(it.label, LV_PCT(100));
    } else if (it.type == "button") {
        it.control = lv_button_create(column_);
        lv_obj_set_style_pad_hor(it.control, CP_S(14), 0);
        lv_obj_set_height(it.control, CP_S(30));
        lv_obj_set_style_bg_color(it.control, lv_color_hex(0x3C3C3C), 0);
        lv_obj_set_style_radius(it.control, CP_S(6), 0);
        it.label = text(it.control, "");
        lv_obj_center(it.label);
    } else if (it.type == "slider" || it.type == "bar" || it.type == "switch" || it.type == "list") {
        const bool wide = it.type == "slider" || it.type == "bar";
        lv_obj_t* row = box(column_, wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_all(row, CP_S(4), 0);
        if (it.type == "slider") lv_obj_set_style_pad_bottom(row, CP_S(8), 0);      // the knob and the focus
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        if (*words) {
            it.label = text(row, "");
            if (wide) lv_obj_set_width(it.label, LV_PCT(100));
            else lv_obj_set_flex_grow(it.label, 1);
        }
        it.control = it.type == "slider" ? lv_slider_create(row) : it.type == "bar" ? lv_bar_create(row)
                     : it.type == "switch" ? lv_switch_create(row) : lv_dropdown_create(row);
        if (wide) {
            lv_obj_set_size(it.control, LV_PCT(96), CP_S(10));
            lv_obj_set_style_bg_color(it.control, lv_color_hex(0x3C3C3C), LV_PART_MAIN);
            lv_obj_set_style_bg_color(it.control, CROSSPAD_THEME_PRIMARY, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(it.control, lv_color_white(), LV_PART_KNOB);
        } else if (it.type == "switch") {
            lv_obj_set_size(it.control, CP_S(44), CP_S(24));
        } else {
            lv_obj_set_size(it.control, CP_S(140), CP_S(30));
            lv_obj_set_style_pad_ver(it.control, CP_S(6), 0);
            lv_obj_set_style_text_font(it.control, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_font(lv_dropdown_get_list(it.control), &lv_font_montserrat_14, 0);
            lv_obj_add_event_cb(it.control, onListOpens, LV_EVENT_READY, nullptr);
        }
    } else {
        app_.print("[crosspad] ui: no widget is of type \"" + it.type + "\"");
        return;
    }
    if (it.type != "label" && it.type != "bar") {
        // Every state the theme has an outline of its own for
        for (const lv_state_t state : {LV_STATE_FOCUSED, LV_STATE_FOCUS_KEY, LV_STATE_EDITED}) {
            const bool turned = state == LV_STATE_EDITED;
            lv_obj_set_style_outline_color(it.control, turned ? CROSSPAD_THEME_PRIMARY : lv_color_white(), state);
            lv_obj_set_style_outline_opa(it.control, LV_OPA_COVER, state);
            lv_obj_set_style_outline_width(it.control, CP_S(2), state);
            lv_obj_set_style_outline_pad(it.control, CP_S(it.type == "slider" ? 5 : 2), state);
        }
        lv_obj_add_flag(it.control, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
        lv_obj_add_event_cb(it.control, onWidget, it.type == "button" ? LV_EVENT_CLICKED : LV_EVENT_VALUE_CHANGED,
                            nullptr);
        lv_group_add_obj(group_, it.control);
    }
    if (it.type == "slider" || it.type == "bar") {
        const int low = w["min"] | 0, high = w["max"] | 100;
        if (it.type == "slider") lv_slider_set_range(it.control, low, std::max(low + 1, high));
        else lv_bar_set_range(it.control, low, std::max(low + 1, high));
    }
    apply(it, w);
    widgets_.push_back(std::move(it));
}

/// The text, the items and the value @p from holds; the rest stays.
void Screen::apply(const Widget& w, JsonObjectConst from)
{
    if (w.label && from["text"].is<const char*>()) lv_label_set_text(w.label, from["text"]);
    if (w.type == "list" && from["items"].is<JsonArrayConst>()) {
        std::string options;
        for (JsonVariantConst item : from["items"].as<JsonArrayConst>())
            options += (options.empty() ? "" : "\n") + item.as<std::string>();
        lv_dropdown_set_options(w.control, options.c_str());
    }
    if (from["value"].isNull()) return;
    const int value = from["value"].is<bool>() ? from["value"].as<bool>() : from["value"].as<int>();
    if (w.type == "slider") lv_slider_set_value(w.control, value, LV_ANIM_OFF);
    else if (w.type == "bar") lv_bar_set_value(w.control, value, LV_ANIM_OFF);
    else if (w.type == "switch") lv_obj_set_state(w.control, LV_STATE_CHECKED, value != 0);
    else if (w.type == "list") lv_dropdown_set_selected(w.control, static_cast<uint32_t>(std::max(value, 0)));
}

void Screen::setWidget(JsonObjectConst from)
{
    const std::string id = from["id"] | "";
    for (const Widget& w : widgets_) {
        if (w.id != id) continue;
        apply(w, from);
        return;
    }
    app_.print("[crosspad] set: no widget has the id \"" + id + "\"");
}

void Screen::onWidget(lv_event_t* e)
{
    lv_obj_t* o = lv_event_get_current_target_obj(e);
    if (!s_screen) return;
    for (const Widget& w : s_screen->widgets_) {
        if (w.control != o || w.id.empty()) continue;
        JsonDocument m;
        m["t"] = "widget";
        m["id"] = w.id;
        m["value"] = w.type == "slider" ? static_cast<int>(lv_slider_get_value(o))
                     : w.type == "list" ? static_cast<int>(lv_dropdown_get_selected(o))
                     : w.type == "switch" ? static_cast<int>(lv_obj_has_state(o, LV_STATE_CHECKED)) : 1;
        s_screen->send(m);
        return;
    }
}

/// To the side with more room on the panel: LVGL looks at the display, which
/// in the device's window goes on below it.
void Screen::onListOpens(lv_event_t* e)
{
    lv_obj_t* o = lv_event_get_current_target_obj(e);
    if (!s_screen) return;
    lv_area_t at, panel;
    lv_obj_get_coords(o, &at);
    lv_obj_get_coords(s_screen->root_, &panel);
    const int32_t above = at.y1 - panel.y1, below = panel.y2 - at.y2;
    lv_dropdown_set_dir(o, above > below ? LV_DIR_TOP : LV_DIR_BOTTOM);
    lv_obj_set_style_max_height(lv_dropdown_get_list(o), std::max(above, below), 0);
}

/* ── The encoder ─────────────────────────────────────────────────────── */

/// The widgets have it when there is one to turn it to, else the app itself.
/// @p take: the focus goes to the widget @p focusId, or the first.
void Screen::setEncoder(const std::string& focusId, bool take, bool editing)
{
    lv_obj_t* to = nullptr;
    bool found = false;
    for (const Widget& w : widgets_) {
        if (lv_obj_get_group(w.control) != group_ || found) continue;
        found = !focusId.empty() && w.id == focusId;
        if (found || !to) to = w.control;
    }
    if (input_ && to) lv_group_remove_obj(input_);
    else if (input_ && !lv_obj_get_group(input_)) lv_group_add_obj(group_, input_);
    if (!to) {
        to = input_;
        editing = true;
    } else {
        editing = editing && found;
    }
    if (!take || !to) return;
    lv_group_focus_obj(to);
    lv_group_set_editing(group_, editing);
}

void Screen::onInput(lv_event_t* e)
{
    auto* self = static_cast<Screen*>(lv_event_get_user_data(e));
    if (s_screen.get() != self) return;
    JsonDocument m;
    switch (lv_event_get_code(e)) {
        case LV_EVENT_KEY: {
            const uint32_t key = lv_event_get_key(e);
            if (key != LV_KEY_LEFT && key != LV_KEY_RIGHT) return;
            m["t"] = "encoder";
            m["step"] = key == LV_KEY_RIGHT ? 1 : -1;
            break;
        }
        case LV_EVENT_PRESSED:
        case LV_EVENT_RELEASED:
            m["t"] = "button";
            m["pressed"] = lv_event_get_code(e) == LV_EVENT_PRESSED;
            break;
        case LV_EVENT_FOCUSED:      // back from the top bar's keys
            if (!self->leaving_) lv_group_set_editing(self->group_, true);
            return;
        default:
            return;
    }
    self->send(m);
}

/// The power click leaves the app: it is not spent on the edit mode input_
/// keeps the group in.
bool Screen::onPowerBack(void* user)
{
    auto* self = static_cast<Screen*>(user);
    if (self->input_ && lv_group_get_focused(self->group_) == self->input_) {
        self->leaving_ = true;
        lv_group_set_editing(self->group_, false);
        self->leaving_ = false;
    }
    return false;
}

/* ── The canvas ──────────────────────────────────────────────────────── */

/// The display's own pixels under the widgets, black.
void Screen::makeCanvas()
{
    struct Pixels {
        lv_draw_buf_t buf{};
        std::vector<uint8_t> data;
    };
    lv_obj_update_layout(root_);
    const auto w = static_cast<uint32_t>(lv_obj_get_width(root_)), h = static_cast<uint32_t>(lv_obj_get_height(root_));
    const uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
    auto* p = new Pixels;
    p->data.resize(size_t{stride} * h);
    lv_draw_buf_init(&p->buf, w, h, LV_COLOR_FORMAT_RGB565, stride, p->data.data(), stride * h);
    pixels_ = &p->buf;
    canvas_ = lv_canvas_create(root_);
    lv_canvas_set_draw_buf(canvas_, pixels_);
    lv_obj_move_background(canvas_);
    lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(canvas_, onCanvas, LV_EVENT_ALL, nullptr);
    // The canvas may be drawn once more after this Screen has gone.
    lv_obj_add_event_cb(canvas_, [](lv_event_t* e) { delete static_cast<Pixels*>(lv_event_get_user_data(e)); },
                        LV_EVENT_DELETE, p);
}

void Screen::draw(const Message& m)
{
    if (!canvas_) makeCanvas();
    const int w = static_cast<int>(pixels_->header.w), h = static_cast<int>(pixels_->header.h);
    const int cw = m.doc["cw"] | cp_unscale(w), ch = m.doc["ch"] | cp_unscale(h);
    if (cw <= 0 || ch <= 0) return;
    const Picture c = blit(reinterpret_cast<uint16_t*>(pixels_->data), static_cast<int>(pixels_->header.stride / 2),
                           w, h, m.picture, cw, ch);
    lv_area_t at;
    lv_obj_get_coords(canvas_, &at);
    const lv_area_t changed{at.x1 + c.x, at.y1 + c.y, at.x1 + c.x + c.w - 1, at.y1 + c.y + c.h - 1};
    if (c.w > 0) lv_obj_invalidate_area(canvas_, &changed);
}

void Screen::onCanvas(lv_event_t* e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const bool down = code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING;
    if (!down && code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    lv_obj_t* o = lv_event_get_current_target_obj(e);
    lv_indev_t* finger = lv_indev_active();
    if (!s_screen || s_screen->canvas_ != o || !finger || lv_indev_get_type(finger) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t moved;
    lv_indev_get_vect(finger, &moved);
    if (code == LV_EVENT_PRESSING && !moved.x && !moved.y) return;
    lv_point_t p;
    lv_indev_get_point(finger, &p);
    lv_area_t at;
    lv_obj_get_coords(o, &at);
    JsonDocument m;
    m["t"] = "touch";
    m["x"] = cp_unscale(p.x - at.x1);
    m["y"] = cp_unscale(p.y - at.y1);
    m["pressed"] = down;
    s_screen->send(m);
}

/* ── Pads ────────────────────────────────────────────────────────────── */

void Screen::padsOurs(bool ours)
{
    padsOurs_ = ours;
    if (ours) paintLeds();
}

void Screen::paintLeds()
{
    auto& pm = crosspad::getPadManager();
    for (uint8_t i = 0; i < 16; i++) {
        if (leds_[i] < 0) pm.clearPadColor(i);
        else pm.setPadColor(i, uint8_t(leds_[i] >> 16), uint8_t(leds_[i] >> 8), uint8_t(leds_[i]));
    }
}

void Screen::setLeds(JsonArrayConst colors)
{
    size_t i = 0;
    for (JsonVariantConst c : colors) {
        if (i == leds_.size()) break;
        const char* hex = c | "";
        leds_[i++] = *hex == '#' ? static_cast<int32_t>(std::strtoul(hex + 1, nullptr, 16) & 0xFFFFFF) : -1;
    }
    if (padsOurs_) paintLeds();     // else when the screen over us gives the pads back
}

void Screen::note(int pad, int velocity)
{
    if (pad < 0 || pad > 15) return;
    auto& pm = crosspad::getPadManager();
    const auto bit = static_cast<uint16_t>(1u << pad);
    if (velocity > 0) pm.handlePadPress(uint8_t(pad), uint8_t(std::min(velocity, 127)), crosspad::EventSource::App);
    else pm.handlePadRelease(uint8_t(pad), crosspad::EventSource::App);
    held_ = static_cast<uint16_t>(velocity > 0 ? held_ | bit : held_ & ~bit);
}

void Screen::releaseNotes()
{
    for (int i = 0; i < 16; i++)
        if (held_ & (1u << i)) note(i, 0);
}

} // namespace

bool loadProcessApp(const InstalledApp&, crosspad::AppEntry& entry, std::string&)
{
    auto& pads = crosspad::getPadManager();
    if (!pads.getPadLogic(kPadLogic)) pads.registerPadLogic(kPadLogic, std::make_shared<Pads>());
    entry.padLogic = kPadLogic;
    entry.createLVGL = [](lv_obj_t* parent, App* a) -> lv_obj_t* {
        InstalledApp* app = findInstalled(a->getName());
        if (!app) return nullptr;
        s_screen = std::make_unique<Screen>(*app, *a, parent);
        return s_screen->root();
    };
    entry.destroyLVGL = [](lv_obj_t* root) {
        s_screen.reset();
        if (root) lv_obj_delete_async(root);
    };
    return true;
}

void endClosedProcess()
{
    const auto link = s_closing.lock();
    if (!link || link->waitEnded(500)) return;
    link->kill();
    link->waitEnded(500);
}

} // namespace pc_apps
