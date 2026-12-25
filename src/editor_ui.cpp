#include "editor_ui.h"

#include "comp_plugin.h"
#include "editor_platform.h"
#include "embedded_files.h"
#include "factory_presets.h"
#include "plugin_info.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace ocomp
{

namespace
{
constexpr ImU32 Rgb(uint32_t rgb, float a = 1.0f)
{
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(a * 255.0f + 0.5f));
}
ImVec4 Col4(uint32_t rgb, float a = 1.0f) { return ImGui::ColorConvertU32ToFloat4(Rgb(rgb, a)); }

// a brushed light panel, ink, dark displays; teal for what is set, orange for what is taken away
constexpr uint32_t kPanel = 0xD6D9D8;
constexpr uint32_t kPanelLight = 0xE8EAEA;
constexpr uint32_t kPanelDark = 0xBDC3C2;
constexpr uint32_t kLine = 0x9DA6A5;
constexpr uint32_t kInk = 0x1D2526;
constexpr uint32_t kInkSoft = 0x4F5C5D;
constexpr uint32_t kDisplay = 0x161D20;
constexpr uint32_t kDisplayText = 0xA3B8B9;
constexpr uint32_t kSpectrum = 0x6F8C92;
constexpr uint32_t kCurve = 0xEAF5F3;
constexpr uint32_t kAccent = 0x12A08F;
constexpr uint32_t kReduction = 0xFF7A2F;
constexpr uint32_t kClip = 0xE0301E;

constexpr float kLowDb = -54, kHighDb = 6; ///< the levels' scale, which is the threshold's range
constexpr float kEqViewDb = 21;            ///< the EQ graph shows +-21 dB
constexpr float kSpectrumFloor = -90;      ///< dB at the EQ graph's bottom
constexpr double kPi = 3.14159265358979323846;

float LevelPosition(float db) { return std::clamp((db - kLowDb) / (kHighDb - kLowDb), 0.0f, 1.0f); }
/// Down from the top, wider for the first decibels.
float ReductionPosition(float db) { return std::sqrt(std::clamp(db / 60.0f, 0.0f, 1.0f)); }
float ToDb(float v) { return v > 1e-7f ? 20.0f * std::log10(v) : -140.0f; }

void Fft(std::vector<std::complex<float>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = -2.0 * kPi / double(len);
        const std::complex<double> step(std::cos(angle), std::sin(angle));
        std::complex<double> w(1, 0);
        for (size_t k = 0; k < len / 2; ++k, w *= step)
        {
            const std::complex<float> wf(w);
            for (size_t i = k; i < n; i += len)
            {
                const std::complex<float> u = a[i], v = a[i + len / 2] * wf;
                a[i] = u + v;
                a[i + len / 2] = u - v;
            }
        }
    }
}
} // namespace

EditorUi::EditorUi(CompPlugin& plugin, void* nativeWindow) : m_plugin(plugin), m_native(nativeWindow) {}

void EditorUi::SetupFontsAndStyle(float scale, float rasterizerDensity)
{
    m_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    // file names in messages may be in any of these
    static const ImWchar ranges[] = {0x0020, 0x017F, 0x0370, 0x052F, 0x2010, 0x2026, 0x20AC, 0x20AC, 0x2212, 0x2212, 0};
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.RasterizerDensity = rasterizerDensity; // glyphs at the display's pixel density (Retina)
    auto add = [&](EmbeddedFile file, float px) {
        return io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(file.data), int(file.size), std::round(px * scale), &cfg, ranges);
    };
    m_fontText = add(embedded::FontMedium(), 15.0f);
    m_fontSmall = add(embedded::FontMedium(), 13.0f);
    m_fontTitle = add(embedded::FontSemiBold(), 20.0f);
    m_fontStrong = add(embedded::FontSemiBold(), 15.0f);
    io.FontDefault = m_fontText;
    io.Fonts->Build();

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowRounding = 0;
    st.PopupRounding = 4;
    st.FrameRounding = 3;
    st.WindowBorderSize = 0;
    st.PopupBorderSize = 1;
    st.WindowPadding = ImVec2(8, 8);
    st.FramePadding = ImVec2(8, 4);
    st.ItemSpacing = ImVec2(8, 5);
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = Col4(kInk);
    c[ImGuiCol_TextDisabled] = Col4(kInkSoft);
    c[ImGuiCol_WindowBg] = Col4(kPanel);
    c[ImGuiCol_PopupBg] = Col4(0xF3F4F4);
    c[ImGuiCol_Border] = Col4(kLine);
    c[ImGuiCol_FrameBg] = Col4(0xFFFFFF);
    c[ImGuiCol_FrameBgHovered] = Col4(0xFFFFFF);
    c[ImGuiCol_FrameBgActive] = Col4(0xFFFFFF);
    c[ImGuiCol_Header] = Col4(kAccent, 0.25f);
    c[ImGuiCol_HeaderHovered] = Col4(kInk, 0.10f);
    c[ImGuiCol_HeaderActive] = Col4(kInk, 0.18f);
    c[ImGuiCol_Separator] = Col4(kLine);
    c[ImGuiCol_TextSelectedBg] = Col4(kAccent, 0.35f);
    c[ImGuiCol_CheckMark] = Col4(kInk);
    c[ImGuiCol_NavHighlight] = Col4(kAccent, 0.6f);
    st.ScaleAllSizes(scale);
}

// =====================================================================================
// widgets
// =====================================================================================

void EditorUi::Text(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 color, const char* text, float alignX, float alignY) const
{
    const ImVec2 size = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text);
    dl->AddText(f, f->FontSize, ImVec2(std::floor(pos.x - size.x * alignX), std::floor(pos.y - size.y * alignY)), color, text);
}

bool EditorUi::TextButton(const char* id, const char* label, Rect r, bool lit, bool enabled)
{
    ImGui::SetCursorScreenPos(ImVec2(r.x, r.y));
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(r.w, r.h));
    ImGui::EndDisabled();
    const bool hover = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(r.x, r.y), b(r.x + r.w, r.y + r.h);
    dl->AddRectFilled(a, b, lit ? Rgb(kInk) : down ? Rgb(kPanelDark) : hover ? Rgb(0xF6F7F7) : Rgb(kPanelLight), S(3));
    dl->AddRect(a, b, lit ? Rgb(kInk) : Rgb(kLine), S(3));
    Text(dl, m_fontText, ImVec2(r.x + r.w / 2, r.y + r.h / 2), lit ? Rgb(0xFFFFFF) : Rgb(kInk, enabled ? 1.0f : 0.4f), label, 0.5f, 0.5f);
    return clicked;
}

bool EditorUi::ArrowButton(const char* id, Rect r, bool right)
{
    const bool clicked = TextButton(id, "", r, false);
    const float cx = r.x + r.w / 2, cy = r.y + r.h / 2, d = S(right ? 3.5f : -3.5f);
    ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - d, cy - S(5)), ImVec2(cx + d, cy), ImVec2(cx - d, cy + S(5)), Rgb(kInk));
    return clicked;
}

