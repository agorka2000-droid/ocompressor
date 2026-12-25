#include "comp_plugin.h"

#include "editor_platform.h"
#include "editor_window.h"
#include "factory_presets.h"
#include "plugin_info.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace ocomp
{

namespace
{
const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_COMPRESSOR, CLAP_PLUGIN_FEATURE_STEREO,
                                 CLAP_PLUGIN_FEATURE_MONO, nullptr};

const clap_plugin_descriptor kDescriptor = {
    CLAP_VERSION_INIT,
    OCOMP_ID,
    OCOMP_NAME,
    OCOMP_VENDOR,
    OCOMP_URL,
    "", // manual_url
    "", // support_url
    OCOMP_VERSION,
    "Compressor with a drive stage, an equalizer for the sound or the detector, a crossover and a MIDI sidechain.",
    kFeatures,
};

// ---- the interface size: the user's, for every instance and project

fs::path SettingsFile()
{
    const std::string folder = platform::SettingsFolder();
    return folder.empty() ? fs::path() : fs::u8path(folder) / "settings.txt";
}

double g_uiZoom = 0; // read once per process

double LoadUiZoom()
{
    if (g_uiZoom > 0) return g_uiZoom;
    g_uiZoom = 1;
    const fs::path file = SettingsFile();
    if (file.empty()) return g_uiZoom;
    std::ifstream in(file);
    std::string key;
    double v = 0;
    while (in >> key >> v)
        if (key == "ui_size" && std::isfinite(v)) g_uiZoom = std::clamp(v, 0.75, 2.5);
    return g_uiZoom;
}

void SaveUiZoom(double zoom)
{
    g_uiZoom = zoom;
    const fs::path file = SettingsFile();
    if (file.empty()) return;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::trunc) << "ui_size " << zoom << "\n";
}
} // namespace

// =====================================================================================
// C callbacks -> CompPlugin methods
// =====================================================================================

struct PluginCallbacks
{
    static bool init(const clap_plugin* p) { return CompPlugin::From(p)->Init(); }
    static void destroy(const clap_plugin* p) { delete CompPlugin::From(p); }
    static bool activate(const clap_plugin* p, double sr, uint32_t minFrames, uint32_t maxFrames)
    {
        return CompPlugin::From(p)->Activate(sr, minFrames, maxFrames);
    }
    static void deactivate(const clap_plugin* p) { CompPlugin::From(p)->Deactivate(); }
    static bool start_processing(const clap_plugin*) { return true; }
    static void stop_processing(const clap_plugin*) {}
    static void reset(const clap_plugin* p)
    {
        CompPlugin::From(p)->m_comp.Reset();
    }
    static clap_process_status process(const clap_plugin* p, const clap_process* pr) { return CompPlugin::From(p)->Process(pr); }
    static const void* get_extension(const clap_plugin* p, const char* id) { return CompPlugin::From(p)->GetExtension(id); }
    static void on_main_thread(const clap_plugin*) {}

    // ---- audio ports: one in, one out, both stereo or both mono
    static uint32_t audio_ports_count(const clap_plugin*, bool) { return 1; }
    static bool audio_ports_get(const clap_plugin* p, uint32_t index, bool isInput, clap_audio_port_info* info)
    {
        if (index != 0) return false;
        const int channels = CompPlugin::From(p)->m_channels;
        std::memset(info, 0, sizeof *info);
        info->id = isInput ? 0 : 1;
        std::snprintf(info->name, sizeof info->name, "%s", isInput ? "Input" : "Output");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = uint32_t(channels);
        info->port_type = channels == 1 ? CLAP_PORT_MONO : CLAP_PORT_STEREO;
        info->in_place_pair = isInput ? 1 : 0;
        return true;
    }
    static bool can_apply_configuration(const clap_plugin* p, const clap_audio_port_configuration_request* r, uint32_t n)
    {
        uint32_t channels = 0;
        return CompPlugin::From(p)->CanUseChannels(r, n, &channels);
    }
    static bool apply_configuration(const clap_plugin* p, const clap_audio_port_configuration_request* r, uint32_t n)
    {
        CompPlugin* self = CompPlugin::From(p);
        uint32_t channels = 0;
        if (self->m_active || !self->CanUseChannels(r, n, &channels)) return false;
        self->m_channels = int(channels);
        return true;
    }

