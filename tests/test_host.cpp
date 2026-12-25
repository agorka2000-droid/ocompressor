// ocomp_test_host: loads the built OCompressor.clap like a DAW would, without a DAW.
//
//   ocomp_test_host <plugin.clap> [--editor] [--gui seconds [--scale factor]]
//
// Checks parameters and their texts, automation, saved state, mono and stereo, latency, the MIDI
// sidechain, sample rates, block sizes, clicks, broken input, memory and speed. --editor works the editor with the mouse (Windows);
// --gui keeps it open with sound running through it. Exit code 0 = all checks passed.

#include "check.h"
#include "comp_dsp.h"
#include "params.h"
#include "signals.h"

#include <clap/clap.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;
using namespace ocomp;

namespace
{
constexpr double kPi = 3.14159265358979323846;
int g_rescans = 0, g_dirty = 0, g_latencies = 0;

const clap_host_params kHostParamsExt = {
    [](const clap_host_t*, clap_param_rescan_flags) { ++g_rescans; },
    [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
    [](const clap_host_t*) {},
};
const clap_host_state kHostState = {[](const clap_host_t*) { ++g_dirty; }};
const clap_host_latency kHostLatency = {[](const clap_host_t*) { ++g_latencies; }};
const clap_host kHost = {
    CLAP_VERSION_INIT, nullptr, "ocomp_test_host", "", "", "1.0",
    [](const clap_host_t*, const char* id) -> const void* {
        if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kHostParamsExt;
        if (!std::strcmp(id, CLAP_EXT_STATE)) return &kHostState;
        if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kHostLatency;
        return nullptr;
    },
    [](const clap_host_t*) {}, [](const clap_host_t*) {}, [](const clap_host_t*) {},
};

struct Change
{
    uint32_t frame;
    uint32_t id;
    double value;
};

/// A note for the sidechain.
struct Note
{
    uint32_t frame;
    int key;
    bool on;
};

struct EventList
{
    union Event
    {
        clap_event_header header;
        clap_event_param_value param;
        clap_event_note note;
    };
    std::vector<Event> events;
    clap_input_events in{this, [](const clap_input_events* l) { return uint32_t(static_cast<EventList*>(l->ctx)->events.size()); },
                         [](const clap_input_events* l, uint32_t i) -> const clap_event_header* { return &static_cast<EventList*>(l->ctx)->events[i].header; }};
    void Add(uint32_t time, uint32_t id, double value)
    {
        Event e{};
        e.param.header = {sizeof e.param, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        e.param.param_id = id;
        e.param.note_id = e.param.port_index = e.param.channel = e.param.key = -1;
        e.param.value = value;
        events.push_back(e);
    }
    void Add(uint32_t time, const Note& n)
    {
        Event e{};
        e.note.header = {sizeof e.note, time, CLAP_CORE_EVENT_SPACE_ID, uint16_t(n.on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
        e.note.note_id = -1;
        e.note.key = int16_t(n.key);
        e.note.velocity = 0.8;
        events.push_back(e);
    }
};

/// What the plug-in tells the host: gestures and values from its editor.
struct OutEvents
{
    std::map<clap_id, double> values;
    std::map<clap_id, int> open; ///< gestures not ended
    int begins = 0, ends = 0;
    std::string Open() const
    {
        std::string s;
        for (const auto& [id, n] : open)
            if (n) s += " " + ParamName(id);
        return s;
    }
    clap_output_events out{this, [](const clap_output_events* l, const clap_event_header* e) {
                               auto* self = static_cast<OutEvents*>(l->ctx);
                               const clap_id id = e->type == CLAP_EVENT_PARAM_VALUE ? 0 : reinterpret_cast<const clap_event_param_gesture*>(e)->param_id;
                               if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ++self->begins, ++self->open[id];
                               if (e->type == CLAP_EVENT_PARAM_GESTURE_END) ++self->ends, --self->open[id];
                               if (e->type == CLAP_EVENT_PARAM_VALUE)
                               {
                                   const auto* pv = reinterpret_cast<const clap_event_param_value*>(e);
                                   self->values[pv->param_id] = pv->value;
                               }
                               return true;
                           }};
};

struct MemStream
{
    std::string data;
    size_t pos = 0;
    clap_ostream out{this, [](const clap_ostream* s, const void* buf, uint64_t size) -> int64_t {
                         const size_t n = std::min<size_t>(size_t(size), 100); // hosts may take less than offered
                         static_cast<MemStream*>(s->ctx)->data.append(static_cast<const char*>(buf), n);
                         return int64_t(n);
                     }};
    clap_istream in{this, [](const clap_istream* s, void* buf, uint64_t size) -> int64_t {
                        auto* m = static_cast<MemStream*>(s->ctx);
                        const size_t n = std::min({size_t(size), m->data.size() - m->pos, size_t(100)});
                        std::memcpy(buf, m->data.data() + m->pos, n);
                        m->pos += n;
                        return int64_t(n);
                    }};
};

const clap_plugin_entry* LoadEntry(const fs::path& path)
{
#if defined(_WIN32)
    HMODULE h = LoadLibraryW(path.c_str());
    return h ? reinterpret_cast<const clap_plugin_entry*>(reinterpret_cast<void*>(GetProcAddress(h, "clap_entry"))) : nullptr;
#elif defined(__APPLE__)
    void* h = dlopen((path / "Contents" / "MacOS" / path.stem()).c_str(), RTLD_LOCAL | RTLD_NOW);
    return h ? static_cast<const clap_plugin_entry*>(dlsym(h, "clap_entry")) : nullptr;
#else
    void* h = dlopen(path.c_str(), RTLD_LOCAL | RTLD_NOW);
    return h ? static_cast<const clap_plugin_entry*>(dlsym(h, "clap_entry")) : nullptr;
#endif
}

// Allocations on the audio thread. On Windows the plug-in's module takes its memory with HeapAlloc
// from kernel32; its import table is pointed at these counters.
bool g_inProcess = false;
uint64_t g_allocations = 0;
bool g_watching = false;
uint64_t Allocations() { return g_allocations; }
bool WatchesAllocations() { return g_watching; }

#if defined(_WIN32)
decltype(&HeapAlloc) g_heapAlloc = nullptr;
decltype(&HeapFree) g_heapFree = nullptr;
LPVOID WINAPI CountedAlloc(HANDLE h, DWORD flags, SIZE_T size)
{
    if (g_inProcess) ++g_allocations;
    return g_heapAlloc(h, flags, size);
}
BOOL WINAPI CountedFree(HANDLE h, DWORD flags, LPVOID p)
{
    if (g_inProcess && p) ++g_allocations;
    return g_heapFree(h, flags, p);
}

void WatchAllocations(HMODULE module)
{
    auto* base = reinterpret_cast<uint8_t*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int found = 0;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); dir.Size && d->Name; ++d)
    {
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const char* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            const bool alloc = !std::strcmp(name, "HeapAlloc"), release = !std::strcmp(name, "HeapFree");
            if (!alloc && !release) continue;
            DWORD old = 0;
            VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            if (alloc) g_heapAlloc = reinterpret_cast<decltype(&HeapAlloc)>(slots->u1.Function);
            else g_heapFree = reinterpret_cast<decltype(&HeapFree)>(slots->u1.Function);
            slots->u1.Function = alloc ? reinterpret_cast<ULONG_PTR>(&CountedAlloc) : reinterpret_cast<ULONG_PTR>(&CountedFree);
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &old);
            ++found;
        }
    }
    g_watching = found == 2;
}
#endif

/// One instance of the plug-in.
class Plug
{
public:
    explicit Plug(const clap_plugin_factory* factory)
    {
        p = factory->create_plugin(factory, &kHost, factory->get_plugin_descriptor(factory, 0)->id);
        if (!p || !p->init(p)) std::abort();
        params = static_cast<const clap_plugin_params*>(p->get_extension(p, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state*>(p->get_extension(p, CLAP_EXT_STATE));
    }
    ~Plug()
    {
        Stop();
        p->destroy(p);
    }
    void Start(double sampleRate, uint32_t maxFrames = 4096)
    {
        Stop();
        active = p->activate(p, sampleRate, 1, maxFrames);
        if (!active) std::abort();
        p->start_processing(p);
    }
    void Stop()
    {
        if (!active) return;
        p->stop_processing(p);
        p->deactivate(p);
        active = false;
    }
    void Set(uint32_t id, double value)
    {
        EventList list;
        list.Add(0, id, value);
        OutEvents none;
        params->flush(p, &list.in, &none.out);
    }
    double Get(uint32_t id) const
    {
        double v = std::nan("");
        params->get_value(p, id, &v);
        return v;
    }
    std::string Text(uint32_t id, double v) const
    {
        char t[64] = {};
        return params->value_to_text(p, id, v, t, sizeof t) ? t : "?";
    }
    std::string Save() const
    {
        MemStream s;
        return state->save(p, &s.out) ? s.data : std::string();
    }
    bool Load(const std::string& bytes) const
    {
        MemStream s;
        s.data = bytes;
        return state->load(p, &s.in);
    }
    Audio Play(const Audio& in, uint32_t block, const std::vector<Change>& changes = {}, OutEvents* told = nullptr, bool inPlace = false,
               const std::vector<Note>& notes = {})
    {
        Audio out = inPlace ? in : Audio(in.size(), std::vector<float>(in[0].size(), 9.0f));
        OutEvents none;
        const uint32_t frames = uint32_t(in[0].size());
        size_t next = 0, nextNote = 0;
        for (uint32_t pos = 0; pos < frames; pos += block)
        {
            const uint32_t n = std::min(block, frames - pos);
            EventList list;
            for (; next < changes.size() && changes[next].frame < pos + n; ++next) list.Add(changes[next].frame - pos, changes[next].id, changes[next].value);
            for (; nextNote < notes.size() && notes[nextNote].frame < pos + n; ++nextNote) list.Add(notes[nextNote].frame - pos, notes[nextNote]);
            std::stable_sort(list.events.begin(), list.events.end(), [](const auto& a, const auto& b) { return a.header.time < b.header.time; });
            std::vector<float*> i, o;
            for (size_t ch = 0; ch < in.size(); ++ch)
            {
                o.push_back(out[ch].data() + pos);
                i.push_back(inPlace ? o.back() : const_cast<float*>(in[ch].data()) + pos);
            }
            clap_audio_buffer ib{}, ob{};
            ib.data32 = i.data();
            ob.data32 = o.data();
            ib.channel_count = ob.channel_count = uint32_t(in.size());
            clap_process pr{};
            pr.steady_time = -1;
            pr.frames_count = n;
            pr.audio_inputs = &ib;
            pr.audio_outputs = &ob;
            pr.audio_inputs_count = pr.audio_outputs_count = 1;
            pr.in_events = &list.in;
            pr.out_events = told ? &told->out : &none.out;
            g_inProcess = true;
            const clap_process_status status = p->process(p, &pr);
            g_inProcess = false;
            if (status == CLAP_PROCESS_ERROR) std::abort();
        }
        return out;
    }

    const clap_plugin* p = nullptr;
    const clap_plugin_params* params = nullptr;
    const clap_plugin_state* state = nullptr;
    bool active = false;
};

Audio Noise(size_t frames, int channels = 2, float level = 0.25f, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> d(-level, level);
    Audio a = Audio(size_t(channels), std::vector<float>(frames));
    for (auto& ch : a)
        for (auto& v : ch) v = d(rng);
    return a;
}

Audio Sine(double hz, double sampleRate, size_t frames, float level)
{
    Audio a(2, std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i) a[0][i] = a[1][i] = level * float(std::sin(2 * kPi * hz * double(i) / sampleRate));
    return a;
}

double Difference(const Audio& a, const Audio& b)
{
    double d = 0;
    for (size_t ch = 0; ch < a.size(); ++ch)
        for (size_t i = 0; i < a[ch].size(); ++i) d = std::max(d, std::fabs(double(a[ch][i]) - b[ch][i]));
    return d;
}

bool Finite(const Audio& a)
{
    for (const auto& ch : a)
        for (float v : ch)
            if (!std::isfinite(v)) return false;
    return true;
}

/// Random but valid values for every parameter; bypass off.
std::vector<std::pair<uint32_t, double>> RandomValues(unsigned seed)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> d(0, 1);
    std::vector<std::pair<uint32_t, double>> v;
    for (int i = 0; i < kHostParams; ++i)
    {
        const uint32_t id = HostParamId(i);
        v.emplace_back(id, id == kParamBypass ? 0.0 : FromNorm(id, d(rng)));
    }
    return v;
}

/// Every stage on, with a drive type.
std::vector<std::pair<uint32_t, double>> Values(int driveType)
{
    return {{kParamThreshold, -30}, {kParamRatio, 0.5},     {kParamCrossover, 0.3},    {kParamEqMode, 2},   {EqParam(0, 1), 6},   {EqParam(1, 1), -6},
            {EqParam(2, 1), 6},     {kParamDriveMode, 1},   {kParamDriveType, double(driveType)}, {kParamDrive, 0.3}, {kParamDriveTone, 0.5}, {kParamLimiter, 1}};
}

// ---------------------------------------------------------------------------------------------

void Parameters(const clap_plugin_factory* f)
{
    Plug plug(f);
    const uint32_t n = plug.params->count(plug.p);
    Check(n == uint32_t(kHostParams), Fmt("%u parameters", n));
    std::set<clap_id> ids;
    std::set<std::string> names;
    bool infos = true, defaults = true;
    int textTrips = 0;
    std::string badText;
    for (uint32_t i = 0; i < n; ++i)
    {
        clap_param_info info{};
        infos = infos && plug.params->get_info(plug.p, i, &info) && info.name[0] && info.min_value < info.max_value;
        ids.insert(info.id);
        names.insert(info.name);
        defaults = defaults && plug.Get(info.id) == info.default_value;
        // the text of a value, typed back, gives the same text
        const int steps = info.flags & CLAP_PARAM_IS_STEPPED ? int(info.max_value) : 40;
        for (int k = 0; k <= steps; ++k)
        {
            const double v = ClampParam(info.id, info.min_value + (info.max_value - info.min_value) * k / steps);
            const std::string text = plug.Text(info.id, v);
            double back = 0;
            ++textTrips;
            if (!plug.params->text_to_value(plug.p, info.id, text.c_str(), &back) || plug.Text(info.id, back) != text) badText += std::string(" ") + info.name + " " + text;
        }
    }
    Check(infos && ids.size() == n && names.size() == n, "every parameter has its own id and name");
    Check(defaults, "they start at their defaults");
    Check(badText.empty(), Fmt("%d texts read back as the same value%s%.150s", textTrips, badText.empty() ? "" : ", not:", badText.c_str()));
    double v = 0;
    Check(!plug.params->get_info(plug.p, n, nullptr) && !plug.params->get_value(plug.p, 9999, &v) && !plug.params->get_value(plug.p, 0, &v), "unknown ids are refused");
    plug.Set(9999, 1);
    plug.Set(kParamThreshold, 1e9);
    Check(plug.Get(kParamThreshold) == 6, "values out of range are clamped");
    plug.Set(kParamThreshold, std::nan(""));
    Check(std::isfinite(plug.Get(kParamThreshold)), "a value that is not a number does no harm");
}

/// The first frame from which a and b, b later by `late`, differ; and by how much at most.
double DifferenceAfter(const Audio& a, const Audio& b, size_t late)
{
    double d = 0;
    for (size_t ch = 0; ch < a.size(); ++ch)
        for (size_t i = late; i < a[ch].size(); ++i) d = std::max(d, std::fabs(double(a[ch][i - late]) - b[ch][i]));
    return d;
}

uint32_t LatencyOf(const Plug& plug)
{
    const auto* latency = static_cast<const clap_plugin_latency*>(plug.p->get_extension(plug.p, CLAP_EXT_LATENCY));
    return latency ? latency->get(plug.p) : 0;
}

void Latency(const clap_plugin_factory* f)
{
    Plug plug(f);
    std::string wrong;
    for (double rate : {22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0, 44100.0})
    {
        g_latencies = 0;
        const uint32_t before = LatencyOf(plug);
        plug.Start(rate);
        const uint32_t told = LatencyOf(plug);
        if ((told != before) != (g_latencies == 1)) wrong += Fmt(" %.0f Hz: the host is not told;", rate);
        Audio click(2, std::vector<float>(8192, 0.0f));
        click[0][100] = click[1][100] = 0.001f; // under the threshold
        for (double bypass : {0.0, 1.0})
        {
            plug.Set(kParamDry, -40);
            plug.Set(kParamBypass, bypass);
            plug.Start(rate);
            const Audio out = plug.Play(click, 512);
            const size_t at = size_t(std::max_element(out[0].begin(), out[0].end()) - out[0].begin());
            if (at != 100 + told) wrong += Fmt(" %.0f Hz: a click after %d samples for %u;", rate, int(at) - 100, told);
        }
    }
    Check(wrong.empty(), "the reported latency is the real one, 22 to 192 kHz, also bypassed" + wrong);
    Check(LatencyOf(plug) == 120, "at 44.1 kHz it is the original's 120 samples");
}

void Processing(const clap_plugin_factory* f)
{
    const Audio noise = Noise(48000);
    {
        Plug plug(f);
        plug.Set(kParamBypass, 1);
        plug.Start(48000);
        Check(DifferenceAfter(noise, plug.Play(noise, 512), 120) == 0, "bypassed, the output is the input, bit for bit, later by the latency");
    }

    // the same settings and automation in any block size, also in place
    std::vector<Change> changes;
    std::vector<Note> notes;
    std::mt19937 rng(7);
    for (uint32_t t = 100; t < 47000; t += 37 + rng() % 900)
    {
        const uint32_t id = HostParamId(int(rng() % kHostParams));
        changes.push_back({t, id, FromNorm(id, double(rng() % 1000) / 1000)});
        if (rng() % 6 == 0) notes.push_back({t + rng() % 30, 36, rng() % 2 == 0});
    }
    Audio first;
    double worst = 0;
    for (uint32_t block : {512u, 1u, 7u, 64u, 480u, 4096u})
        for (bool inPlace : {false, true})
        {
            Plug plug(f);
            plug.Start(48000);
            const Audio out = plug.Play(noise, block, changes, nullptr, inPlace, notes);
            if (first.empty()) first = out;
            worst = std::max(worst, Difference(out, first));
        }
    Check(Finite(first) && worst == 0, Fmt("%d automation events and %d notes: the same sound in blocks of 1 to 4096 samples (to %.1e)", int(changes.size()), int(notes.size()), worst));

    // automation starts at its sample, not at the block
    {
        Plug plain(f), plug(f);
        plain.Start(48000);
        plug.Start(48000);
        const Audio a = plain.Play(noise, 4096), b = plug.Play(noise, 4096, {{1000, kParamOutput, -12.0}});
        size_t changed = 0;
        while (changed < 4096 && a[0][changed] == b[0][changed]) ++changed;
        Check(changed >= 1000 && changed < 1008, Fmt("a change in the middle of a block is heard from there (sample %d for 1000)", int(changed)));
        double ratio = 0;
        for (size_t i = 40000; i < 41000; ++i) ratio += b[0][i] / a[0][i] / 1000; // (the dry share of -40 dB stays)
        Check(std::fabs(ratio - 0.25) < 0.02, Fmt("the output gain reaches its value (%.3f)", ratio));
    }

    // it does what a compressor is for
    Plug plug(f);
    plug.Set(kParamThreshold, -20);
    plug.Set(kParamRatio, 1);
    plug.Set(kParamKnee, 0);
    double level[2] = {};
    for (int k = 0; k < 2; ++k)
    {
        plug.Start(48000);
        const Audio out = plug.Play(Sine(1000, 48000, 96000, k ? 0.8f : 0.4f), 512);
        for (size_t i = 90000; i < 96000; ++i) level[k] = std::max(level[k], std::fabs(double(out[0][i])));
    }
    const double grown = 20 * std::log10(level[1] / level[0]);
    Check(std::fabs(grown) < 0.6, Fmt("at 1:inf 6 dB more in give %.2f dB more out", grown));
}

void Midi(const clap_plugin_factory* f)
{
    // the detector on notes alone: the sound goes down with a note and comes back after it
    const Audio sine = Sine(440, 48000, 96000, 0.25f);
    auto level = [](const Audio& a, size_t from) {
        double peak = 0;
        for (size_t i = from; i < from + 2000; ++i) peak = std::max(peak, std::fabs(double(a[0][i])));
        return 20 * std::log10(peak / 0.25);
    };
    for (int note : {0, 1})
        for (int key : {36, 60})
        {
            Plug plug(f);
            plug.Set(kParamMidiMix, 100);
            plug.Set(kParamMidiNote, note);
            plug.Set(kParamThreshold, -24);
            plug.Set(kParamRatio, 1);
            plug.Set(kParamMidiAttack, 0);
            plug.Set(kParamMidiRelease, 0);
            plug.Start(48000);
            const Audio out = plug.Play(sine, 512, {}, nullptr, false, {{24000, key, true}, {48000, key, false}});
            const double before = level(out, 20000), during = level(out, 44000), after = level(out, 90000);
            const bool hears = note == 0 || key == 36;
            Check(std::fabs(before) < 0.2 && std::fabs(after) < 0.2 && (hears ? during < -15 : std::fabs(during) < 0.2),
                  Fmt("note %d, listening to %s: %.1f, %.1f, %.1f dB before, with and after it", key, note ? "C1" : "any", before, during, after));
        }
    Plug plug(f);
    const auto* ports = static_cast<const clap_plugin_note_ports*>(plug.p->get_extension(plug.p, CLAP_EXT_NOTE_PORTS));
    clap_note_port_info info{};
    Check(ports && ports->count(plug.p, true) == 1 && ports->count(plug.p, false) == 0 && ports->get(plug.p, 0, true, &info), "there is one input for notes");
}

void State(const clap_plugin_factory* f)
{
    const Audio noise = Noise(24000);
    Plug a(f), b(f);
    for (const auto& [id, v] : RandomValues(3)) a.Set(id, v);
    const std::string saved = a.Save();
    g_rescans = 0;
    Check(!saved.empty() && b.Load(saved), Fmt("state saved (%d bytes) and restored", int(saved.size())));
    int different = 0;
    for (int i = 0; i < kHostParams; ++i) different += a.Get(HostParamId(i)) != b.Get(HostParamId(i));
    Check(different == 0 && b.Save() == saved, "every value is exactly the same");
    Check(g_rescans == 1, "the host is told to read the values again");
    a.Start(48000);
    b.Start(48000);
    Check(Difference(a.Play(noise, 256), b.Play(noise, 256)) == 0, "and so is the sound");
    Check(!b.Load("garbage") && b.Save() == saved, "a state that is not ours changes nothing");
}

void Channels(const clap_plugin_factory* f)
{
    const Audio noise = Noise(24000);
    Plug stereo(f), mono(f);
    const auto* conf = static_cast<const clap_plugin_configurable_audio_ports*>(mono.p->get_extension(mono.p, CLAP_EXT_CONFIGURABLE_AUDIO_PORTS));
    const auto* ports = static_cast<const clap_plugin_audio_ports*>(mono.p->get_extension(mono.p, CLAP_EXT_AUDIO_PORTS));
    Check(conf && ports, "the ports can be configured");
    if (!conf || !ports) return;
    auto request = [&](uint32_t in, uint32_t out) {
        const clap_audio_port_configuration_request r[2] = {{true, 0, in, in == 1 ? CLAP_PORT_MONO : CLAP_PORT_STEREO, nullptr},
                                                            {false, 0, out, out == 1 ? CLAP_PORT_MONO : CLAP_PORT_STEREO, nullptr}};
        return conf->apply_configuration(mono.p, r, 2);
    };
    Check(!request(1, 2) && !request(2, 1), "one channel in and two out is refused");
    const bool toMono = request(1, 1);
    clap_audio_port_info info{};
    ports->get(mono.p, 0, true, &info);
    Check(toMono && info.channel_count == 1 && !std::strcmp(info.port_type, CLAP_PORT_MONO), "mono");
    for (const auto& [id, v] : RandomValues(11))
    {
        stereo.Set(id, id == kParamWidth ? 100 : v);
        mono.Set(id, v);
    }
    stereo.Start(44100);
    mono.Start(44100);
    // the detector adds the channels up: a mono track is a stereo one with nothing on the right
    const Audio left = {noise[0], std::vector<float>(noise[0].size(), 0.0f)};
    Check(Difference({stereo.Play(left, 512)[0]}, mono.Play({noise[0]}, 512)) == 0, "the mono sound is the stereo plug-in's with a silent right channel");
    mono.Stop();
    Check(request(2, 2), "and back to stereo");
}

void SampleRates(const clap_plugin_factory* f)
{
    // a steady tone is compressed as much at every rate; the same instance every time
    Plug plug(f);
    plug.Set(kParamThreshold, -30);
    plug.Set(kParamRatio, 0.4);
    std::string levels;
    double lowest = 1e9, highest = -1e9;
    for (double sr : {8000.0, 11025.0, 22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 384000.0})
    {
        plug.Start(sr);
        const size_t n = size_t(sr);
        const Audio out = plug.Play(Sine(1000, sr, n, 0.5f), 512);
        double e = 0;
        for (size_t i = n / 2; i < n; ++i) e += double(out[0][i]) * out[0][i];
        const double db = 10 * std::log10(e / double(n - n / 2) * 2);
        levels += Fmt(" %.2f", db);
        lowest = std::min(lowest, db);
        highest = std::max(highest, db);
    }
    // (below 32 kHz the windows are longer in seconds, as in the original, and separate other lows)
    Check(highest - lowest < 1.5, "8 to 384 kHz, one after the other: the same level," + levels + " dB");
}

/// The loudest sound above ~9 kHz in the output of a low sine: a click has much of it, a glide little.
double ClickDb(const Audio& a, size_t from)
{
    const Biquad c = DesignHighPass(9000, 48000);
    std::vector<double> x(a[0].begin(), a[0].end());
    for (int s = 0; s < 4; ++s)
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (double& v : x)
        {
            const double y = c.b0 * v + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
            x2 = x1;
            x1 = v;
            y2 = y1;
            y1 = y;
            v = y;
        }
    }
    double peak = 0;
    for (size_t i = from; i < x.size(); ++i) peak = std::max(peak, std::fabs(x[i]));
    return 20 * std::log10(std::max(peak, 1e-12));
}

void Clicks(const clap_plugin_factory* f)
{
    const size_t n = 48000;
    const Audio sine = Sine(100, 48000, n, 0.25f);
    using Values = std::vector<std::pair<uint32_t, double>>;
    struct Case
    {
        const char* name;
        Values from, to;
    };
    const Case cases[] = {
        {"input gain", {}, {{kParamInput, 12}}},
        {"output gain", {}, {{kParamOutput, -20}}},
        {"dry gain", {}, {{kParamDry, 0}}},
        {"threshold", {}, {{kParamThreshold, -40}}},
        {"ratio", {}, {{kParamRatio, 1}}},
        {"knee", {}, {{kParamKnee, 0}}},
        {"range", {}, {{kParamRange, 3}}},
        {"RMS -> peak", {{kParamRelease, 0.6}}, {{kParamDetector, 1}}},
        {"smooth off", {}, {{kParamSmooth, 0}}},
        {"width", {}, {{kParamWidth, 0}}},
        {"crossover on", {}, {{kParamCrossover, 0.4}}},
        {"crossover moved", {{kParamCrossover, 0.2}}, {{kParamCrossover, 0.6}}},
        {"EQ on", {{EqParam(0, 1), 12}, {EqParam(1, 1), -12}}, {{kParamEqMode, 2}}},
        {"EQ moved", {{kParamEqMode, 2}, {EqParam(1, 1), 12}}, {{EqParam(1, 0), 0.2}, {EqParam(1, 1), -12}}},
        {"EQ audio -> detector", {{kParamEqMode, 2}, {EqParam(0, 1), 12}}, {{kParamEqMode, 1}}},
        {"drive on", {}, {{kParamDriveMode, 2}}},
        {"drive moved", {{kParamDriveMode, 2}}, {{kParamDrive, 0.3}, {kParamDriveMix, 50}, {kParamDriveTone, 0.5}}},
        {"drive type", {{kParamDriveMode, 2}}, {{kParamDriveType, 9}}},
        {"limiter", {{kParamOutput, 6}}, {{kParamLimiter, 2}}},
        {"detector tone", {}, {{kParamDetectorTone, 100}}},
        {"bypass", {{kParamOutput, -12}}, {{kParamBypass, 1}}},
    };
    // what a click measures: the same sine with its level cut from one sample to the next
    Audio cut = sine;
    for (size_t i = 24120; i < n; ++i) cut[0][i] *= 0.125f;
    const double hard = ClickDb(cut, 4000);
    double worst = -300;
    std::string at;
    for (const Case& c : cases)
    {
        double db[2];
        for (int moved = 0; moved < 2; ++moved) // without the change: what the settings themselves add
        {
            Plug plug(f);
            for (const auto& [id, v] : c.from) plug.Set(id, v);
            plug.Start(48000);
            std::vector<Change> changes;
            if (moved)
                for (const auto& [id, v] : c.to) changes.push_back({24120, id, v}); // the sine is at its top there
            db[moved] = ClickDb(plug.Play(sine, 512, changes), 4000);
        }
        std::printf("       %-24s %.1f dB (%.1f without)\n", c.name, db[1], db[0]);
        if (db[1] > worst)
        {
            worst = db[1];
            at = c.name;
        }
    }
    Check(worst < -60 && worst < hard - 25, Fmt("no clicks: at most %.1f dB above 9 kHz (%s); a hard cut has %.1f dB", worst, at.c_str(), hard));
}

void Trouble(const clap_plugin_factory* f)
{
    // every drive type in its turn, all filters on: something not finite may stay nowhere
    int stuck = 0;
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (int type = 0; type < kDriveTypes; ++type)
    {
        Plug plug(f);
        for (const auto& [id, v] : Values(type)) plug.Set(id, v);
        plug.Start(48000);
        Audio bad = Noise(48000);
        bad[0][1000] = nan;
        bad[0][3000] = inf;
        bad[1][3001] = -inf;
        bad[1][5000] = std::numeric_limits<float>::max();
        const Audio out = plug.Play(bad, 512);
        double late = 0;
        for (size_t i = 40000; i < 48000; ++i) late = std::max(late, std::fabs(double(out[0][i])));
        stuck += !Finite(out) || late > 20 || late < 1e-3;
    }
    Check(stuck == 0, Fmt("NaN and infinity in the input leave no trace, with any of %d drive types", kDriveTypes));

    // everything moves at once
    std::mt19937 rng(5);
    std::vector<Change> changes;
    for (uint32_t t = 0; t < 480000; t += 1 + rng() % 200)
    {
        const uint32_t id = HostParamId(int(rng() % kHostParams));
        changes.push_back({t, id, FromNorm(id, double(rng() % 1001) / 1000)});
    }
    Plug wild(f);
    wild.Start(48000);
    const uint64_t before = Allocations();
    Check(Finite(wild.Play(Noise(480000), 333, changes)), Fmt("%d random changes in 10 s: always finite", int(changes.size())));
    if (WatchesAllocations()) Check(Allocations() == before, Fmt("and no memory taken or given back while processing (%d calls)", int(Allocations() - before)));

    // silence after sound: no denormals, and quiet in the end
    Plug plug(f);
    for (const auto& [id, v] : Values(0)) plug.Set(id, v);
    plug.Start(48000);
    Audio tail = Noise(480000);
    for (auto& ch : tail) std::fill(ch.begin() + 48000, ch.end(), 0.0f);
    const auto t0 = std::chrono::steady_clock::now();
    const Audio rest = plug.Play(tail, 512);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    float last = 0;
    for (size_t i = 470000; i < 480000; ++i) last = std::max(last, std::fabs(rest[0][i]));
    Check(last < 1e-6f, "after the sound comes silence");
    std::printf("       speed: 10 s of stereo with everything on in %.0f ms (%.2f %% of one core)\n", seconds * 1000, seconds * 10);
    Check(seconds < 5, "fast enough for real time");
}

#if defined(_WIN32)
/// Something to look at: the drums over a bass line.
void Music(Audio& a, uint64_t at)
{
    static const Audio drums = MakeSignal("drums", 48000);
    static float hum = 0;
    for (size_t i = 0; i < a[0].size(); ++i, ++at)
    {
        const double t = double(at) / 48000;
        double v = 0;
        for (int k = 1; k <= 24; ++k) v += std::sin(2 * kPi * 82.4 * k * t + k * k) / (k * 1.2) * 0.05;
        hum = hum * 0.9f + drums[1][(at * 7) % drums[1].size()] * 0.01f;
        a[0][i] = drums[0][at % drums[0].size()] * 0.55f + float(v) + hum;
        a[1][i] = drums[1][at % drums[1].size()] * 0.5f + float(v) + hum;
    }
}

struct EditorWindowHost
{
    Plug& plug;
    const clap_plugin_gui* gui;
    HWND parent = nullptr, child = nullptr;
    OutEvents told;
    uint64_t at = 0;