void EditorUi::Panel(Rect r) { ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), Rgb(kPanelLight, 0.75f), S(4)); }

/// For the last item.
void EditorUi::Tip(const char* text) const
{
    if (text && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", text);
}

void EditorUi::DragParam(uint32_t id, float perPixel)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated())
    {
        m_dragPosition = ToNorm(id, m_plugin.Value(id));
        m_plugin.BeginGesture(id);
    }
    if (ImGui::IsItemActive() && io.MouseDelta.y != 0)
    {
        m_dragPosition = std::clamp(m_dragPosition - io.MouseDelta.y * perPixel * (io.KeyShift ? 0.1 : 1.0), RangeOf(id).min < 0 ? -0.07 : 0.0, 1.0);
        m_plugin.SetFromUi(id, FromNorm(id, m_dragPosition));
    }
    if (ImGui::IsItemDeactivated()) m_plugin.EndGesture(id);
    if (!ImGui::IsItemHovered()) return;
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsMouseDoubleClicked(0))
    {
        m_dragPosition = ToNorm(id, DefaultOf(id));
        m_plugin.SetFromUi(id, DefaultOf(id));
    }
    if (ImGui::IsMouseClicked(1)) OpenValueEntry(id);
    if (io.MouseWheel != 0 && !ImGui::IsItemActive())
        m_plugin.ChangeFromUi(id, FromNorm(id, ToNorm(id, m_plugin.Value(id)) + io.MouseWheel * (io.KeyShift ? 0.002 : 0.02)));
}

void EditorUi::OpenValueEntry(uint32_t id)
{
    m_entryId = id;
    m_entryOpen = true;
    std::snprintf(m_entryText, sizeof m_entryText, "%s", ParamText(id, m_plugin.Value(id)).c_str());
}

void EditorUi::DrawValueEntry()
{
    if (m_entryOpen)
    {
        ImGui::OpenPopup("value");
        ImGui::SetNextWindowPos(ImGui::GetIO().MousePos, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    }
    if (!ImGui::BeginPopup("value")) return;
    ImGui::TextUnformatted(ParamName(m_entryId).c_str());
    if (m_entryOpen) ImGui::SetKeyboardFocusHere();
    m_entryOpen = false;
    ImGui::SetNextItemWidth(S(110));
    if (ImGui::InputText("##v", m_entryText, sizeof m_entryText, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
    {
        double v = 0;
        if (ParamFromText(m_entryId, m_entryText, &v)) m_plugin.ChangeFromUi(m_entryId, v);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorUi::ValueText(uint32_t id, ImVec2 center, float width, bool enabled)
{
    ImGui::PushID(int(id));
    const float h = m_fontSmall->FontSize + S(2);
    ImGui::SetCursorScreenPos(ImVec2(center.x - width / 2, center.y - h / 2));
    if (ImGui::InvisibleButton("text", ImVec2(width, h))) OpenValueEntry(id);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    ImGui::PopID();
    Text(ImGui::GetWindowDrawList(), m_fontSmall, center, Rgb(kInk, enabled ? 1.0f : 0.45f), ParamText(id, m_plugin.Value(id)).c_str(), 0.5f, 0.5f);
}

void EditorUi::DragText(uint32_t id, const char* prefix, ImVec2 center, float width, bool enabled)
{
    ImGui::PushID(int(id));
    const float h = S(20);
    ImGui::SetCursorScreenPos(ImVec2(center.x - width / 2, center.y - h / 2));
    ImGui::InvisibleButton("drag", ImVec2(width, h));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    DragParam(id, 1.0f / S(180));
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(center.x - width / 2, center.y - h / 2), ImVec2(center.x + width / 2, center.y + h / 2), hot ? Rgb(0xFFFFFF) : Rgb(0xFFFFFF, 0.55f), S(3));
    Text(dl, m_fontSmall, center, Rgb(kInk, enabled ? 1.0f : 0.5f), (prefix + ParamText(id, m_plugin.Value(id))).c_str(), 0.5f, 0.5f);
}

void EditorUi::Knob(uint32_t id, ImVec2 c, float radius, bool enabled)
{
    ImGui::PushID(int(id));
    ImGui::SetCursorScreenPos(ImVec2(c.x - radius, c.y - radius));
    ImGui::InvisibleButton("knob", ImVec2(radius * 2, radius * 2));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    DragParam(id, 1.0f / S(180));
    ImGui::PopID();

    const float a0 = float(kPi * 0.75), a1 = float(kPi * 2.25), at = a0 + (a1 - a0) * float(std::clamp(ToNorm(id, m_plugin.Value(id)), 0.0, 1.0));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float alpha = enabled ? 1.0f : 0.4f;
    dl->PathArcTo(c, radius - S(1.5f), a0, a1, 40);
    dl->PathStroke(Rgb(kLine, 0.7f * alpha), 0, S(2.5f));
    if (at - a0 > 0.01f)
    {
        dl->PathArcTo(c, radius - S(1.5f), a0, at, 40);
        dl->PathStroke(Rgb(kAccent, alpha), 0, S(2.5f));
    }
    const float body = radius - S(5);
    dl->AddCircleFilled(ImVec2(c.x, c.y + S(1.5f)), body, Rgb(kInk, 0.18f * alpha), 32);
    dl->AddCircleFilled(c, body, hot ? Rgb(0x3A474B) : Rgb(kInk, enabled ? 1.0f : 0.5f), 32);
    const ImVec2 dir(std::cos(at), std::sin(at));
    dl->AddLine(ImVec2(c.x + dir.x * body * 0.35f, c.y + dir.y * body * 0.35f), ImVec2(c.x + dir.x * body * 0.88f, c.y + dir.y * body * 0.88f),
                Rgb(0xFFFFFF, enabled ? 1.0f : 0.7f), S(2));
}

/// Label, knob and value; 72 high.
void EditorUi::KnobCell(uint32_t id, const char* label, Rect r, const char* tip, bool enabled)
{
    const float cx = r.x + r.w / 2;
    Text(ImGui::GetWindowDrawList(), m_fontSmall, ImVec2(cx, r.y + S(7)), Rgb(kInkSoft, enabled ? 1.0f : 0.6f), label, 0.5f, 0.5f);
    Knob(id, ImVec2(cx, r.y + S(36)), S(19), enabled);
    Tip(tip);
    ValueText(id, ImVec2(cx, r.y + S(63)), r.w - S(2), enabled);
}

void EditorUi::Fader(uint32_t id, Rect t)
{
    ImGui::PushID(int(id));
    const float grab = S(9); // half the cap's height
    ImGui::SetCursorScreenPos(ImVec2(t.x, t.y - grab));
    ImGui::InvisibleButton("fader", ImVec2(t.w, t.h + grab * 2));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    DragParam(id, 1.0f / t.h);
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = t.x + t.w / 2, y = t.y + t.h * (1.0f - float(ToNorm(id, m_plugin.Value(id))));
    dl->AddRectFilled(ImVec2(cx - S(2), t.y), ImVec2(cx + S(2), t.y + t.h), Rgb(kInk, 0.75f), S(2));
    const float w = std::min(S(11), t.w / 2);
    const ImVec2 a(cx - w, y - grab), b(cx + w, y + grab);
    dl->AddRectFilled(ImVec2(a.x, a.y + S(2)), ImVec2(b.x, b.y + S(2)), Rgb(kInk, 0.2f), S(3));
    dl->AddRectFilled(a, b, hot ? Rgb(0x3A474B) : Rgb(kInk), S(3));
    dl->AddLine(ImVec2(a.x + S(3), y), ImVec2(b.x - S(3), y), Rgb(0xFFFFFF), S(1.5f));
}

/// A switch with all its positions in view. labels / tips: per position; null for the parameter's own names.
void EditorUi::Segments(uint32_t id, Rect r, const char* const* labels, const char* const* tips)
{
    int count = 0;
    while (StepName(id, count)) ++count;
    const int now = int(m_plugin.Value(id));
    const float gap = S(3), w = (r.w - gap * float(count - 1)) / float(count);
    ImGui::PushID(int(id));
    for (int i = 0; i < count; ++i)
    {
        ImGui::PushID(i);
        if (TextButton("step", labels ? labels[i] : StepName(id, i), {r.x + (w + gap) * float(i), r.y, w, r.h}, now == i) && now != i) m_plugin.ChangeFromUi(id, i);
        if (tips) Tip(tips[i]);
        ImGui::PopID();
    }
    ImGui::PopID();
}

void EditorUi::LevelBar(Rect r, float db) const
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), Rgb(kDisplay), S(2));
    const float full = LevelPosition(db), zero = LevelPosition(0);
    const float y = r.y + r.h * (1 - full), yZero = r.y + r.h * (1 - zero);
    if (full > 0) dl->AddRectFilled(ImVec2(r.x + S(1), std::max(y, yZero)), ImVec2(r.x + r.w - S(1), r.y + r.h), Rgb(0x57C9BB));
    if (full > zero) dl->AddRectFilled(ImVec2(r.x + S(1), y), ImVec2(r.x + r.w - S(1), yZero), Rgb(kClip));
}

void EditorUi::MaxBox(const char* id, Rect r, float& db, bool reduction)
{
    ImGui::SetCursorScreenPos(ImVec2(r.x, r.y));
    if (ImGui::InvisibleButton(id, ImVec2(r.w, r.h))) db = -140;
    Tip("The highest value so far. Click to start again.");
    char t[16] = "\xE2\x80\x93";
    if (db > (reduction ? 0.05f : -99.0f)) std::snprintf(t, sizeof t, "%.1f", reduction ? -db : db);
    const bool over = !reduction && db > 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), over ? Rgb(kClip) : Rgb(kDisplay), S(2));
    Text(dl, m_fontSmall, ImVec2(r.x + r.w / 2, r.y + r.h / 2), over ? Rgb(0xFFFFFF) : Rgb(kCurve), t, 0.5f, 0.5f);
}