    // ---- notes: the MIDI sidechain
    static uint32_t note_ports_count(const clap_plugin*, bool isInput) { return isInput ? 1 : 0; }
    static bool note_ports_get(const clap_plugin*, uint32_t index, bool isInput, clap_note_port_info* info)
    {
        if (index != 0 || !isInput) return false;
        std::memset(info, 0, sizeof *info);
        info->id = 0;
        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP; // with raw MIDI the VST3 would get 2080 parameters for controllers
        info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
        std::snprintf(info->name, sizeof info->name, "MIDI sidechain");
        return true;
    }

    // ---- parameters
    static uint32_t params_count(const clap_plugin*) { return uint32_t(kHostParams); }
    static bool params_get_info(const clap_plugin* p, uint32_t index, clap_param_info* info) { return CompPlugin::From(p)->ParamsGetInfo(index, info); }
    static bool params_get_value(const clap_plugin* p, clap_id id, double* value)
    {
        if (!IsParam(id)) return false;
        *value = CompPlugin::From(p)->Value(id);
        return true;
    }
    static bool params_value_to_text(const clap_plugin* p, clap_id id, double value, char* out, uint32_t size)
    {
        if (!IsParam(id)) return false;
        std::snprintf(out, size, "%s", ParamText(id, value).c_str());
        return true;
    }
    static bool params_text_to_value(const clap_plugin* p, clap_id id, const char* text, double* value)
    {
        return IsParam(id) && ParamFromText(id, text, value);
    }
    static void params_flush(const clap_plugin* p, const clap_input_events* in, const clap_output_events* out) { CompPlugin::From(p)->ParamsFlush(in, out); }

    // ---- state
    static bool state_save(const clap_plugin* p, const clap_ostream* stream)
    {
        const std::string s = CompPlugin::From(p)->SaveState();
        for (size_t done = 0; done < s.size();)
        {
            const int64_t n = stream->write(stream, s.data() + done, s.size() - done);
            if (n <= 0) return false;
            done += size_t(n);
        }
        return true;
    }
    static bool state_load(const clap_plugin* p, const clap_istream* stream)
    {
        std::string s;
        char buf[4096];
        for (;;)
        {
            const int64_t n = stream->read(stream, buf, sizeof buf);
            if (n < 0) return false;
            if (n == 0) break;
            s.append(buf, size_t(n));
            if (s.size() > (1u << 20)) return false; // not our state
        }
        return CompPlugin::From(p)->LoadState(s);
    }

    /// The filters ring on after the input stops, the narrow low ones for seconds.
    static uint32_t tail_get(const clap_plugin* p) { return uint32_t(CompPlugin::From(p)->SampleRate() * 5.0); }
    static uint32_t latency_get(const clap_plugin* p) { return CompPlugin::From(p)->m_latency; }

    // ---- GUI
    static bool gui_is_api_supported(const clap_plugin*, const char* api, bool isFloating)
    {
        return !isFloating && api && EditorWindow::PlatformApi() && std::strcmp(api, EditorWindow::PlatformApi()) == 0;
    }
    static bool gui_get_preferred_api(const clap_plugin*, const char** api, bool* isFloating)
    {
        if (!EditorWindow::PlatformApi()) return false;
        *api = EditorWindow::PlatformApi();
        *isFloating = false;
        return true;
    }
    static bool gui_create(const clap_plugin* p, const char* api, bool isFloating) { return CompPlugin::From(p)->GuiCreate(api, isFloating); }
    static void gui_destroy(const clap_plugin* p)
    {
        CompPlugin::From(p)->m_editorOpen.store(false, std::memory_order_relaxed);
        CompPlugin::From(p)->m_editor.reset();
    }
    static bool gui_set_scale(const clap_plugin* p, double scale) { return CompPlugin::From(p)->GuiSetScale(scale); }
    static bool gui_get_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return CompPlugin::From(p)->GuiGetSize(w, h); }
    static bool gui_can_resize(const clap_plugin*) { return true; }
    static bool gui_get_resize_hints(const clap_plugin*, clap_gui_resize_hints* hints)
    {
        *hints = {true, true, false, 0, 0};
        return true;
    }
    static bool gui_adjust_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return CompPlugin::From(p)->GuiAdjustSize(w, h); }
    static bool gui_set_size(const clap_plugin* p, uint32_t w, uint32_t h) { return CompPlugin::From(p)->GuiSetSize(w, h); }
    static bool gui_set_parent(const clap_plugin* p, const clap_window* window)
    {
        CompPlugin* self = CompPlugin::From(p);
        return self->m_editor && self->m_editor->SetParent(window);
    }
    static bool gui_set_transient(const clap_plugin*, const clap_window*) { return false; }
    static void gui_suggest_title(const clap_plugin*, const char*) {}
    static bool gui_show(const clap_plugin* p)
    {
        CompPlugin* self = CompPlugin::From(p);
        if (!self->m_editor) return false;
        self->m_editor->Show(true);
        return true;
    }
    static bool gui_hide(const clap_plugin* p)
    {
        CompPlugin* self = CompPlugin::From(p);
        if (!self->m_editor) return false;
        self->m_editor->Show(false);
        return true;
    }
};