    // The mouse here is made of messages. The real one is elsewhere, so Windows would say that it left;
    // and another window that takes the focus would let go of the button.
    static inline WNDPROC s_editorProc = nullptr;
    static LRESULT CALLBACK WithoutLeave(HWND h, UINT m, WPARAM w, LPARAM l)
    {
        const bool desktop = m == WM_MOUSELEAVE || m == WM_KILLFOCUS || m == WM_CANCELMODE || m == WM_CAPTURECHANGED;
        return desktop ? 0 : CallWindowProcW(s_editorProc, h, m, w, l);
    }

    /// hidden: for the tests, off the screen and with the mouse of Move() and the like.
    EditorWindowHost(Plug& p, bool hidden, double scale = 1) : plug(p), gui(static_cast<const clap_plugin_gui*>(p.p->get_extension(p.p, CLAP_EXT_GUI)))
    {
        Check(gui && gui->create(plug.p, CLAP_WINDOW_API_WIN32, false), "the editor is created");
        if (!gui) return;
        gui->set_scale(plug.p, scale);
        uint32_t w = 0, h = 0;
        gui->get_size(plug.p, &w, &h);
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"ocomp_test_host_window";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        RECT rc{0, 0, LONG(w), LONG(h)};
        AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
        parent = CreateWindowExW(0, wc.lpszClassName, L"ocomp_test_host", WS_OVERLAPPEDWINDOW, hidden ? -8000 : 60, 60, rc.right - rc.left, rc.bottom - rc.top, nullptr,
                                 nullptr, wc.hInstance, nullptr);
        ShowWindow(parent, SW_SHOWNOACTIVATE);
        clap_window win{};
        win.api = CLAP_WINDOW_API_WIN32;
        win.win32 = parent;
        Check(gui->set_parent(plug.p, &win), "and put into a window");
        gui->show(plug.p);
        child = GetWindow(parent, GW_CHILD);
        if (hidden && child)
            s_editorProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WithoutLeave)));
    }
    ~EditorWindowHost()
    {
        if (!gui) return;
        if (s_editorProc && IsWindow(child)) SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(s_editorProc));
        s_editorProc = nullptr;
        gui->hide(plug.p);
        gui->destroy(plug.p);
        if (IsWindow(parent)) DestroyWindow(parent);
    }
    /// Runs the window and the sound.
    void Run(double seconds)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(seconds * 1000));
        Audio a(2, std::vector<float>(480));
        while (std::chrono::steady_clock::now() < end && IsWindow(parent))
        {
            Music(a, at);
            at += 480;
            plug.Play(a, 480, {}, &told);
            const auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(8);
            do
            {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while (std::chrono::steady_clock::now() < next);
        }
    }
    void Mouse(UINT message, int x, int y, WPARAM keys = 0) { PostMessageW(child, message, keys, MAKELPARAM(x, y)); }
    void Move(int x, int y, WPARAM keys = 0)
    {
        Mouse(WM_MOUSEMOVE, x, y, keys);
        Run(0.06);
    }
    void Drag(int x0, int y0, int x1, int y1)
    {
        Move(x0, y0);
        Mouse(WM_LBUTTONDOWN, x0, y0, MK_LBUTTON);
        Run(0.06);
        for (int i = 1; i <= 8; ++i) Move(x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8, MK_LBUTTON);
        Mouse(WM_LBUTTONUP, x1, y1);
        Run(0.4); // longer than a double click
    }
    void Click(int x, int y) { Drag(x, y, x, y); }
};