void EditorUi::Say(const std::string& message)
{
    m_message = message;
    m_messageUntil = ImGui::GetTime() + 5.0;
}

// =====================================================================================
// the header
// =====================================================================================

void EditorUi::LoadFactory(int index)
{
    const int n = FactoryPresetCount();
    m_plugin.LoadFactory((index % n + n) % n);
}

void EditorUi::DrawHeader(Rect r)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = S(26), y = r.y + (r.h - h) / 2;
    Text(dl, m_fontTitle, ImVec2(r.x, r.y + r.h / 2), Rgb(kInk), OCOMP_NAME, 0, 0.5f);

    // the preset
    std::string name = "Presets";
    if (const FactoryPreset* p = GetFactoryPreset(m_plugin.FactoryIndex())) name = std::string(p->group) + ": " + p->name;
    else if (!m_plugin.FileName().empty()) name = m_plugin.FileName();
    if (m_plugin.PresetEdited()) name += " *";
    float x = r.x + S(170);
    const int now = m_plugin.FactoryIndex();
    if (ArrowButton("previous", {x, y, S(24), h}, false)) LoadFactory(now < 0 ? -1 : now - 1);
    Tip("The preset before");
    x += S(27);
    const float w = S(300);
    ImGui::PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
    if (TextButton("preset", name.c_str(), {x, y, w, h}, false)) ImGui::OpenPopup("preset menu");
    ImGui::PopClipRect();
    DrawPresetMenu();
    x += w + S(3);
    if (ArrowButton("next", {x, y, S(24), h}, true)) LoadFactory(now + 1);
    Tip("The next preset");
    x += S(36);

    if (ImGui::GetTime() < m_messageUntil)
    {
        ImGui::PushClipRect(ImVec2(x, r.y), ImVec2(r.x + r.w - S(134), r.y + r.h), true);
        Text(dl, m_fontText, ImVec2(x, r.y + r.h / 2), Rgb(kInk), m_message.c_str(), 0, 0.5f);
        ImGui::PopClipRect();
    }

    const bool bypass = m_now.bypass;
    if (TextButton("bypass", "Bypass", {r.x + r.w - S(66), y, S(66), h}, bypass)) m_plugin.ChangeFromUi(kParamBypass, bypass ? 0 : 1);
    if (TextButton("view", "View", {r.x + r.w - S(124), y, S(52), h}, false)) ImGui::OpenPopup("view menu");
    DrawViewMenu();
}