namespace
{
using C = PluginCallbacks;
const clap_plugin_audio_ports kAudioPorts = {C::audio_ports_count, C::audio_ports_get};
const clap_plugin_configurable_audio_ports kConfigurablePorts = {C::can_apply_configuration, C::apply_configuration};
const clap_plugin_note_ports kNotePorts = {C::note_ports_count, C::note_ports_get};
const clap_plugin_params kParams = {C::params_count,         C::params_get_info,      C::params_get_value,
                                    C::params_value_to_text, C::params_text_to_value, C::params_flush};
const clap_plugin_state kState = {C::state_save, C::state_load};
const clap_plugin_tail kTail = {C::tail_get};
const clap_plugin_latency kLatency = {C::latency_get};
const clap_plugin_gui kGui = {C::gui_is_api_supported, C::gui_get_preferred_api, C::gui_create,        C::gui_destroy, C::gui_set_scale,
                              C::gui_get_size,         C::gui_can_resize,        C::gui_get_resize_hints, C::gui_adjust_size, C::gui_set_size,
                              C::gui_set_parent,       C::gui_set_transient,     C::gui_suggest_title, C::gui_show,    C::gui_hide};
} // namespace

// =====================================================================================
// lifetime
// =====================================================================================

const clap_plugin_descriptor* CompPlugin::Descriptor() { return &kDescriptor; }

const clap_plugin* CompPlugin::Create(const clap_host* host) { return &(new CompPlugin(host))->m_plugin; }

CompPlugin::CompPlugin(const clap_host* host) : m_host(host)
{
    m_plugin.desc = &kDescriptor;
    m_plugin.plugin_data = this;
    m_plugin.init = PluginCallbacks::init;
    m_plugin.destroy = PluginCallbacks::destroy;
    m_plugin.activate = PluginCallbacks::activate;
    m_plugin.deactivate = PluginCallbacks::deactivate;
    m_plugin.start_processing = PluginCallbacks::start_processing;
    m_plugin.stop_processing = PluginCallbacks::stop_processing;
    m_plugin.reset = PluginCallbacks::reset;
    m_plugin.process = PluginCallbacks::process;
    m_plugin.get_extension = PluginCallbacks::get_extension;
    m_plugin.on_main_thread = PluginCallbacks::on_main_thread;
    for (uint32_t id = 0; id < uint32_t(kLegacyParams); ++id) m_params[id].store(DefaultOf(id), std::memory_order_relaxed);
}

CompPlugin::~CompPlugin()
{
    m_editor.reset();
    m_hostRequests.Shutdown();
}

bool CompPlugin::Init()
{
    m_hostRequests.Init(m_host, false); // see clap_host_requests.h for the hosts that crash on some requests
    if (m_host && m_host->get_extension) m_hostGui = static_cast<const clap_host_gui*>(m_host->get_extension(m_host, CLAP_EXT_GUI));
    m_uiZoom = LoadUiZoom();
    return true;
}

bool CompPlugin::Activate(double sampleRate, uint32_t /*minFrames*/, uint32_t maxFrames)
{
    if (!(sampleRate > 0)) return false;
    m_sampleRate.store(sampleRate, std::memory_order_relaxed);
    m_comp.Prepare(sampleRate);
    for (auto& block : m_afterEq) block.assign(maxFrames, 0.0f);
    m_active = true;
    if (m_latency != m_comp.Latency())
    {
        m_latency = m_comp.Latency();
        m_hostRequests.LatencyChanged();
    }
    return true;
}