/// The editor at its default size and 100 %; the places are those of EditorUi::Frame.
void Editor(const clap_plugin_factory* f)
{
    Plug plug(f);
    plug.Start(48000);
    EditorWindowHost w(plug, true);
    if (!w.child) return Check(false, "the editor has a window");
    w.Run(0.5);
    const int width = 1080, height = 680, top = 48, bottomH = 236, middleH = 98, topH = height - top - bottomH - middleH - 8 * 2 - 12;
    const int middleY = top + topH + 8, bottomY = middleY + middleH + 8, rightX = width - 12 - 436, leftW = rightX - 8 - 12;

    // the threshold's fader: 60 dB over its length
    const double track = topH - 84 - 18;
    const int faderX = 12 + 108 + 8 + 26;
    auto faderY = [&](double db) { return int(top + 50 + 9 + track * (6 - db) / 60); };
    w.Drag(faderX, faderY(plug.Get(kParamThreshold)), faderX, faderY(-36));
    Check(std::fabs(plug.Get(kParamThreshold) + 36) < 1, Fmt("the threshold's fader moves (%.1f dB)", plug.Get(kParamThreshold)));
    Check(w.told.values.count(kParamThreshold) && w.told.values[kParamThreshold] == plug.Get(kParamThreshold), "the host hears the value");
    Check(w.told.begins == 1 && w.told.ends == 1, Fmt("in one gesture (%d begun, %d ended)", w.told.begins, w.told.ends));

    // the ratio's knob
    const int knobW = (leftW - 12 - 172 - 12) / 5, knobY = middleY + 13 + 36;
    const double ratio = plug.Get(kParamRatio);
    w.Drag(12 + 8 + knobW / 2, knobY, 12 + 8 + knobW / 2, knobY - 45);
    Check(std::fabs(plug.Get(kParamRatio) - ratio - 0.25) < 0.03, Fmt("the ratio's knob turns (%s)", plug.Text(kParamRatio, plug.Get(kParamRatio)).c_str()));

    // switches: peak, audio EQ, drive after
    w.Click(12 + leftW - 8 - 40, middleY + 6 + 13);
    Check(plug.Get(kParamDetector) == 1, "a click on Peak changes the detector");
    w.Click(12 + 40 + 230 - 30, bottomY + 20);
    Check(plug.Get(kParamEqMode) == 2, "a click on Audio switches the EQ on");
    w.Click(rightX + 436 - 8 - 30, bottomY + 114 + 8 + 19);
    Check(plug.Get(kParamDriveMode) == 2, "a click on After switches the drive on");

    // the middle node of the EQ
    const double low = RangeOf(EqParam(1, 0)).min, plotW = leftW - 16 - 16, plotH = bottomH - 38 - 36 - 17;
    auto nodeX = [&](double pos) { return int(12 + 8 + 8 + plotW * (pos - low) / (1 - low)); };
    auto nodeY = [&](double db) { return int(bottomY + 38 + plotH * (0.5 - db / 42)); };
    w.Drag(nodeX(plug.Get(EqParam(1, 0))), nodeY(0), nodeX(0.4), nodeY(9));
    Check(std::fabs(plug.Get(EqParam(1, 0)) - 0.4) < 0.01 && std::fabs(plug.Get(EqParam(1, 1)) - 9) < 0.5,
          Fmt("dragging node 2 sets its frequency and gain (%s, %s)", plug.Text(EqParam(1, 0), plug.Get(EqParam(1, 0))).c_str(),
              plug.Text(EqParam(1, 1), plug.Get(EqParam(1, 1))).c_str()));
    POINT p{nodeX(0.4), nodeY(9)};
    ClientToScreen(w.child, &p);
    const double q = plug.Get(EqParam(1, 0)), dirty = g_dirty;
    w.Move(nodeX(0.4), nodeY(9));
    PostMessageW(w.child, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(p.x, p.y));
    w.Run(0.2);
    Check(plug.Get(EqParam(1, 0)) == q && g_dirty > dirty, "the wheel over it changes its Q");

    w.Click(width - 12 - 33, 24);
    Check(plug.Get(kParamBypass) == 1, "Bypass bypasses");
    w.Click(width - 12 - 33, 24);
    Check(plug.Get(kParamBypass) == 0, "and back");

    // the next preset
    g_rescans = 0;
    const std::string before = plug.Save();
    w.Click(12 + 170 + 27 + 300 + 3 + 12, 24);
    Check(g_rescans == 1 && plug.Save() != before, "the arrow loads the next preset, and the host reads the values again");
    Plug other(f);
    Check(other.Load(plug.Save()) && other.Save() == plug.Save(), "the preset's place is saved with the project");
    Check(w.told.Open().empty(), "every gesture is ended" + w.told.Open());

    uint32_t cw = 1400, ch = 900;
    Check(w.gui->set_size(plug.p, cw, ch) && w.gui->get_size(plug.p, &cw, &ch) && cw == 1400 && ch == 900, "the window can be resized");
    w.Run(0.3);
}

