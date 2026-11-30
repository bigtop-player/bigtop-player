// AnalyzeTests.cpp: tests that start the built bigtop-analyze helper and check its exit code and output.
//
// The model tests run the real model on generated click tracks (never music) and are skipped when
// the model has not been built (tools/build-beat-model.py). The model path comes from the
// BIGTOP_BEAT_MODEL environment variable, else the build's own model.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

constexpr double kRate = 22050.0;

/// What one run of the helper gave.
struct Run {
    int exit = -1;
    std::string out;
    std::string err;
};

/// The process id, so tests that ctest runs in parallel never share a temp file name.
int processId() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

/// A file in the temp folder, named with the process id and removed when the test ends.
struct TempFile {
    fs::path path;
    explicit TempFile(const std::string& name) : path(fs::temp_directory_path() / (std::to_string(processId()) + "-" + name)) {}
    ~TempFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Starts the helper with `args` (already quoted) and collects its exit code, stdout and stderr.
Run analyze(const std::string& args) {
    const TempFile out("bigtop-analyze-test.out");
    const TempFile err("bigtop-analyze-test.err");
    std::string cmd = "\"" BIGTOP_ANALYZE "\" " + args + " >\"" + out.path.string() + "\" 2>\"" + err.path.string() + "\"";
#ifdef _WIN32
    // cmd.exe drops the first and the last quote of a line that starts with one.
    cmd = "\"" + cmd + "\"";
#endif
    const int status = std::system(cmd.c_str());
    Run r;
#ifdef _WIN32
    r.exit = status;
#else
    r.exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    r.out = slurp(out.path);
    r.err = slurp(err.path);
    return r;
}

std::string quoted(const fs::path& p) { return "\"" + p.string() + "\""; }

/// The environment variable `name`, or "" when it is not set.
std::string envVar(const char* name) {
#ifdef _WIN32
    // MSVC deprecates getenv (warning C4996) in favour of _dupenv_s.
    char* value = nullptr;
    size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) return {};
    std::string s(value);
    std::free(value);
    return s;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}

/// The model the model tests use: BIGTOP_BEAT_MODEL, else the one this build made.
fs::path modelPath() {
    const std::string env = envVar("BIGTOP_BEAT_MODEL");
    return env.empty() ? fs::path(BIGTOP_DEFAULT_BEAT_MODEL) : fs::path(env);
}

void writeSamples(const fs::path& p, const std::vector<float>& samples) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size() * sizeof(float)));
}

/// Adds `sound` to `y` starting at `at` seconds, cut at the end of `y`.
void mixIn(std::vector<float>& y, const std::vector<float>& sound, double at) {
    const auto start = static_cast<size_t>(at * kRate);
    for (size_t i = 0; i < sound.size() && start + i < y.size(); ++i) y[start + i] += sound[i];
}

/// A sine burst of `seconds` at `hz` (with an optional pitch drop, as a kick drum) decaying at `decay` per second.
std::vector<float> burst(double seconds, double hz, double drop, double decay, double gain) {
    std::vector<float> s(static_cast<size_t>(seconds * kRate));
    for (size_t i = 0; i < s.size(); ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double f = hz + drop * std::exp(-t * 35.0);
        s[i] = static_cast<float>(gain * std::sin(2.0 * std::numbers::pi * f * t) * std::exp(-t * decay));
    }
    return s;
}

/// Share of `truth` with an entry of `found` within `tolerance` seconds.
double hitRate(const std::vector<double>& truth, const std::vector<double>& found, double tolerance) {
    if (truth.empty()) return 0.0;
    const auto hits = std::count_if(truth.begin(), truth.end(), [&](double t) {
        return std::any_of(found.begin(), found.end(), [&](double f) { return std::abs(f - t) <= tolerance; });
    });
    return static_cast<double>(hits) / static_cast<double>(truth.size());
}

}  // namespace

TEST_CASE("No arguments exits 2") {
    CHECK(analyze("").exit == 2);
}

TEST_CASE("A missing samples file exits 1 with a message") {
    const fs::path missing = fs::temp_directory_path() / "bigtop-no-such-samples.f32";
    const Run r = analyze(quoted(missing));
    CHECK(r.exit == 1);
    CHECK(r.out.empty());
    CHECK_FALSE(r.err.empty());
    CHECK(std::count(r.err.begin(), r.err.end(), '\n') <= 1);  // one line
}

TEST_CASE("A generated click track gets its beats and bars") {
    const fs::path model = modelPath();
    if (!fs::exists(model)) SKIP("no beat model at " + model.string() + " (run tools/build-beat-model.py)");

    // 120 BPM: 60 beats of 4/4 (15 bars), then 60 beats of 3/4 (20 bars). A downbeat is a kick
    // under a high click, the other beats a lower click: a plain metronome accent alone does not
    // tell the model where the bar starts.
    const auto kick = burst(0.2, 45.0, 90.0, 20.0, 1.0);
    const auto high = burst(0.2, 1500.0, 0.0, 150.0, 0.5);
    const auto low = burst(0.2, 1000.0, 0.0, 150.0, 0.5);
    std::vector<float> y(static_cast<size_t>(61.0 * kRate), 0.0f);
    std::vector<double> clicks, bars44;
    for (int k = 0; k < 120; ++k) {
        const double t = 0.5 + 0.5 * k;
        const bool down = k < 60 ? k % 4 == 0 : (k - 60) % 3 == 0;
        clicks.push_back(t);
        if (down && k < 60) bars44.push_back(t);
        if (down) {
            mixIn(y, kick, t);
            mixIn(y, high, t);
        } else {
            mixIn(y, low, t);
        }
    }
    for (float& s : y) s *= 0.5f;
    const TempFile samples("bigtop-analyze-clicks.f32");
    writeSamples(samples.path, y);

    const Run r = analyze("--model " + quoted(model) + " " + quoted(samples.path));
    INFO(r.err);
    REQUIRE(r.exit == 0);
    const auto json = nlohmann::json::parse(r.out);
    const auto beats = json.at("beats").get<std::vector<double>>();
    const auto downbeats = json.at("downbeats").get<std::vector<double>>();
    const double beatHits = hitRate(clicks, beats, 0.020);
    const double barHits = hitRate(bars44, downbeats, 0.020);
    INFO("beats " << beats.size() << ", clicks found " << beatHits << ", 4/4 bar starts found " << barHits);
    CHECK(beatHits >= 0.98);
    CHECK(barHits >= 0.90);
    CHECK(std::is_sorted(beats.begin(), beats.end()));
}

TEST_CASE("A 0.2 s silent file gives empty beats") {
    const fs::path model = modelPath();
    if (!fs::exists(model)) SKIP("no beat model at " + model.string() + " (run tools/build-beat-model.py)");
    const TempFile samples("bigtop-analyze-silence.f32");
    writeSamples(samples.path, std::vector<float>(static_cast<size_t>(0.2 * kRate), 0.0f));

    const Run r = analyze("--model " + quoted(model) + " " + quoted(samples.path));
    INFO(r.err);
    REQUIRE(r.exit == 0);
    CHECK(r.out == "{\"beats\":[],\"downbeats\":[]}\n");
}
