// BeatAnalysis.cpp: the samples file for bigtop-analyze and the helper process run.
#include "bigtop/io/BeatAnalysis.h"
#include "bigtop/Text.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

#include <CDSPResampler.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <nlohmann/json.hpp>

namespace bigtop::io {

namespace {

constexpr double kModelRate = 22050.0;
constexpr const char* kCancelled = "cancelled";
// The helper reads raw little-endian floats; writing the floats as they are is only right on such a machine.
static_assert(std::endian::native == std::endian::little);

/// Removes the file when it goes out of scope, on every path, an exception included.
struct Remover {
    juce::File f;
    ~Remover() { f.deleteFile(); }
};

/// The helper's stdout as a grid; ok is false with a message when it is not one.
AnalysisResult parseGrid(const std::string& text) {
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("beats") || !j.contains("downbeats") || !j["beats"].is_array()
        || !j["downbeats"].is_array())
        return {false, {}, msg("The beat helper's answer is not a beat grid")};
    AnalysisResult r;
    try {
        r.beats.beats = j["beats"].get<std::vector<double>>();
        r.beats.downbeats = j["downbeats"].get<std::vector<double>>();
    } catch (const std::exception&) {
        return {false, {}, msg("The beat helper's answer is not a beat grid")};
    }
    r.ok = true;
    return r;
}

AnalysisResult runAnalyzerImpl(const juce::File& helper, const juce::File& samples, const std::atomic<bool>& cancel,
                               double timeoutSeconds) {
    juce::ChildProcess p;
    if (!helper.existsAsFile() || !p.start(juce::StringArray{helper.getFullPathName(), samples.getFullPathName()},
                                           juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
        return {false, {}, msg("Cannot start %1", {helper.getFullPathName().toStdString()})};
    // The pipe is drained while the helper runs, so a long answer can never fill it and stall the helper;
    // the read ends when the helper does (or is killed).
    std::string output;
    std::thread reader([&] { output = p.readAllProcessOutput().toStdString(); });
    const auto started = juce::Time::getMillisecondCounter();
    const auto limitMs = static_cast<juce::uint32>(std::max(0.0, timeoutSeconds) * 1000.0);
    bool finished = false, cancelled = false;
    for (;;) {
        finished = p.waitForProcessToFinish(100);
        if (finished) break;
        if (cancel.load()) { cancelled = true; break; }
        if (juce::Time::getMillisecondCounter() - started >= limitMs) break;
    }
    if (!finished) {
        p.kill();
        p.waitForProcessToFinish(5000);
    }
    reader.join();
    if (!finished)
        return {false, {}, cancelled ? std::string(kCancelled) : msg("The beat helper took longer than %1 seconds", {std::to_string(static_cast<int>(timeoutSeconds))})};
    if (p.getExitCode() != 0) {
        const auto line = juce::String(output).trim().upToFirstOccurrenceOf("\n", false, false).trim();
        return {false, {}, line.isNotEmpty() ? line.toStdString() : msg("The beat helper failed")};
    }
    return parseGrid(output);
}

}  // namespace

bool writeAnalysisSamples(const juce::File& flac, const juce::File& out, const std::atomic<bool>* cancel) {
    std::unique_ptr<juce::FileOutputStream> stream;
    const auto fail = [&] {
        stream.reset();  // Windows cannot delete an open file
        out.deleteFile();
        return false;
    };
    try {
        const std::unique_ptr<juce::AudioFormatReader> reader(juce::FlacAudioFormat().createReaderFor(new juce::FileInputStream(flac), true));
        const double rate = reader != nullptr ? reader->sampleRate : 0.0;
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels == 0 || !(rate >= 8000.0 && rate <= 768000.0))
            return fail();
        const auto inLen = static_cast<juce::int64>(reader->lengthInSamples);
        const bool resample = rate != kModelRate;
        // Same length as the source in model samples; r8brain's output is latency-compensated, so after
        // flushing this many it is time-aligned (as in convertToShowAudio).
        const auto outLen = resample ? std::llround(static_cast<double>(inLen) * kModelRate / rate) : inLen;
        const int chunk = static_cast<int>(rate);  // 1 s of input
        const auto channels = static_cast<int>(reader->numChannels);

        stream = std::make_unique<juce::FileOutputStream>(out);
        if (stream->failedToOpen()) return false;
        stream->setPosition(0);
        stream->truncate();  // a leftover file of a crashed run must not leak into this one

        std::unique_ptr<r8b::CDSPResampler24> resampler;
        if (resample) resampler = std::make_unique<r8b::CDSPResampler24>(rate, kModelRate, chunk);
        juce::AudioBuffer<float> in(channels, chunk);
        std::vector<double> mono(static_cast<size_t>(chunk));
        std::vector<float> floats;
        juce::int64 readPos = 0, written = 0;
        int flushChunks = 0;  // bounds the zero-feeding flush; the resampler's latency is far below 10 s
        while (written < outLen) {
            if (cancel != nullptr && cancel->load()) return fail();
            const int n = static_cast<int>(std::min<juce::int64>(chunk, inLen - readPos));
            if (n > 0) {
                if (!reader->read(in.getArrayOfWritePointers(), channels, readPos, n)) return fail();
                for (int i = 0; i < n; ++i) {
                    double sum = 0.0;
                    for (int ch = 0; ch < channels; ++ch) sum += static_cast<double>(in.getSample(ch, i));
                    mono[static_cast<size_t>(i)] = sum / channels;
                }
                readPos += n;
            } else if (!resample || ++flushChunks > 10) {
                return fail();
            }
            const double* produced = mono.data();
            int count = n;
            if (resample) {
                const int len = n > 0 ? n : chunk;
                if (n <= 0) std::fill(mono.begin(), mono.end(), 0.0);  // past the end: silence flushes the filter tail
                double* op = nullptr;
                count = resampler->process(mono.data(), len, op);
                produced = op;
            }
            const auto take = static_cast<size_t>(std::min<juce::int64>(count, outLen - written));
            floats.resize(take);
            std::transform(produced, produced + take, floats.begin(), [](double v) { return static_cast<float>(v); });
            if (take > 0 && !stream->write(floats.data(), take * sizeof(float))) return fail();
            written += static_cast<juce::int64>(take);
        }
        stream->flush();
        if (stream->getStatus().failed()) return fail();
        return true;
    } catch (const std::exception&) {
        return fail();
    }
}

AnalysisResult runAnalyzer(const juce::File& helper, const juce::File& samples, const std::atomic<bool>& cancel, double timeoutSeconds) {
    try {
        return runAnalyzerImpl(helper, samples, cancel, timeoutSeconds);
    } catch (const std::exception& e) {
        return {false, {}, e.what()};
    }
}

double analysisTimeoutSeconds(double audioSeconds) { return std::max(300.0, 0.5 * audioSeconds); }

AnalysisResult analyseFile(const juce::File& helper, const juce::File& flac, const std::atomic<bool>& cancel, const juce::File& tempDir) {
    try {
        const Remover samples{tempDir.getChildFile("bigtop_beats_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".f32")};
        if (!writeAnalysisSamples(flac, samples.f, &cancel))
            return {false, {}, cancel.load() ? std::string(kCancelled) : msg("Cannot read the audio of %1 for beat detection", {flac.getFileName().toStdString()})};
        // The samples file holds float32 at the model rate, so its size gives the audio's length.
        const double audioSeconds = static_cast<double>(samples.f.getSize()) / sizeof(float) / kModelRate;
        return runAnalyzer(helper, samples.f, cancel, analysisTimeoutSeconds(audioSeconds));
    } catch (const std::exception& e) {
        return {false, {}, e.what()};
    }
}

juce::File findAnalyzer() {
#if JUCE_WINDOWS
    const char* const exe = "bigtop-analyze.exe";
#else
    const char* const exe = "bigtop-analyze";
#endif
    // In its own folder: the VC runtime DLLs next to it would otherwise sit next to the show exe, where
    // Windows binds every DLL the show process loads (file dialogs' shell extensions, audio drivers) to them.
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("beat-detection").getChildFile(exe);
}

bool analyzerAvailable(const juce::File& helper) { return helper.existsAsFile() && helper.getSiblingFile("beat-this.onnx").existsAsFile(); }

}  // namespace bigtop::io