/// Settings that show what the plug-in does, for pictures.
void Demo(Plug& plug)
{
    const std::pair<uint32_t, double> values[] = {
        {kParamThreshold, -21}, {kParamRatio, 0.42}, {kParamKnee, 6}, {kParamAttack, 0.24}, {kParamRelease, 0.21}, {kParamOutput, 5}, {kParamDry, -14},
        {kParamCrossover, 0.24}, {kParamEqMode, 2}, {EqParam(0, 0), 0.18}, {EqParam(0, 1), 4}, {EqParam(1, 0), 0.42}, {EqParam(1, 1), -5}, {EqParam(1, 2), 0.22},
        {EqParam(2, 0), 0.8}, {EqParam(2, 1), 5}, {kParamDriveMode, 2}, {kParamDriveType, 0}, {kParamDrive, 0.12}, {kParamDriveTone, 0.8}, {kParamDriveMix, 45},
        {kParamLimiter, 3}};
    for (const auto& [id, v] : values) plug.Set(id, v);
}
#endif
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("usage: ocomp_test_host <plugin.clap> [--editor] [--gui seconds [--scale factor]]\n");
        return 2;
    }
    const fs::path path = fs::u8path(argv[1]);
    bool editor = false;
    double guiSeconds = 0, scale = 1;
    for (int i = 2; i < argc; ++i)
    {
        if (!std::strcmp(argv[i], "--editor")) editor = true;
        else if (!std::strcmp(argv[i], "--gui") && i + 1 < argc) guiSeconds = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = std::atof(argv[++i]);
    }
    const clap_plugin_entry* entry = LoadEntry(path);
    Check(entry && entry->init(path.u8string().c_str()), "the plug-in loads");
    if (!entry) return Finish();