void EditorUi::DrawPresetMenu()
{
    if (!ImGui::BeginPopup("preset menu")) return;
    for (int i = 0; const FactoryPreset* first = GetFactoryPreset(i);)
    {
        int end = i;
        while (GetFactoryPreset(end) && !std::strcmp(GetFactoryPreset(end)->group, first->group)) ++end;
        if (ImGui::BeginMenu(first->group))
        {
            for (int k = i; k < end; ++k)
                if (ImGui::MenuItem(GetFactoryPreset(k)->name, nullptr, k == m_plugin.FactoryIndex())) m_plugin.LoadFactory(k);
            ImGui::EndMenu();
        }
        i = end;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Open preset\xE2\x80\xA6")) m_pick = Pick::Open;
    if (ImGui::MenuItem("Save preset\xE2\x80\xA6")) m_pick = Pick::Save;
    ImGui::Separator();
    ImGui::TextDisabled("Files of the original plug-in\n(.fxp, .fxb) open too.");
    ImGui::EndPopup();
}

void EditorUi::DrawViewMenu()
{
    if (!ImGui::BeginPopup("view menu")) return;
    ImGui::TextDisabled("Interface size");
    for (int percent : {75, 100, 125, 150, 200})
    {
        char label[16];
        std::snprintf(label, sizeof label, "%d%%", percent);
        if (ImGui::Selectable(label, std::fabs(m_plugin.UiZoom() * 100 - percent) < 0.5)) m_plugin.SetUiZoom(percent / 100.0);
    }
    ImGui::Separator();
    ImGui::TextDisabled("%s %s\n(c) 2007-%s %s\nOpen source, MIT license", OCOMP_NAME, OCOMP_VERSION, OCOMP_YEAR, OCOMP_VENDOR);
    if (ImGui::Selectable("Web page")) platform::OpenUrl(OCOMP_URL);
    ImGui::EndPopup();
}

// =====================================================================================
// levels
// =====================================================================================

void EditorUi::ReadMeters()
{
    Monitor& watch = m_plugin.Watch();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    auto rise = [&](MeterValue& m, float db, float fallPerSecond) {
        m.now = std::max(db, m.now - fallPerSecond * dt);
        m.max = std::max(m.max, db);
    };
    for (size_t ch = 0; ch < 2; ++ch)
    {
        rise(m_in[ch], ToDb(watch.in[ch].exchange(0, std::memory_order_relaxed)), 26);
        rise(m_out[ch], ToDb(watch.out[ch].exchange(0, std::memory_order_relaxed)), 26);
    }
    rise(m_detector, ToDb(watch.detector.exchange(0, std::memory_order_relaxed)), 40);
    rise(m_reduction, std::max(0.0f, -ToDb(watch.gain.exchange(1, std::memory_order_relaxed))), 40);
}

void EditorUi::DrawInput(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = r.x + r.w / 2, top = r.y + S(50), h = r.h - S(50) - S(34);
    Text(dl, m_fontStrong, ImVec2(cx, r.y + S(14)), Rgb(kInk), "Input", 0.5f, 0.5f);
    const float x[2] = {r.x + S(14), r.x + r.w - S(26)};
    for (int ch = 0; ch < 2; ++ch)
    {
        const char id[] = {'i', char('0' + ch), 0};
        MaxBox(id, {x[ch] - S(8), r.y + S(26), S(28), S(16)}, m_in[ch].max);
        LevelBar({x[ch], top, S(12), h}, m_in[ch].now);
    }
    const Rect track{cx - S(13), top + S(9), S(26), h - S(18)};
    for (int db = -40; db <= 40; db += 10)
    {
        const float y = track.y + track.h * float(40 - db) / 80.0f, w = S(db % 20 ? 3.0f : 5.0f);
        for (float side : {-1.0f, 1.0f}) dl->AddLine(ImVec2(cx + side * S(13), y), ImVec2(cx + side * (S(13) + w), y), Rgb(kInkSoft), S(1));
    }
    Fader(kParamInput, track);
    Tip("Input gain");
    ValueText(kParamInput, ImVec2(cx, r.y + r.h - S(17)), r.w - S(8));
}

void EditorUi::DrawThreshold(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = r.x + r.w / 2, top = r.y + S(50), h = r.h - S(50) - S(34);
    Text(dl, m_fontStrong, ImVec2(cx, r.y + S(14)), Rgb(kInk), "Threshold", 0.5f, 0.5f);
    const float bar = r.x + r.w - S(26), fader = r.x + S(26);
    MaxBox("d", {bar - S(10), r.y + S(26), S(32), S(16)}, m_detector.max);
    // one scale for the level the detector hears and the threshold
    LevelBar({bar, top + S(9), S(12), h - S(18)}, m_detector.now);
    const Rect track{fader - S(13), top + S(9), S(26), h - S(18)};
    for (int db = 0; db >= -48; db -= 12)
    {
        const float y = track.y + track.h * (1 - LevelPosition(float(db)));
        char t[8];
        std::snprintf(t, sizeof t, "%d", db);
        Text(dl, m_fontSmall, ImVec2((fader + S(11) + bar) / 2 + S(1), y), Rgb(kInkSoft), t, 0.5f, 0.5f);
    }
    Fader(kParamThreshold, track);
    Tip("The level from which the sound is compressed.\nBeside it: what the detector hears.");
    ValueText(kParamThreshold, ImVec2(cx, r.y + r.h - S(17)), r.w - S(8));
}

void EditorUi::DrawCurve(Rect r)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(r.x, r.y), b(r.x + r.w, r.y + r.h);
    dl->AddRectFilled(a, b, Rgb(kDisplay), S(4));
    ImGui::PushClipRect(a, b, true);
    auto xOf = [&](double db) { return r.x + r.w * float((db - kLowDb) / (kHighDb - kLowDb)); };
    auto yOf = [&](double db) { return b.y - r.h * float((db - kLowDb) / (kHighDb - kLowDb)); };
    for (int db = -48; db <= 0; db += 6)
    {
        const float light = db == 0 ? 0.35f : db % 12 ? 0.07f : 0.15f;
        dl->AddLine(ImVec2(xOf(db), a.y), ImVec2(xOf(db), b.y), Rgb(kDisplayText, light), S(1));
        dl->AddLine(ImVec2(a.x, yOf(db)), ImVec2(b.x, yOf(db)), Rgb(kDisplayText, light), S(1));
        if (db % 12) continue;
        char t[8];
        std::snprintf(t, sizeof t, "%d", db);
        Text(dl, m_fontSmall, ImVec2(xOf(db), b.y - S(2)), Rgb(kDisplayText, 0.7f), t, 0.5f, 1);
        if (db > -48) Text(dl, m_fontSmall, ImVec2(a.x + S(4), yOf(db)), Rgb(kDisplayText, 0.7f), t, 0, 0.5f);
    }
    dl->AddLine(ImVec2(a.x, b.y), ImVec2(b.x, a.y), Rgb(kDisplayText, 0.3f), S(1));

    auto out = [&](double db) { return db + GainDb(db, m_now.thresholdDb, m_now.ratio, m_now.kneeDb, m_now.rangeDb); };
    std::vector<ImVec2> line;
    const int steps = std::max(2, int(r.w / S(1.5f)));
    for (int i = 0; i <= steps; ++i)
    {
        const double db = kLowDb + double(kHighDb - kLowDb) * i / steps;
        line.push_back(ImVec2(xOf(db), std::min(yOf(out(db)), b.y + S(4))));
    }
    const ImDrawListFlags flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill; // neighbours share an edge
    for (size_t i = 1; i < line.size(); ++i) // what is taken away
    {
        const float d0 = b.y - (line[i - 1].x - a.x) * r.h / r.w, d1 = b.y - (line[i].x - a.x) * r.h / r.w;
        if (line[i].y - d1 + line[i - 1].y - d0 < 0.5f) continue;
        dl->AddQuadFilled(ImVec2(line[i - 1].x, d0), ImVec2(line[i].x, d1), line[i], line[i - 1], Rgb(kReduction, 0.20f));
    }
    dl->Flags = flags;
    const float dim = m_now.bypass ? 0.35f : 1.0f;
    dl->AddLine(ImVec2(xOf(m_now.thresholdDb), a.y), ImVec2(xOf(m_now.thresholdDb), b.y), Rgb(kReduction, 0.55f), S(1));
    dl->AddPolyline(line.data(), int(line.size()), Rgb(kCurve, dim), 0, S(2));
    if (m_detector.now > kLowDb) // where the sound is now
        dl->AddCircleFilled(ImVec2(xOf(std::min(m_detector.now, kHighDb)), yOf(out(std::min(m_detector.now, kHighDb)))), S(5), Rgb(kReduction), 20);
    if (m_now.bypass) Text(dl, m_fontStrong, ImVec2(r.x + r.w / 2, r.y + S(8)), Rgb(kReduction), "Bypassed", 0.5f, 0);
    ImGui::PopClipRect();
}