const void* CompPlugin::GetExtension(const char* id)
{
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_CONFIGURABLE_AUDIO_PORTS) || !std::strcmp(id, CLAP_EXT_CONFIGURABLE_AUDIO_PORTS_COMPAT)) return &kConfigurablePorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_TAIL)) return &kTail;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kLatency;
    if (!std::strcmp(id, CLAP_EXT_GUI) && EditorWindow::PlatformApi()) return &kGui;
    return nullptr;
}

bool CompPlugin::CanUseChannels(const clap_audio_port_configuration_request* requests, uint32_t count, uint32_t* channels) const
{
    // both ports have the same width; a port nobody asks about would keep its own
    uint32_t in = uint32_t(m_channels), out = in;
    if (!requests || count == 0) return false;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto& r = requests[i];
        if (r.port_index != 0 || (r.channel_count != 1 && r.channel_count != 2)) return false;
        if (r.port_type && std::strcmp(r.port_type, r.channel_count == 1 ? CLAP_PORT_MONO : CLAP_PORT_STEREO) != 0) return false;
        (r.is_input ? in : out) = r.channel_count;
    }
    if (in != out) return false;
    *channels = in;
    return true;
}

// =====================================================================================
// audio
// =====================================================================================

void CompPlugin::HandleEvent(const clap_event_header* ev)
{
    if (ev->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
    switch (ev->type)
    {
    case CLAP_EVENT_PARAM_VALUE:
    {
        const auto* pv = reinterpret_cast<const clap_event_param_value*>(ev);
        if (IsParam(pv->param_id)) m_params[pv->param_id].store(ClampParam(pv->param_id, pv->value), std::memory_order_relaxed);
        break;
    }
    case CLAP_EVENT_NOTE_ON: m_comp.NoteOn(reinterpret_cast<const clap_event_note*>(ev)->key); break;
    case CLAP_EVENT_NOTE_OFF:
    case CLAP_EVENT_NOTE_CHOKE:
    {
        const int key = reinterpret_cast<const clap_event_note*>(ev)->key;
        key < 0 ? m_comp.AllNotesOff() : m_comp.NoteOff(key); // -1: every key
        break;
    }
    default: break;
    }
}

clap_process_status CompPlugin::Process(const clap_process* pr)
{
    FlushUiEvents(pr->out_events);
    const uint32_t frames = pr->frames_count;
    const uint32_t events = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
    const bool audio = pr->audio_inputs_count >= 1 && pr->audio_outputs_count >= 1 && pr->audio_inputs[0].data32 && pr->audio_outputs[0].data32 &&
                       pr->audio_inputs[0].channel_count >= 1 && pr->audio_outputs[0].channel_count >= 1;
    if (!audio)
    {
        for (uint32_t i = 0; i < events; ++i) HandleEvent(pr->in_events->get(pr->in_events, i));
        return frames == 0 ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_ERROR;
    }
    const int channels = int(std::min({pr->audio_inputs[0].channel_count, pr->audio_outputs[0].channel_count, 2u}));
    const float* const* in = pr->audio_inputs[0].data32;
    float* const* out = pr->audio_outputs[0].data32;

    const bool watch = m_editorOpen.load(std::memory_order_relaxed);
    const bool tap = watch && frames <= m_afterEq[0].size();

    uint32_t pos = 0, next = 0;
    while (pos < frames || next < events)
    {
        while (next < events)
        {
            const clap_event_header* ev = pr->in_events->get(pr->in_events, next);
            if (ev->time > pos && pos < frames) break;
            HandleEvent(ev);
            ++next;
        }
        uint32_t end = frames;
        if (next < events) end = std::min(frames, pr->in_events->get(pr->in_events, next)->time);
        if (end <= pos) continue; // events after the last sample
        m_comp.SetTarget(ReadSettings());
        const float* i[2];
        float* o[2];
        float* eq[2];
        for (int ch = 0; ch < channels; ++ch)
        {
            i[ch] = in[ch] + pos;
            o[ch] = out[ch] + pos;
            eq[ch] = tap ? m_afterEq[size_t(ch)].data() + pos : nullptr;
        }
        m_comp.Process(i, o, channels, end - pos, tap ? eq : nullptr);
        pos = end;
    }
    pr->audio_outputs[0].constant_mask = 0;

    if (tap)
    {
        const float* const heard[2] = {m_afterEq[0].data(), m_afterEq[1].data()};
        m_tap.Write(heard, channels, frames);
    }
    return CLAP_PROCESS_CONTINUE;
}

// =====================================================================================
// parameters
// =====================================================================================

bool CompPlugin::ParamsGetInfo(uint32_t index, clap_param_info* info) const
{
    if (index >= uint32_t(kHostParams)) return false;
    const uint32_t id = HostParamId(int(index));
    const ParamRange range = RangeOf(id);
    std::memset(info, 0, sizeof *info);
    info->id = id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    if (range.stepped) info->flags |= CLAP_PARAM_IS_STEPPED;
    if (StepName(id, 0)) info->flags |= CLAP_PARAM_IS_ENUM;
    if (id == kParamBypass) info->flags |= CLAP_PARAM_IS_BYPASS;
    std::snprintf(info->name, sizeof info->name, "%s", ParamName(id).c_str());
    std::snprintf(info->module, sizeof info->module, "%s", ParamModule(id).c_str());
    info->min_value = range.min;
    info->max_value = range.max;
    info->default_value = range.def;
    return true;
}

void CompPlugin::ParamsFlush(const clap_input_events* in, const clap_output_events* out)
{
    const uint32_t n = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < n; ++i) HandleEvent(in->get(in, i));
    FlushUiEvents(out);
}