#if defined(_WIN32)
    WatchAllocations(GetModuleHandleW(path.c_str()));
    g_inProcess = true; // does the counter count?
    entry->get_factory("");
    const auto* probe = static_cast<const clap_plugin_factory*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin* counted = probe->create_plugin(probe, &kHost, probe->get_plugin_descriptor(probe, 0)->id);
    counted->destroy(counted);
    g_inProcess = false;
    Check(g_watching && g_allocations > 0, Fmt("allocations are counted (%d for an instance)", int(g_allocations)));
#endif
    const auto* factory = static_cast<const clap_plugin_factory*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    Check(factory && factory->get_plugin_count(factory) == 1, "one plug-in in the file");
    const clap_plugin_descriptor* desc = factory->get_plugin_descriptor(factory, 0);
    std::printf("       %s %s (%s)\n", desc->name, desc->version, desc->id);

    if (!editor && guiSeconds <= 0)
    {
        Parameters(factory);
        Latency(factory);
        Processing(factory);
        Midi(factory);
        State(factory);
        Channels(factory);
        SampleRates(factory);
        Clicks(factory);
        Trouble(factory);
    }
#if defined(_WIN32)
    if (editor) Editor(factory);
    if (guiSeconds > 0)
    {
        Plug plug(factory);
        Demo(plug);
        plug.Start(48000);
        EditorWindowHost w(plug, false, scale);
        w.Run(guiSeconds);
    }
#endif
    entry->deinit();
    return Finish();
}