void EditorUi::DrawHistory(Rect r)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(r.x, r.y), b(r.x + r.w, r.y + r.h);
    dl->AddRectFilled(a, b, Rgb(kDisplay), S(4));
    ImGui::PushClipRect(a, b, true);
    auto yOf = [&](float db) { return b.y - r.h * std::clamp((db - kLowDb) / (kHighDb - kLowDb), 0.0f, 1.0f); };
    for (int db = -48; db <= 0; db += 12)
    {
        dl->AddLine(ImVec2(a.x, yOf(float(db))), ImVec2(b.x, yOf(float(db))), Rgb(kDisplayText, db ? 0.13f : 0.35f), S(1));
        char t[8];
        std::snprintf(t, sizeof t, "%d", db);
        Text(dl, m_fontSmall, ImVec2(b.x - S(5), yOf(float(db)) - S(1)), Rgb(kDisplayText, 0.6f), t, 1, 1);
    }
    const auto& monitor = m_plugin.Watch();
    const uint32_t written = monitor.written.load(std::memory_order_acquire);
    const float step = S(1.5f);
    const int columns = std::min(int(r.w / step) + 1, int(Monitor::kHistory) - 8);
    std::vector<ImVec2> in, out;
    for (int i = 0; i < columns; ++i)
    {
        const auto& m = monitor.history[(written - 1 - uint32_t(i)) % Monitor::kHistory];
        const float x = b.x - step * float(i);
        in.push_back(ImVec2(x, yOf(m.inDb.load(std::memory_order_relaxed))));
        out.push_back(ImVec2(x, yOf(m.outDb.load(std::memory_order_relaxed))));
    }
    auto area = [&](const std::vector<ImVec2>& line, ImU32 fill, ImU32 edge) {
        const ImDrawListFlags flags = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        for (size_t i = 1; i < line.size(); ++i)
            if (line[i].y < b.y || line[i - 1].y < b.y) dl->AddQuadFilled(line[i], line[i - 1], ImVec2(line[i - 1].x, b.y), ImVec2(line[i].x, b.y), fill);
        dl->Flags = flags;
        dl->AddPolyline(line.data(), int(line.size()), edge, 0, S(1.2f));
    };
    if (m_plugin.ShowInput()) area(in, Rgb(kReduction, 0.42f), Rgb(kReduction));
    if (m_plugin.ShowOutput()) area(out, m_plugin.ShowInput() ? Rgb(0x0F6C63) : Rgb(kAccent, 0.45f), Rgb(0x57C9BB));
    if (m_plugin.ShowInput() && m_plugin.ShowOutput()) dl->AddPolyline(in.data(), int(in.size()), Rgb(kReduction), 0, S(1.2f));
    const float y = yOf(float(m_now.thresholdDb));
    for (float x = a.x; x < b.x; x += S(9)) dl->AddLine(ImVec2(x, y), ImVec2(x + S(5), y), Rgb(kCurve, 0.8f), S(1));

    auto toggle = [&](const char* id, const char* label, float x, uint32_t color, bool on) {
        const ImVec2 p(x, a.y + S(8)), q(x + S(34), a.y + S(28));
        ImGui::SetCursorScreenPos(p);
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(q.x - p.x, q.y - p.y));
        dl->AddRectFilled(p, q, on ? Rgb(color) : Rgb(kDisplay, 0.8f), S(3));
        dl->AddRect(p, q, Rgb(color), S(3));
        Text(dl, m_fontText, ImVec2((p.x + q.x) / 2, (p.y + q.y) / 2), on ? Rgb(kDisplay) : Rgb(color), label, 0.5f, 0.5f);
        return clicked;
    };
    if (toggle("show in", "In", a.x + S(8), kReduction, m_plugin.ShowInput())) m_plugin.SetShown(!m_plugin.ShowInput(), m_plugin.ShowOutput());
    Tip("The level the detector hears, on or off in this picture");
    if (toggle("show out", "Out", a.x + S(46), 0x57C9BB, m_plugin.ShowOutput())) m_plugin.SetShown(m_plugin.ShowInput(), !m_plugin.ShowOutput());
    Tip("The same level after the compressor and the output gain, on or off");
    ImGui::PopClipRect();
}

void EditorUi::DrawReduction(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = r.x + r.w / 2, top = r.y + S(50), h = r.h - S(50) - S(14);
    Text(dl, m_fontStrong, ImVec2(cx, r.y + S(14)), Rgb(kInk), "Reduction", 0.5f, 0.5f);
    MaxBox("r", {cx - S(20), r.y + S(26), S(40), S(16)}, m_reduction.max, true);
    const float x = r.x + S(16);
    dl->AddRectFilled(ImVec2(x, top), ImVec2(x + S(14), top + h), Rgb(kDisplay), S(2));
    const float full = ReductionPosition(m_reduction.now);
    if (m_reduction.now > 0.02f) dl->AddRectFilled(ImVec2(x + S(1), top), ImVec2(x + S(13), top + h * full), Rgb(kReduction));
    for (int db : {0, 1, 3, 6, 12, 24, 40, 60})
    {
        const float y = top + h * ReductionPosition(float(db));
        char t[8];
        std::snprintf(t, sizeof t, "%d", -db);
        dl->AddLine(ImVec2(x + S(16), y), ImVec2(x + S(20), y), Rgb(kInkSoft), S(1));
        Text(dl, m_fontSmall, ImVec2(x + S(24), y), Rgb(kInkSoft), t, 0, 0.5f);
    }
}