void CompPlugin::PushUiEvent(UiEvent::Type type, uint32_t param)
{
    const uint32_t w = m_uiWrite.load(std::memory_order_relaxed);
    if (w - m_uiRead.load(std::memory_order_acquire) >= kUiQueueSize) return; // the host takes nothing; drop
    m_uiQueue[w % kUiQueueSize] = UiEvent{type, param};
    m_uiWrite.store(w + 1, std::memory_order_release);
}

void CompPlugin::FlushUiEvents(const clap_output_events* out)
{
    uint32_t r = m_uiRead.load(std::memory_order_relaxed);
    const uint32_t w = m_uiWrite.load(std::memory_order_acquire);
    for (; r != w; ++r)
    {
        const UiEvent ev = m_uiQueue[r % kUiQueueSize];
        if (!out) continue;
        if (ev.type == UiEvent::Value)
        {
            clap_event_param_value pv{};
            pv.header.size = sizeof pv;
            pv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            pv.header.type = CLAP_EVENT_PARAM_VALUE;
            pv.param_id = ev.param;
            pv.note_id = pv.port_index = pv.channel = pv.key = -1;
            // The value now, not the one at the time of the change: the queue can sit for a while,
            // and the host may have set the parameter since.
            pv.value = Value(ev.param);
            out->try_push(out, &pv.header);
        }
        else
        {
            clap_event_param_gesture g{};
            g.header.size = sizeof g;
            g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            g.header.type = uint16_t(ev.type == UiEvent::GestureBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END);
            g.param_id = ev.param;
            out->try_push(out, &g.header);
        }
    }
    m_uiRead.store(r, std::memory_order_release);
}

void CompPlugin::BeginGesture(uint32_t id)
{
    PushUiEvent(UiEvent::GestureBegin, id);
    m_hostRequests.RequestParamFlush();
}

void CompPlugin::SetFromUi(uint32_t id, double value)
{
    value = ClampParam(id, value);
    if (value == Value(id)) return;
    m_params[id].store(value, std::memory_order_relaxed);
    PushUiEvent(UiEvent::Value, id);
    m_hostRequests.RequestParamFlush();
}

void CompPlugin::EndGesture(uint32_t id)
{
    PushUiEvent(UiEvent::GestureEnd, id);
    m_hostRequests.RequestParamFlush();
    m_hostRequests.MarkDirty();
}

void CompPlugin::ChangeFromUi(uint32_t id, double value)
{
    BeginGesture(id);
    SetFromUi(id, value);
    EndGesture(id);
}

// =====================================================================================
// presets, state (main thread)
// =====================================================================================

void CompPlugin::ValuesReplaced()
{
    m_hostRequests.RescanParams(CLAP_PARAM_RESCAN_VALUES);
    m_hostRequests.MarkDirty();
}

std::vector<float> CompPlugin::ReadNorm() const
{
    std::vector<float> norm(size_t(kLegacyParams), 0.0f);
    for (uint32_t id = kParamBypass + 1; id < uint32_t(kLegacyParams); ++id)
        if (IsParam(id)) norm[id] = float(ToNorm(id, Value(id)));
    return norm;
}

