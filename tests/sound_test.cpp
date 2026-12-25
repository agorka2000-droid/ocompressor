// ocomp_sound_test <folder of the recordings> [preset.fxp ...]: the compressor against recordings of
// the original plug-in, and the preset and state files; preset files given after it are read and
// written again. See docs/sound.md.
//
// ocomp_sound_test --signals <folder>: writes the test signals, to record the original with.

#include "check.h"
#include "comp_dsp.h"
#include "factory_presets.h"
#include "params.h"
#include "preset_file.h"
#include "signals.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;
using namespace ocomp;

namespace
{
constexpr size_t kEvery = 307; ///< the recordings keep one frame in so many
/// and leave out the start: some drive types of the original began with a thump
size_t FirstFrame(double sampleRate) { return size_t(sampleRate / 2); }

struct Note
{
    uint32_t at;
    int key;
    bool on;
};

Audio Render(const Settings& s, const Audio& in, double sampleRate, const std::vector<Note>& notes = {})
{
    Compressor c;
    c.Prepare(sampleRate);
    c.SetTarget(s);
    Audio out(in.size(), std::vector<float>(in[0].size()));
    const uint32_t frames = uint32_t(in[0].size());
    size_t next = 0;
    for (uint32_t pos = 0; pos < frames;)
    {
        for (; next < notes.size() && notes[next].at <= pos; ++next) notes[next].on ? c.NoteOn(notes[next].key) : c.NoteOff(notes[next].key);
        const uint32_t n = (next < notes.size() ? std::min(frames, notes[next].at) : frames) - pos;
        const float* i[2] = {in[0].data() + pos, in.back().data() + pos};
        float* o[2] = {out[0].data() + pos, out.back().data() + pos};
        c.Process(i, o, int(in.size()), n);
        pos += n;
    }
    return out;
}

void WriteSignals(const fs::path& folder)
{
    for (const char* name : {"steps", "jumps", "drums"})
        for (int rate : {32000, 44100, 48000})
        {
            const Audio a = MakeSignal(name, rate);
            std::ofstream out(folder / (std::string(name) + "_" + std::to_string(rate) + ".raw"), std::ios::binary);
            for (size_t i = 0; i < a[0].size(); ++i)
                for (const auto& ch : a) out.write(reinterpret_cast<const char*>(&ch[i]), 4);
        }
}

/// A line of cases.txt: limit in dB | group | signal | sample rate | channels | notes | id=value ...
void CompareWithOriginal(const fs::path& folder)
{
    std::ifstream in(folder / "cases.txt"), recordings(folder / "recordings.bin", std::ios::binary);
    Check(in && recordings, "the recordings are there");
    struct Group
    {
        int cases = 0, bad = 0;
        double worst = -300, sum = 0;
        std::string at;
    };
    std::map<std::string, Group> groups;
    std::map<std::string, Audio> signals;
    int cases = 0;
    for (std::string line; std::getline(in, line);)
    {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> parts;
        std::istringstream split(line);
        for (std::string p; std::getline(split, p, '|');) parts.push_back(p);
        if (parts.size() != 7) return Check(false, "cases.txt is damaged");
        const double limit = std::atof(parts[0].c_str()), rate = std::atof(parts[3].c_str());
        Audio& signal = signals[parts[2] + parts[3]];
        if (signal.empty()) signal = MakeSignal(parts[2], rate);
        const bool mono = parts[4] == "1";
        std::vector<Note> notes;
        std::istringstream noteText(parts[5]);
        for (std::string t; noteText >> t;)
        {
            Note n{};
            int on = 0;
            if (std::sscanf(t.c_str(), "%u:%d:%d", &n.at, &n.key, &on) == 3) notes.push_back({n.at, n.key, on != 0});
        }
        std::vector<double> value(size_t(kLegacyParams), 0.0);
        std::istringstream settings(parts[6]);
        for (std::string kv; settings >> kv;)
        {
            const size_t eq = kv.find('=');
            const uint32_t id = uint32_t(std::stoul(kv.substr(0, eq)));
            value.at(id) = FromNorm(id, std::stof(kv.substr(eq + 1)));
        }
        const Audio out = Render(MakeSettings([&](uint32_t id) { return value[id]; }), mono ? Audio{signal[0]} : signal, rate, notes);
        double difference = 0, loud = 0;
        for (size_t i = FirstFrame(rate); i < out[0].size(); i += kEvery)
            for (const auto& ch : out)
            {
                float want = 0;
                recordings.read(reinterpret_cast<char*>(&want), 4);
                difference += (double(ch[i]) - want) * (double(ch[i]) - want);
                loud += double(want) * want;
            }
        if (!recordings) return Check(false, "recordings.bin is too short");
        const double db = 10 * std::log10((difference + 1e-20) / (loud + 1e-20));
        Group& g = groups[parts[1]];
        ++g.cases;
        ++cases;
        g.sum += db;
        g.bad += !(db <= limit);
        if (db > -60) std::printf("       %.0f dB: %s, %s\n", db, parts[1].c_str(), parts[6].substr(0, 60).c_str());
        if (db > g.worst) g.worst = db, g.at = parts[6];
    }
    for (const auto& [name, g] : groups)
    {
        Check(g.bad == 0, Fmt("%-20s %3d recordings: the difference is %.0f dB on average, at most %.0f dB of the sound", name.c_str(), g.cases, g.sum / g.cases, g.worst));
        if (g.bad) std::printf("       worst at %s\n", g.at.c_str());
    }
    Check(cases > 150 && recordings.peek() == std::char_traits<char>::eof(), Fmt("%d recordings compared, sample by sample", cases));
}

void Curve()
{
    // a hard knee: under the threshold nothing, over it one part in `ratio`
    Check(GainDb(-30, -20, 4, 0, 60) == 0 && std::fabs(GainDb(-8, -20, 4, 0, 60) + 9) < 1e-9, "12 dB over the threshold at 1:4 come out as 3 dB");
    Check(std::fabs(GainDb(0, -20, kInfiniteRatio, 0, 6) + 6) < 0.05, "the range ends the reduction");
    double jump = 0;
    for (double ratio : {1.5, 4.0, kInfiniteRatio})
        for (double knee : {1.0, 6.0, 12.0})
            for (double db = -60; db < 12; db += 0.01)
            {
                const double a = GainDb(db, -20, ratio, knee, 60), b = GainDb(db + 0.01, -20, ratio, knee, 60);
                jump = std::max(jump, std::fabs(a - b));
            }
    Check(jump < 0.05, Fmt("a soft knee has no steps (at most %.3f dB in 0.01 dB)", jump));
}

/// The windows and the lookahead keep their length in seconds at the high rates.
void Rates()
{
    Settings s;
    s.thresholdDb = -20;
    s.ratio = 4;
    s.attackMs = 5;
    s.releaseMs = 80;
    auto levels = [&](double rate) { // every 5 ms, after the latency
        const Audio out = Render(s, MakeSignal("jumps", rate), rate);
        const size_t late = Compressor::LatencyFor(rate), window = size_t(rate / 50);
        std::vector<double> v;
        for (int n = 0;; ++n)
        {
            const size_t i = late + size_t(n * rate / 200);
            if (i + window > out[0].size()) break;
            double sum = 0;
            for (size_t k = 0; k < window; ++k) sum += double(out[0][i + k]) * out[0][i + k];
            v.push_back(10 * std::log10(sum / double(window) + 1e-9));
        }
        return v;
    };
    for (bool peak : {false, true})
        for (double base : {44100.0, 48000.0})
        {
            s.peak = peak;
            const auto want = levels(base);
            double worst = 0;
            for (int times : {2, 4})
            {
                const auto got = levels(base * times);
                for (size_t i = 0; i < std::min(want.size(), got.size()); ++i) worst = std::max(worst, std::fabs(want[i] - got[i]));
            }
            Check(worst < 0.5, Fmt("%s: at 2 and 4 times %.1f kHz the level moves the same way (to %.2f dB)", peak ? "peak" : "RMS", base / 1000, worst));
        }
}

void Files()
{
    std::vector<float> norm(size_t(kLegacyParams), 0.0f);
    for (size_t i = 0; i < norm.size(); ++i) norm[i] = float((i * 37) % 101) / 100.0f;
    const std::string fxp = WriteFxp(norm, "My preset");
    std::vector<float> back;
    std::string name, error;
    Check(fxp.size() == 56 + 39 * 4 && ReadPreset(fxp, back, name, error) && back == norm && name == "My preset", "an .fxp has the original's size and reads back");

    // an older version had one parameter less
    std::string old = fxp.substr(0, 56 + 38 * 4);
    old[27] = 38;
    auto oldNorm = norm;
    oldNorm[38] = 0;
    Check(ReadPreset(old, back, name, error) && back == oldNorm, "an .fxp of 38 values gets the lowest dry gain");

    // a bank: the second program is the current one
    auto be = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
    auto bankOf = [&](const std::string& program) {
        std::string bank = std::string("CcnK") + be(0) + "FxBk" + be(2) + "OCo2" + be(1) + be(2) + be(1);
        bank.resize(156, '\0');
        return bank + program + program.substr(0, 28) + "Two" + program.substr(31);
    };
    const std::string bank = bankOf(fxp);
    Check(ReadPreset(bank, back, name, error) && back == norm && name.substr(0, 3) == "Two", "an .fxb gives its current program");
    Check(ReadPreset(bankOf(old), back, name, error) && back == oldNorm && name.substr(0, 3) == "Two", "also one of 38 values");

    bool refused = true;
    for (size_t cut = 0; cut < fxp.size(); cut += 3) refused = refused && !ReadPreset(fxp.substr(0, cut), back, name, error) && !error.empty();
    for (size_t cut = 0; cut < bank.size(); cut += 5) refused = refused && !ReadPreset(bank.substr(0, cut), back, name, error);
    std::string other = fxp;
    other[16] = 'X';
    refused = refused && !ReadPreset(other, back, name, error);
    Check(refused, "cut files and other plug-ins' presets are refused");

    double worst = 0;
    for (int i = 0; i < kHostParams; ++i)
        for (double n : {0.0, 0.1, 0.25, 0.5, 0.77, 1.0})
        {
            const uint32_t id = HostParamId(i);
            const double v = FromNorm(id, n);
            worst = std::max(worst, std::fabs(FromNorm(id, float(ToNorm(id, v))) - v) / RangeOf(id).max);
        }
    Check(worst < 1e-6, "values survive saving as a preset");

    ParamValues values = {{2, 1.0}, {38, -17.25}, {10001, 0.0}}, read;
    const std::string state = WriteState(values);
    Check(ReadState(state, read) && read == values, "a state reads back exactly");
    Check(!ReadState(state.substr(0, state.size() - 1), read) && !ReadState("", read) && !ReadState(fxp, read), "a damaged state is refused");
}

void FactoryPresets()
{
    const Audio drums = MakeSignal("drums", 44100);
    std::set<std::string> names;
    std::string wrong;
    double loudest = -300, quietest = 300;
    for (int i = 0; const FactoryPreset* p = GetFactoryPreset(i); ++i)
    {
        names.insert(std::string(p->group) + p->name);
        const Audio out = Render(MakeSettings([&](uint32_t id) { return FromNorm(id, p->norm[id]); }), drums, 44100);
        double sum = 0;
        for (const auto& ch : out)
            for (float v : ch) sum += double(v) * v;
        const double db = 10 * std::log10(sum / double(out[0].size() * 2) + 1e-20);
        if (!std::isfinite(sum)) wrong += std::string(" ") + p->name;
        loudest = std::max(loudest, db);
        quietest = std::min(quietest, db);
    }
    Check(int(names.size()) == FactoryPresetCount() && wrong.empty(), Fmt("%d factory presets, %.0f to %.0f dB with the drums%s", FactoryPresetCount(), quietest, loudest, wrong.c_str()));
}

/// A preset of the original comes out of ours the same, but for what never had a meaning.
void OriginalPreset(const char* path)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<float> norm, again;
    std::string name, error;
    const bool read = ReadPreset(bytes, norm, name, error);
    Check(read, Fmt("%s: \"%s\" %s", fs::u8path(path).filename().u8string().c_str(), name.c_str(), error.c_str()));
    if (read && ReadPreset(WriteFxp(norm, name), again, name, error)) Check(again == norm, "       the same after writing");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && std::string(argv[1]) == "--signals")
    {
        WriteSignals(fs::u8path(argv[2]));
        return 0;
    }
    if (argc < 2)
    {
        std::printf("usage: ocomp_sound_test <folder of the recordings> [preset.fxp ...]\n       ocomp_sound_test --signals <folder>\n");
        return 2;
    }
    CompareWithOriginal(fs::u8path(argv[1]));
    Curve();
    Rates();
    Files();
    FactoryPresets();
    for (int i = 2; i < argc; ++i) OriginalPreset(argv[i]);
    return Finish();
}