void EditorUi::DrawOutput(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float top = r.y + S(50), h = r.h - S(50) - S(34), cx = r.x + S(58), dry = r.x + r.w - S(28);
    Text(dl, m_fontStrong, ImVec2(cx, r.y + S(14)), Rgb(kInk), "Output", 0.5f, 0.5f);
    Text(dl, m_fontStrong, ImVec2(dry, r.y + S(14)), Rgb(kInk), "Dry", 0.5f, 0.5f);
    const float x[2] = {cx - S(44), cx + S(32)};
    for (int ch = 0; ch < 2; ++ch)
    {
        const char id[] = {'o', char('0' + ch), 0};
        MaxBox(id, {x[ch] - S(8), r.y + S(26), S(28), S(16)}, m_out[ch].max);
        LevelBar({x[ch], top, S(12), h}, m_out[ch].now);
    }
    for (int k = 0; k < 2; ++k)
    {
        const float c = k ? dry : cx;
        const Rect track{c - S(13), top + S(9), S(26), h - S(18)};
        for (int db = -40; db <= 40; db += 10)
        {
            const float y = track.y + track.h * float(40 - db) / 80.0f, w = S(db % 20 ? 3.0f : 5.0f);
            for (float side : {-1.0f, 1.0f}) dl->AddLine(ImVec2(c + side * S(13), y), ImVec2(c + side * (S(13) + w), y), Rgb(kInkSoft), S(1));
        }
        const uint32_t id = k ? uint32_t(kParamDry) : uint32_t(kParamOutput);
        Fader(id, track);
        Tip(k ? "The untouched input, added after the limiter" : "Output gain: of the compressed sound, before the drive and the limiter");
        ValueText(id, ImVec2(c, r.y + r.h - S(17)), k ? S(54) : S(80));
    }
}

// =====================================================================================
// the compressor's knobs
// =====================================================================================

void EditorUi::DrawCompressor(Rect r)
{
    Panel(r);
    const float switches = S(172), w = (r.w - S(12) - switches - S(12)) / 5, y = r.y + (r.h - S(72)) / 2;
    float x = r.x + S(8);
    struct Item
    {
        uint32_t id;
        const char* label;
        const char* tip;
    };
    const Item items[] = {{kParamRatio, "Ratio", "How much less the level grows over the threshold"},
                          {kParamKnee, "Knee", "How softly the curve bends at the threshold"},
                          {kParamAttack, "Attack", "How fast the gain goes down"},
                          {kParamRelease, "Release", "How fast it comes back"},
                          {kParamRange, "Range", "From this far over the threshold on, the level is no longer taken back further"}};
    for (const Item& i : items)
    {
        KnobCell(i.id, i.label, {x, y, w, S(72)}, i.tip);
        x += w;
    }
    x = r.x + r.w - S(8) - switches;
    const float h = S(26), gap = S(4);
    {
        const float top = r.y + (r.h - h * 3 - gap * 2) / 2;
        const char* const detectorTips[] = {"The detector measures the average level, in two windows for lows and highs", "The detector takes the highest of the last peaks"};
        const char* const envelopeTips[] = {"The gain moves fast at first, then slower", "The gain moves in a straight line"};
        const char* const smooth[] = {"Edgy", "Smooth"};
        const char* const smoothTips[] = {"The gain as it is: punchier, may add a little distortion", "A 500 Hz low-pass on the gain: cleaner"};
        Segments(kParamDetector, {x, top, switches, h}, nullptr, detectorTips);
        Segments(kParamEnvelope, {x, top + h + gap, switches, h}, nullptr, envelopeTips);
        Segments(kParamSmooth, {x, top + (h + gap) * 2, switches, h}, smooth, smoothTips);
    }
}

void EditorUi::DrawShape(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float y = r.y + (r.h - S(72)) / 2;
    KnobCell(kParamCrossover, "Crossover", {r.x + S(8), y, S(82), S(72)}, "What is under this frequency is not compressed", m_now.crossoverHz > 0);
    KnobCell(kParamWidth, "Stereo width", {r.x + S(92), y, S(82), S(72)}, "0 %: mono");
    const float x = r.x + S(186), w = r.w - S(186) - S(10);
    Text(dl, m_fontSmall, ImVec2(x, y + S(14)), Rgb(kInkSoft), "Limiter", 0, 0.5f);
    const char* const tips[] = {"No limiter", "Hard clipping at 0 dB", "A sine shaper: soft, folds back when far too loud", "Soft saturation from -10 dB up"};
    Segments(kParamLimiter, {x, y + S(26), w, S(26)}, nullptr, tips);
}

// =====================================================================================
// the EQ
// =====================================================================================

void EditorUi::UpdateSpectrum()
{
    const double sr = m_plugin.SampleRate();
    const size_t n = sr > 150000 ? 32768 : sr > 70000 ? 16384 : 8192;
    if (m_spectrum.size() != n / 2) m_spectrum.assign(n / 2, -200.0f);
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    const uint32_t written = m_plugin.Spectrum().Written();
    const bool fresh = written != m_spectrumAt;
    m_spectrumAt = written;
    if (fresh)
    {
        // both channels in one transform: left as the real part, right as the imaginary
        m_fft.resize(n);
        m_fftIn.resize(n);
        for (int ch = 0; ch < 2; ++ch)
        {
            m_plugin.Spectrum().Read(ch, m_fftIn.data(), uint32_t(n));
            for (size_t i = 0; i < n; ++i)
            {
                const float v = std::isfinite(m_fftIn[i]) ? m_fftIn[i] * (0.5f - 0.5f * std::cos(float(2 * kPi) * float(i) / float(n))) : 0.0f;
                if (ch == 0) m_fft[i] = {v, 0};
                else m_fft[i].imag(v);
            }
        }
        Fft(m_fft);
    }
    const float fall = 36.0f * dt, scale = 4.0f / float(n); // a full-scale sine is 0 dB (Hann window)
    for (size_t k = 1; k < n / 2; ++k)
    {
        float db = -200;
        if (fresh)
        {
            const std::complex<float> a = m_fft[k], b = std::conj(m_fft[n - k]);
            const float power = (std::norm((a + b) * 0.5f) + std::norm((a - b) * 0.5f)) * 0.5f;
            db = 10.0f * std::log10(power * scale * scale + 1e-20f);
        }
        m_spectrum[k] = std::max(db, m_spectrum[k] - fall);
    }
}

void EditorUi::DrawEq(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Text(dl, m_fontStrong, ImVec2(r.x + S(10), r.y + S(20)), Rgb(kInk), "EQ", 0, 0.5f);
    const char* const tips[] = {"No EQ", "The EQ changes only what the detector hears", "The EQ changes the sound, before the compressor"};
    Segments(kParamEqMode, {r.x + S(40), r.y + S(8), S(230), S(24)}, nullptr, tips);
    DrawEqGraph({r.x + S(8), r.y + S(38), r.w - S(16), r.h - S(38) - S(36)});
    const char* const names[] = {"Low", "Mid", "High"};
    const float w = (r.w - S(16)) / 3, y = r.y + r.h - S(18);
    for (int b = 0; b < kEqBands; ++b)
    {
        const float x = r.x + S(8) + w * float(b), cell = (w - S(40)) / 3;
        const bool on = m_now.eqMode != EqMode::Off;
        Text(dl, m_fontSmall, ImVec2(x + S(2), y), Rgb(b == m_band ? kInk : kInkSoft), names[b], 0, 0.5f);
        for (int f = 0; f < 3; ++f)
        {
            // the shelves have one shape: their Q does nothing, as in the original
            if (f == 2 && b != 1) continue;
            const float width = b == 1 ? cell : cell * 1.5f;
            DragText(EqParam(b, f), f == 2 ? "Q " : "", ImVec2(x + S(32) + width * (float(f) + 0.5f), y), width - S(4), on);
            if (ImGui::IsItemActive()) m_band = b;
        }
    }
}