void CompPlugin::UseNorm(const std::vector<float>& norm)
{
    for (uint32_t id = kParamBypass + 1; id < uint32_t(kLegacyParams); ++id)
        if (IsParam(id)) m_params[id].store(FromNorm(id, norm[id]), std::memory_order_relaxed);
    m_presetNorm = ReadNorm(); // with the borders and steps applied
}

bool CompPlugin::PresetEdited() const
{
    if (m_presetNorm.empty()) return false;
    const std::vector<float> now = ReadNorm();
    for (size_t i = 0; i < now.size(); ++i)
        if (std::fabs(now[i] - m_presetNorm[i]) > 1e-5f) return true;
    return false;
}

void CompPlugin::LoadFactory(int index)
{
    const FactoryPreset* preset = GetFactoryPreset(index);
    if (!preset) return;
    UseNorm(std::vector<float>(preset->norm, preset->norm + kLegacyParams));
    m_factory = index;
    m_fileName.clear();
    ValuesReplaced();
}

bool CompPlugin::LoadPreset(const std::string& path, std::string& message)
{
    const fs::path file = fs::u8path(path);
    std::ifstream in(file, std::ios::binary);
    if (!in)
    {
        message = "The file could not be opened.";
        return false;
    }
    std::string bytes;
    char buf[4096];
    while (in.read(buf, sizeof buf) || in.gcount() > 0)
    {
        bytes.append(buf, size_t(in.gcount()));
        if (bytes.size() > (4u << 20)) break; // far more than any preset
    }
    std::vector<float> norm;
    std::string name;
    if (!ReadPreset(bytes, norm, name, message)) return false;
    UseNorm(norm);
    m_factory = -1;
    m_fileName = file.stem().u8string();
    ValuesReplaced();
    message = "Opened " + file.filename().u8string();
    return true;
}

bool CompPlugin::SavePreset(const std::string& path, std::string& message)
{
    const fs::path file = fs::u8path(path);
    const std::vector<float> norm = ReadNorm();
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::string bytes = WriteFxp(norm, file.stem().u8string());
    out.write(bytes.data(), std::streamsize(bytes.size()));
    out.close();
    const bool ok = bool(out);
    if (ok)
    {
        m_factory = -1;
        m_fileName = file.stem().u8string();
        m_presetNorm = norm;
    }
    message = ok ? "Saved " + file.filename().u8string() : "The file could not be written.";
    return ok;
}

void CompPlugin::SetShown(bool input, bool output)
{
    m_showInput = input;
    m_showOutput = output;
    m_hostRequests.MarkDirty();
}

std::string CompPlugin::SaveState() const
{
    ParamValues v;
    v.reserve(size_t(kLegacyParams));
    for (uint32_t id = 0; id < uint32_t(kLegacyParams); ++id)
        if (IsParam(id)) v.emplace_back(id, Value(id));
    v.emplace_back(kStateShowInput, m_showInput ? 1.0 : 0.0);
    v.emplace_back(kStateShowOutput, m_showOutput ? 1.0 : 0.0);
    v.emplace_back(kStatePreset, double(m_factory));
    return WriteState(v);
}

bool CompPlugin::LoadState(const std::string& bytes)
{
    ParamValues values;
    if (!ReadState(bytes, values)) return false;
    std::array<double, kLegacyParams> next;
    for (uint32_t id = 0; id < uint32_t(kLegacyParams); ++id) next[id] = DefaultOf(id);
    bool input = true, output = true;
    int factory = -1;
    for (const auto& [id, v] : values)
    {
        if (id == kStateShowInput) input = v > 0.5;
        else if (id == kStateShowOutput) output = v > 0.5;
        else if (id == kStatePreset) factory = v >= 0 && v < FactoryPresetCount() ? int(v) : -1;
        else if (IsParam(id)) next[id] = ClampParam(id, v);
    }
    for (uint32_t id = 0; id < uint32_t(kLegacyParams); ++id) m_params[id].store(next[id], std::memory_order_relaxed);
    m_showInput = input;
    m_showOutput = output;
    m_factory = factory;
    m_fileName.clear();
    m_presetNorm.clear();
    if (const FactoryPreset* preset = GetFactoryPreset(factory))
    {
        m_presetNorm.assign(size_t(kLegacyParams), 0.0f);
        for (uint32_t id = kParamBypass + 1; id < uint32_t(kLegacyParams); ++id)
            if (IsParam(id)) m_presetNorm[id] = float(ToNorm(id, FromNorm(id, preset->norm[id])));
    }
    m_hostRequests.RescanParams(CLAP_PARAM_RESCAN_VALUES);
    return true;
}

