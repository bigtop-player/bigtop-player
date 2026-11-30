// A stand-in for bigtop-analyze, so tests need no model and no ONNX Runtime. Its behaviour comes from the
// environment variable BIGTOP_FAKE_ANALYZER when set, else from the samples file's name (the last argument):
// ok (default) prints a fixed grid, fail exits 1 with a message, hang sleeps until killed, junk prints invalid JSON.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

int main(int argc, char** argv) {
    std::string mode;
#ifdef _WIN32
    char* env = nullptr;
    size_t len = 0;
    if (_dupenv_s(&env, &len, "BIGTOP_FAKE_ANALYZER") == 0 && env != nullptr) {
        mode = env;
        std::free(env);
    }
#else
    if (const char* env = std::getenv("BIGTOP_FAKE_ANALYZER")) mode = env;
#endif
    if (mode.empty() && argc > 1) {
        const std::string name = argv[argc - 1];
        for (const char* m : {"fail", "hang", "junk"})
            if (name.find(m) != std::string::npos) mode = m;
    }
    if (mode == "fail") {
        std::fputs("model could not be loaded\n", stderr);
        return 1;
    }
    if (mode == "hang")
        for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
    if (mode == "junk") {
        std::fputs("{not json", stdout);
        return 0;
    }
    std::fputs("{\"beats\":[0.5,1.0,1.5,2.0],\"downbeats\":[0.5,2.0]}\n", stdout);
    return 0;
}
