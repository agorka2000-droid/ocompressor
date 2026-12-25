#pragma once
// OCompressor as a CLAP plug-in. clap-wrapper makes the VST3 (and the AUv2 on macOS) from it.
//
// Threads (CLAP terms): main thread = the host's UI thread (editor, state, parameter info); audio
// thread = process(). Parameter values are atomics that both read and write.

#include "analyzer.h"
#include "clap_host_requests.h"
#include "comp_dsp.h"
#include "params.h"
#include "preset_file.h"

#include <clap/clap.h>

#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace ocomp
{

class EditorWindow;

class CompPlugin
{
public:
    static const clap_plugin_descriptor* Descriptor();
    static const clap_plugin* Create(const clap_host* host);

    // ---- the editor (main thread) ----
    double Value(uint32_t id) const { return id < uint32_t(kLegacyParams) ? m_params[id].load(std::memory_order_relaxed) : 0.0; }
    Settings ReadSettings() const
    {
        return MakeSettings([this](uint32_t id) { return Value(id); });
    }
    void BeginGesture(uint32_t id);
    void SetFromUi(uint32_t id, double value);
    void EndGesture(uint32_t id);
    /// One change with its gesture around it: a click.
    void ChangeFromUi(uint32_t id, double value);

    /// The preset last chosen: a factory preset's index, or -1 and the name of a file ("" for none).
    int FactoryIndex() const { return m_factory; }
    const std::string& FileName() const { return m_fileName; }
    /// Whether something was changed since.
    bool PresetEdited() const;
    void LoadFactory(int index);
    /// Reads an .fxp or .fxb of this or the original plug-in; false with a message.
    bool LoadPreset(const std::string& utf8Path, std::string& message);
    bool SavePreset(const std::string& utf8Path, std::string& message);

    /// What the level graph shows.
    bool ShowInput() const { return m_showInput; }
    bool ShowOutput() const { return m_showOutput; }
    void SetShown(bool input, bool output);

    const Tap& Spectrum() const { return m_tap; }
    Monitor& Watch() { return m_comp.Watch(); }
    double SampleRate() const { return m_sampleRate.load(std::memory_order_relaxed); }
    int Channels() const { return m_channels; }

    /// The editor's scale: the host's (or, if it gives none, the window's DPI on Windows) times the
    /// user's interface size. On macOS sizes are points, so only the interface size.
    double GuiScale() const;
    double UiZoom() const { return m_uiZoom; }
    void SetUiZoom(double zoom);
    void OnSystemScale(double scale);

private:
    explicit CompPlugin(const clap_host* host);
    ~CompPlugin();
    static CompPlugin* From(const clap_plugin* p) { return static_cast<CompPlugin*>(p->plugin_data); }
    friend struct PluginCallbacks;

    bool Init();
    bool Activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames);
    void Deactivate() { m_active = false; }
    const void* GetExtension(const char* id);
    clap_process_status Process(const clap_process* pr);
    void HandleEvent(const clap_event_header* ev);
    std::vector<float> ReadNorm() const;
    /// All values but the bypass, which is the host's business and not a preset's.
    void UseNorm(const std::vector<float>& norm);

    bool ParamsGetInfo(uint32_t index, clap_param_info* info) const;
    void ParamsFlush(const clap_input_events* in, const clap_output_events* out);
    std::string SaveState() const;
    bool LoadState(const std::string& bytes);
    /// After values changed without the host: it reads them again, and the project is unsaved.
    void ValuesReplaced();

    bool CanUseChannels(const clap_audio_port_configuration_request* requests, uint32_t count, uint32_t* channels) const;

    bool GuiCreate(const char* api, bool isFloating);
    bool GuiSetScale(double scale);
    bool GuiGetSize(uint32_t* width, uint32_t* height) const;
    bool GuiAdjustSize(uint32_t* width, uint32_t* height) const;
    bool GuiSetSize(uint32_t width, uint32_t height);
    void ApplyGuiScale();

    struct UiEvent
    {
        enum Type : uint8_t { GestureBegin, Value, GestureEnd } type;
        uint32_t param;
    };
    void PushUiEvent(UiEvent::Type type, uint32_t param);
    void FlushUiEvents(const clap_output_events* out);

    clap_plugin m_plugin{};
    const clap_host* m_host = nullptr;
    const clap_host_gui* m_hostGui = nullptr;
    clap_host_requests::HostRequests m_hostRequests;

    std::array<std::atomic<double>, kLegacyParams> m_params{};
    Compressor m_comp;
    std::array<std::vector<float>, 2> m_afterEq; ///< a block of the signal for the spectrum
    Tap m_tap;
    std::atomic<double> m_sampleRate{48000};
    int m_channels = 2; ///< changes only while not active
    bool m_active = false;
    uint32_t m_latency = Compressor::LatencyFor(48000); ///< what the host knows
    bool m_showInput = true, m_showOutput = true;
    int m_factory = -1;
    std::string m_fileName;
    std::vector<float> m_presetNorm; ///< the values of the preset last chosen

    std::atomic<bool> m_editorOpen{false};
    std::unique_ptr<EditorWindow> m_editor;
    double m_hostScale = 0;   ///< from the host's set_scale; 0 if it gave none
    double m_systemScale = 1; ///< the window's monitor (Windows)
    double m_uiZoom = 1;
    double m_sizedScale = 0;  ///< the scale m_guiWidth / m_guiHeight were made for
    uint32_t m_guiWidth = 0, m_guiHeight = 0;

    static constexpr uint32_t kUiQueueSize = 1024;
    std::array<UiEvent, kUiQueueSize> m_uiQueue{};
    std::atomic<uint32_t> m_uiWrite{0}, m_uiRead{0};
};

} // namespace ocomp