// =====================================================================================
// GUI
// =====================================================================================

double CompPlugin::GuiScale() const
{
    const double system = EditorWindow::UsesPhysicalPixels() ? (m_hostScale > 0 ? m_hostScale : m_systemScale) : 1.0;
    return system * m_uiZoom;
}

void CompPlugin::SetUiZoom(double zoom)
{
    zoom = std::clamp(zoom, 0.75, 2.5);
    if (std::fabs(zoom - m_uiZoom) < 1e-6) return;
    m_uiZoom = zoom;
    SaveUiZoom(zoom);
    ApplyGuiScale();
}

void CompPlugin::OnSystemScale(double scale)
{
    if (scale <= 0 || std::fabs(scale - m_systemScale) < 1e-6) return;
    m_systemScale = scale;
    if (m_hostScale <= 0) ApplyGuiScale();
}

/// A new scale: the editor redraws at it and asks the host for a window as much bigger or smaller.
void CompPlugin::ApplyGuiScale()
{
    const double k = GuiScale();
    if (m_editor) m_editor->SetScale(k);
    if (!m_editor || m_sizedScale <= 0 || std::fabs(k - m_sizedScale) < 1e-6) return;
    if (!m_guiWidth || !m_guiHeight)
    {
        m_sizedScale = k; // no size from the host yet: get_size gives the default at this scale
        uint32_t w = 0, h = 0;
        GuiGetSize(&w, &h);
        if (m_hostGui && m_hostGui->request_resize && m_hostGui->request_resize(m_host, w, h)) return;
        m_editor->SetSize(w, h);
        return;
    }
    const double f = k / m_sizedScale;
    uint32_t w = uint32_t(std::lround(m_guiWidth * f)), h = uint32_t(std::lround(m_guiHeight * f));
    GuiAdjustSize(&w, &h);
    m_sizedScale = k;
    m_guiWidth = w;
    m_guiHeight = h;
    if (m_hostGui && m_hostGui->request_resize && m_hostGui->request_resize(m_host, w, h)) return; // the host calls set_size
    m_editor->SetSize(w, h);
}

bool CompPlugin::GuiCreate(const char* api, bool isFloating)
{
    if (!PluginCallbacks::gui_is_api_supported(&m_plugin, api, isFloating)) return false;
    if (m_editor) return true;
    uint32_t w = 0, h = 0;
    GuiGetSize(&w, &h);
    m_sizedScale = GuiScale();
    m_editor = EditorWindow::Create(*this, w, h, GuiScale());
    m_editorOpen.store(m_editor != nullptr, std::memory_order_relaxed);
    return m_editor != nullptr;
}

bool CompPlugin::GuiSetScale(double scale)
{
    if (!EditorWindow::UsesPhysicalPixels() || !(scale > 0)) return false;
    m_hostScale = scale;
    ApplyGuiScale();
    return true;
}

bool CompPlugin::GuiGetSize(uint32_t* width, uint32_t* height) const
{
    const double k = GuiScale();
    *width = m_guiWidth ? m_guiWidth : uint32_t(std::lround(EditorWindow::kDefaultWidth * k));
    *height = m_guiHeight ? m_guiHeight : uint32_t(std::lround(EditorWindow::kDefaultHeight * k));
    return true;
}

bool CompPlugin::GuiAdjustSize(uint32_t* width, uint32_t* height) const
{
    const double k = GuiScale();
    *width = std::max(*width, uint32_t(std::lround(EditorWindow::kMinWidth * k)));
    *height = std::max(*height, uint32_t(std::lround(EditorWindow::kMinHeight * k)));
    return true;
}

bool CompPlugin::GuiSetSize(uint32_t width, uint32_t height)
{
    GuiAdjustSize(&width, &height);
    m_guiWidth = width;
    m_guiHeight = height;
    m_sizedScale = GuiScale();
    if (m_editor) m_editor->SetSize(width, height);
    return true;
}

} // namespace ocomp