void EditorUi::DrawEqGraph(Rect r)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(r.x, r.y), b(r.x + r.w, r.y + r.h);
    dl->AddRectFilled(a, b, Rgb(kDisplay), S(4));
    ImGui::PushClipRect(a, b, true);
    const double low = RangeOf(EqParam(0, 0)).min;
    const float left = r.x + S(8), width = r.w - S(16), plotH = r.h - S(17); // room for the frequencies below
    auto xOf = [&](double pos) { return left + width * float((pos - low) / (1 - low)); };
    auto yOf = [&](double db) { return r.y + plotH * float(0.5 - db / (2 * kEqViewDb)); };
    const bool on = m_now.eqMode != EqMode::Off;
    const float dim = on ? 1.0f : 0.35f;

    for (int decade = 10; decade <= 10000; decade *= 10)
        for (int k = 1; k < 10; ++k)
        {
            const int hz = decade * k;
            if (hz < 20 || hz > 20000) continue;
            const bool label = k == 1 || k == 2 || k == 5;
            const float x = xOf(EqPosition(hz));
            dl->AddLine(ImVec2(x, r.y), ImVec2(x, r.y + plotH), Rgb(kDisplayText, label ? 0.16f : 0.07f), S(1));
            char t[8];
            std::snprintf(t, sizeof t, hz >= 1000 ? "%dk" : "%d", hz >= 1000 ? hz / 1000 : hz);
            if (label && hz > 20 && hz < 20000) Text(dl, m_fontSmall, ImVec2(x, r.y + plotH + S(1)), Rgb(kDisplayText, 0.75f), t, 0.5f, 0);
        }
    for (int db = -18; db <= 18; db += 6) dl->AddLine(ImVec2(r.x, yOf(db)), ImVec2(b.x, yOf(db)), Rgb(kDisplayText, db == 0 ? 0.4f : 0.13f), S(1));

    // the spectrum: the loudest bin under every pixel; between the bins at the low end a line
    UpdateSpectrum();
    const double sr = m_plugin.SampleRate(), binsPerHz = double(m_spectrum.size()) * 2.0 / sr;
    const int columns = std::max(2, int(width / S(1.5f)));
    std::vector<ImVec2> line;
    for (int i = 0; i < columns; ++i)
    {
        const double p0 = low + (1 - low) * i / columns, p1 = low + (1 - low) * (i + 1) / columns;
        const double k0 = EqHz(p0) * binsPerHz, k1 = EqHz(p1) * binsPerHz;
        if (k1 >= double(m_spectrum.size() - 1)) break;
        float db = -200;
        const size_t first = size_t(std::ceil(k0)), last = size_t(std::floor(k1));
        if (first <= last)
            for (size_t k = first; k <= last; ++k) db = std::max(db, m_spectrum[k]);
        else
        {
            const size_t k = size_t(k0);
            const float t = float(k0 - double(k));
            db = m_spectrum[k] * (1 - t) + m_spectrum[k + 1] * t;
        }
        line.push_back(ImVec2(xOf(p0), r.y + plotH * std::clamp(db / kSpectrumFloor, 0.0f, 1.0f)));
    }
    const ImDrawListFlags flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill; // neighbours share an edge
    const float bottom = r.y + plotH;
    for (size_t i = 1; i < line.size(); ++i)
        if (line[i - 1].y < bottom || line[i].y < bottom)
            dl->AddQuadFilled(line[i - 1], line[i], ImVec2(line[i].x, bottom), ImVec2(line[i - 1].x, bottom), Rgb(kSpectrum, 0.28f));
    dl->Flags = flags;
    if (line.size() > 1) dl->AddPolyline(line.data(), int(line.size()), Rgb(kSpectrum, 0.9f), 0, S(1.2f));

    for (int db = -12; db <= 12; db += 12)
        if (db) Text(dl, m_fontSmall, ImVec2(b.x - S(5), yOf(db)), Rgb(kDisplayText, 0.6f), db > 0 ? "+12" : "-12", 1, 0.5f);

    // the response
    Biquad designs[kEqBands];
    for (int i = 0; i < kEqBands; ++i) designs[i] = DesignEqBand(i, m_now.eq[size_t(i)], sr);
    line.clear();
    const int steps = std::max(2, int(width));
    for (int i = 0; i <= steps; ++i)
    {
        const double p = low + (1 - low) * i / steps, hz = EqHz(p);
        if (hz >= sr * 0.5) break;
        double db = 0;
        for (const Biquad& d : designs) db += 20 * std::log10(std::max(Magnitude(d, hz, sr), 1e-9));
        line.push_back(ImVec2(xOf(p), std::clamp(yOf(db), r.y - S(4), b.y + S(4))));
    }
    dl->AddPolyline(line.data(), int(line.size()), Rgb(kCurve, dim), 0, S(2));

    // the nodes
    const ImGuiIO& io = ImGui::GetIO();
    const int front = m_band; // a click changes m_band in the loop: every node must still come once
    for (int n = 0; n < kEqBands; ++n)
    {
        const int i = (n + front + 1) % kEqBands; // the one last touched on top
        const uint32_t freq = EqParam(i, 0), gain = EqParam(i, 1);
        const float radius = S(9);
        const ImVec2 c(xOf(m_plugin.Value(freq)), std::clamp(yOf(m_now.eq[size_t(i)].gainDb), r.y + radius, r.y + plotH - radius));
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(c.x - radius, c.y - radius));
        ImGui::InvisibleButton("node", ImVec2(radius * 2, radius * 2));
        const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemActivated())
        {
            m_band = i;
            m_nodeFreq = m_plugin.Value(freq);
            m_nodeGain = m_plugin.Value(gain);
            m_plugin.BeginGesture(freq);
            m_plugin.BeginGesture(gain);
        }
        if (active && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0))
        {
            const double fine = io.KeyShift ? 0.1 : 1.0;
            m_nodeFreq = std::clamp(m_nodeFreq + io.MouseDelta.x / width * (1 - low) * fine, low, 1.0);
            m_nodeGain = std::clamp(m_nodeGain - io.MouseDelta.y * 2.0 * kEqViewDb / plotH * fine, -18.0, 18.0);
            m_plugin.SetFromUi(freq, m_nodeFreq);
            m_plugin.SetFromUi(gain, m_nodeGain);
        }
        if (hovered && ImGui::IsMouseDoubleClicked(0))
        {
            m_nodeGain = 0;
            m_plugin.SetFromUi(gain, 0);
        }
        if (ImGui::IsItemDeactivated())
        {
            m_plugin.EndGesture(freq);
            m_plugin.EndGesture(gain);
        }
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (hovered && i == 1 && io.MouseWheel != 0)
            m_plugin.ChangeFromUi(EqParam(1, 2), m_plugin.Value(EqParam(1, 2)) + io.MouseWheel * (io.KeyShift ? 0.004 : 0.03));
        ImGui::PopID();
        const char label[2] = {char('1' + i), 0};
        dl->AddCircleFilled(c, radius, i == m_band ? Rgb(0x57C9BB, on ? 1.0f : 0.5f) : Rgb(kCurve, on ? 1.0f : 0.5f), 24);
        dl->AddCircle(c, radius, Rgb(kDisplay), 24, S(1.5f));
        Text(dl, m_fontStrong, c, Rgb(kDisplay), label, 0.5f, 0.5f);
    }
    ImGui::PopClipRect();
}

