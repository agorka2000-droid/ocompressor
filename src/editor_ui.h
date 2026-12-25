#pragma once
// EditorUi: the Dear ImGui content of the plug-in window. On top the way of the sound from left to
// right: input, threshold, the curve, the level over time, gain reduction, output. Under it the
// compressor's knobs, then the EQ, the detector and the drive.
// The platform EditorWindow owns the ImGui context and makes it current before calling in.

#include "comp_dsp.h"
#include "params.h"

#include <imgui.h>

#include <complex>
#include <string>
#include <vector>

namespace ocomp
{

class CompPlugin;

class EditorUi
{
public:
    EditorUi(CompPlugin& plugin, void* nativeWindow);

    /// (Re)builds fonts and style for a DPI scale. Call with the context current, before a frame.
    /// rasterizerDensity: pixels per layout unit where the layout is in points (macOS Retina: 2).
    void SetupFontsAndStyle(float scale, float rasterizerDensity = 1.0f);
    /// One ImGui frame (between NewFrame and Render).
    void Frame();
    /// Actions that run a native modal loop (file dialog). Call after the frame was rendered.
    void RunDeferredActions();
    /// Files dropped onto the window (UTF-8), at a point in window pixels.
    void OnFilesDropped(const std::vector<std::string>& utf8Paths, float x, float y);

private:
    struct Rect
    {
        float x, y, w, h;
    };

    // sections
    void DrawHeader(Rect r);
    void DrawPresetMenu();
    void DrawViewMenu();
    void DrawInput(Rect r);
    void DrawThreshold(Rect r);
    void DrawCurve(Rect r);
    void DrawHistory(Rect r);
    void DrawReduction(Rect r);
    void DrawOutput(Rect r);
    void DrawCompressor(Rect r);
    void DrawShape(Rect r); ///< crossover, width, limiter
    void DrawEq(Rect r);
    void DrawEqGraph(Rect r);
    void DrawDetector(Rect r);
    void DrawDrive(Rect r);

    // widgets; ids are made from the parameter
    void KnobCell(uint32_t id, const char* label, Rect r, const char* tip, bool enabled = true);
    void Knob(uint32_t id, ImVec2 center, float radius, bool enabled);
    void Fader(uint32_t id, Rect track);
    void ValueText(uint32_t id, ImVec2 center, float width, bool enabled = true);
    /// A number to drag, for where there is no room for a knob.
    void DragText(uint32_t id, const char* prefix, ImVec2 center, float width, bool enabled);
    void Segments(uint32_t id, Rect r, const char* const* labels, const char* const* tips);
    bool TextButton(const char* id, const char* label, Rect r, bool lit, bool enabled = true);
    bool ArrowButton(const char* id, Rect r, bool right);
    void Panel(Rect r);
    void Tip(const char* text) const;
    void Text(ImDrawList* dl, ImFont* f, ImVec2 pos, ImU32 color, const char* text, float alignX = 0, float alignY = 0) const;
    /// A level bar. `position` maps dB to 0..1 from the bottom.
    void LevelBar(Rect r, float db) const;
    /// The highest value seen, in dB; a click forgets it.
    void MaxBox(const char* id, Rect r, float& db, bool reduction = false);

    /// Drag, wheel, double click (back to the start value) and right click (type a value) on the last
    /// item. perPixel: the change of the 0..1 position for a pixel up.
    void DragParam(uint32_t id, float perPixel);
    void OpenValueEntry(uint32_t id);
    void DrawValueEntry();

    void ReadMeters();
    void UpdateSpectrum();
    void Say(const std::string& message);
    void LoadFactory(int index);

    float S(float v) const { return v * m_scale; }

    CompPlugin& m_plugin;
    void* m_native = nullptr;
    float m_scale = 1;
    ImFont* m_fontText = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontTitle = nullptr;
    ImFont* m_fontStrong = nullptr;

    Settings m_now; ///< read once per frame

    double m_dragPosition = 0; ///< 0..1, not rounded to the parameter's steps
    int m_band = 0;            ///< the EQ band last touched
    double m_nodeFreq = 0, m_nodeGain = 0;

    // typing a value
    uint32_t m_entryId = 0;
    bool m_entryOpen = false;
    char m_entryText[32] = {};

    // spectrum
    std::vector<float> m_fftIn;
    std::vector<std::complex<float>> m_fft;
    std::vector<float> m_spectrum; ///< dB per bin, falling slowly
    uint32_t m_spectrumAt = 0;

    // meters, in dB
    struct MeterValue
    {
        float now = -140, max = -140;
    };
    MeterValue m_in[2], m_out[2], m_detector, m_reduction; ///< the reduction: positive

    enum class Pick { None, Open, Save } m_pick = Pick::None;
    std::string m_message;
    double m_messageUntil = 0;
};

} // namespace ocomp
