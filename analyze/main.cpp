// main.cpp: bigtop-analyze: finds the beats and downbeats of a file of samples and prints them as JSON.
//
// Usage: `bigtop-analyze [--model FILE] SAMPLES.f32`. SAMPLES.f32 holds raw float32 mono samples
// at 22.05 kHz (the app decodes and resamples the audio file into it). The model defaults to
// beat-this.onnx next to the exe. On success it prints `{"beats":[...],"downbeats":[...]}` (seconds,
// 3 decimals) and exits 0; bad arguments exit 2; an unreadable file or model or an ONNX Runtime
// error exits 1 with one English line on stderr.
#include "Model.h"

#include <bigtop/BeatGrid.h>

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using bigtop::analyze::Model;

constexpr int64_t kHop = 441;     // samples per model frame at 22.05 kHz: 50 frames a second
constexpr double kFps = 50.0;

/// Thrown for an unreadable input; main prints the message and exits 1.
struct Failure {
    std::string message;
};

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

/// Analysis is never urgent and must not compete with the app for the CPU during a show.
void lowerPriority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    if (nice(10) == -1) {
        // Priority unchanged; the analysis still works.
    }
#endif
}

std::vector<float> readSamples(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw Failure{"Cannot read the samples file " + utf8(path) + "."};
    const auto bytes = static_cast<size_t>(in.tellg());
    if (bytes % sizeof(float) != 0) throw Failure{"The samples file " + utf8(path) + " is not raw float32 samples."};
    std::vector<float> samples(bytes / sizeof(float));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(samples.data()), static_cast<std::streamsize>(bytes)))
        throw Failure{"Cannot read the samples file " + utf8(path) + "."};
    return samples;
}

/// Runs the model over the whole file chunk by chunk, exactly as tools/build-beat-model.py's
/// predict() does, and returns one beat and one downbeat logit per frame of the file.
void runModel(Model& model, const std::vector<float>& samples, std::vector<float>& beat, std::vector<float>& downbeat) {
    const auto count = static_cast<int64_t>(samples.size());
    const int64_t frames = count / kHop + 1;  // frame i is centred on sample i * 441
    beat.assign(static_cast<size_t>(frames), 0.0f);
    downbeat.assign(static_cast<size_t>(frames), 0.0f);
    std::vector<float> chunk, chunkBeat, chunkDownbeat;
    for (const bigtop::FrameChunk& c : bigtop::chunkFrames(frames)) {
        // (length - 1) * 441 + 1 samples give exactly `length` frames; outside the file is silence.
        chunk.assign(static_cast<size_t>((c.length - 1) * kHop + 1), 0.0f);
        for (int64_t i = 0; i < static_cast<int64_t>(chunk.size()); ++i) {
            const int64_t s = c.start * kHop + i;
            if (s >= 0 && s < count) chunk[static_cast<size_t>(i)] = samples[static_cast<size_t>(s)];
        }
        model.run(chunk, chunkBeat, chunkDownbeat);
        if (static_cast<int64_t>(chunkBeat.size()) < c.keepEnd || static_cast<int64_t>(chunkDownbeat.size()) < c.keepEnd)
            throw Failure{"The beat model returned fewer frames than expected."};
        for (int64_t f = c.keepBegin; f < c.keepEnd; ++f) {
            beat[static_cast<size_t>(c.start + f)] = chunkBeat[static_cast<size_t>(f)];
            downbeat[static_cast<size_t>(c.start + f)] = chunkDownbeat[static_cast<size_t>(f)];
        }
    }
}

void appendTimes(std::string& out, const std::vector<double>& times) {
    out += '[';
    for (size_t i = 0; i < times.size(); ++i) {
        if (i > 0) out += ',';
        char buf[32];
        // to_chars: always a '.' decimal point, whatever the locale.
        const auto end = std::to_chars(buf, buf + sizeof buf, times[i], std::chars_format::fixed, 3).ptr;
        out.append(buf, end);
    }
    out += ']';
}

/// One line for stderr: the app shows the message, so a multi-line text from ONNX Runtime is joined.
std::string oneLine(std::string s) {
    for (char& ch : s)
        if (ch == '\n' || ch == '\r') ch = ' ';
    return s;
}

int analyze(const std::vector<std::string>& args) {
    fs::path model, samples;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--model" && i + 1 < args.size() && model.empty()) {
            model = fs::path(std::u8string(args[i + 1].begin(), args[i + 1].end()));
            ++i;
        } else if (samples.empty() && !args[i].empty() && args[i].rfind("--", 0) != 0) {
            samples = fs::path(std::u8string(args[i].begin(), args[i].end()));
        } else {
            samples.clear();
            break;
        }
    }
    if (samples.empty()) {
        std::fputs("Usage: bigtop-analyze [--model FILE] SAMPLES.f32\n", stderr);
        return 2;
    }
    // shortcut: the exe's folder from argv[0], which holds the full path when the app starts the
    // helper; use the OS's own exe path if the helper is ever started through PATH.
    if (model.empty()) model = fs::absolute(fs::path(std::u8string(args[0].begin(), args[0].end()))).parent_path() / "beat-this.onnx";
    lowerPriority();
    try {
        const std::vector<float> input = readSamples(samples);
        if (!fs::exists(model)) throw Failure{"Cannot find the beat model " + utf8(model) + "."};
        Model net(utf8(model));
        std::vector<float> beat, downbeat;
        runModel(net, input, beat, downbeat);
        const bigtop::Beats found = bigtop::pickPeaks(beat, downbeat, kFps);
        std::string json = "{\"beats\":";
        appendTimes(json, found.beats);
        json += ",\"downbeats\":";
        appendTimes(json, found.downbeats);
        json += "}\n";
        std::fwrite(json.data(), 1, json.size(), stdout);
        return std::fflush(stdout) == 0 ? 0 : 1;
    } catch (const Failure& f) {
        std::fprintf(stderr, "%s\n", oneLine(f.message).c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Beat detection failed: %s\n", oneLine(e.what()).c_str());
    }
    return 1;
}

}  // namespace

#ifdef _WIN32
// wmain: the arguments arrive as UTF-16, so paths outside the ANSI code page survive.
int wmain(int argc, wchar_t** argv) {
    // Binary stdout: the JSON ends in "\n", not "\r\n".
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 1;
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) args.push_back(utf8(fs::path(argv[i])));
    return analyze(args);
}
#else
int main(int argc, char** argv) { return analyze(std::vector<std::string>(argv, argv + argc)); }
#endif