// =====================================================================================
// the detector and the drive
// =====================================================================================

void EditorUi::DrawDetector(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Text(dl, m_fontStrong, ImVec2(r.x + S(10), r.y + S(19)), Rgb(kInk), "Detector", 0, 0.5f);
    const float sw = S(110);
    Text(dl, m_fontSmall, ImVec2(r.x + r.w - S(16) - sw, r.y + S(19)), Rgb(kInkSoft), "MIDI note", 1, 0.5f);
    const char* const tips[] = {"Every note counts", "Only the note C1 (36) counts"};
    Segments(kParamMidiNote, {r.x + r.w - S(8) - sw, r.y + S(8), sw, S(22)}, nullptr, tips);
    const float w = (r.w - S(16)) / 4, y = r.y + r.h - S(78);
    const bool midi = m_now.midiMix > 0;
    KnobCell(kParamDetectorTone, "Tone", {r.x + S(8), y, w, S(72)}, "To the right the detector hears the highs louder");
    KnobCell(kParamMidiMix, "Audio / MIDI", {r.x + S(8) + w, y, w, S(72)}, "What drives the compressor: the sound (left), notes sent to the plug-in (right), both (middle)");
    KnobCell(kParamMidiAttack, "MIDI attack", {r.x + S(8) + w * 2, y, w, S(72)}, "How fast a note comes in", midi);
    KnobCell(kParamMidiRelease, "MIDI release", {r.x + S(8) + w * 3, y, w, S(72)}, "How fast it goes after its end", midi);
}

void EditorUi::DrawDrive(Rect r)
{
    Panel(r);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Text(dl, m_fontStrong, ImVec2(r.x + S(10), r.y + S(19)), Rgb(kInk), "Drive", 0, 0.5f);
    const char* const tips[] = {"No drive", "Before the EQ and the compressor", "After the compressor, before the limiter"};
    const float sw = S(210);
    Segments(kParamDriveMode, {r.x + r.w - S(8) - sw, r.y + S(8), sw, S(22)}, nullptr, tips);
    const float type = S(150), w = (r.w - S(16) - type) / 3, y = r.y + r.h - S(78), h = S(26);
    const bool on = m_now.driveMode != DriveMode::Off;
    Text(dl, m_fontSmall, ImVec2(r.x + S(8) + type / 2, y + S(7)), Rgb(kInkSoft, on ? 1.0f : 0.6f), "Type", 0.5f, 0.5f);
    float x = r.x + S(8);
    if (ArrowButton("type before", {x, y + S(23), S(20), h}, false)) m_plugin.ChangeFromUi(kParamDriveType, (m_now.driveType + kDriveTypes - 1) % kDriveTypes);
    x += S(22);
    if (TextButton("type", DriveTypeName(m_now.driveType), {x, y + S(23), type - S(48), h}, false)) ImGui::OpenPopup("drive type");
    if (ImGui::BeginPopup("drive type"))
    {
        for (int i = 0; i < kDriveTypes; ++i)
            if (ImGui::Selectable(DriveTypeName(i), i == m_now.driveType)) m_plugin.ChangeFromUi(kParamDriveType, i);
        ImGui::EndPopup();
    }
    x += type - S(46);
    if (ArrowButton("type after", {x, y + S(23), S(20), h}, true)) m_plugin.ChangeFromUi(kParamDriveType, (m_now.driveType + 1) % kDriveTypes);
    x = r.x + S(8) + type;
    KnobCell(kParamDrive, "Amount", {x, y, w, S(72)}, "The gain into the drive", on);
    KnobCell(kParamDriveTone, "Tone", {x + w, y, w, S(72)}, "A low-pass after the drive", on);
    KnobCell(kParamDriveMix, "Mix", {x + w * 2, y, w, S(72)}, "How much of the sound goes through the drive", on);
}

void EditorUi::Frame()
{
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("editor", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavInputs);
    ImGui::PopStyleVar();
    m_now = m_plugin.ReadSettings();
    ReadMeters();

    const float margin = S(12), header = S(48), gap = S(8);
    const float bottomH = S(236), middleH = S(98), topH = size.y - header - bottomH - middleH - gap * 2 - margin;
    const float full = size.x - margin * 2;
    DrawHeader({margin, 0, full, header});

    const float inputW = S(108), thresholdW = S(92), reductionW = S(76), outputW = S(160);
    const float curveW = std::min(topH, S(400));
    float x = margin;
    DrawInput({x, header, inputW, topH});
    x += inputW + gap;
    DrawThreshold({x, header, thresholdW, topH});
    x += thresholdW + gap;
    DrawCurve({x, header, curveW, topH});
    x += curveW + gap;
    const float outputX = margin + full - outputW, reductionX = outputX - gap - reductionW;
    DrawHistory({x, header, reductionX - gap - x, topH});
    DrawReduction({reductionX, header, reductionW, topH});
    DrawOutput({outputX, header, outputW, topH});

    const float rightW = S(436), leftW = full - gap - rightW, middleY = header + topH + gap, bottomY = middleY + middleH + gap, half = (bottomH - gap) / 2;
    DrawCompressor({margin, middleY, leftW, middleH});
    DrawShape({margin + leftW + gap, middleY, rightW, middleH});
    DrawEq({margin, bottomY, leftW, bottomH});
    DrawDetector({margin + leftW + gap, bottomY, rightW, half});
    DrawDrive({margin + leftW + gap, bottomY + half + gap, rightW, half});
    DrawValueEntry();
    ImGui::End();
}

void EditorUi::RunDeferredActions()
{
    const Pick pick = std::exchange(m_pick, Pick::None);
    if (pick == Pick::None) return;
    std::string message;
    if (pick == Pick::Open)
    {
        const std::string path = platform::PickFile(m_native, "Open a preset", "Presets (*.fxp, *.fxb)", {"*.fxp", "*.fxb"});
        if (path.empty()) return;
        m_plugin.LoadPreset(path, message);
    }
    else
    {
        const std::string path = platform::PickSaveFile(m_native, "Save the preset", "Presets (*.fxp)", "fxp", "OCompressor preset");
        if (path.empty()) return;
        m_plugin.SavePreset(path, message);
    }
    Say(message);
}

void EditorUi::OnFilesDropped(const std::vector<std::string>& paths, float, float)
{
    if (paths.empty()) return;
    std::string message;
    m_plugin.LoadPreset(paths.front(), message);
    Say(message);
}

} // namespace ocomp
