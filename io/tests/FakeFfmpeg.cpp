// A stand-in for ffmpeg that never finishes, so tests can check that a hung or slow
// ffmpeg is stopped when an import is cancelled. It never writes any file.
#include <chrono>
#include <thread>

int main() {
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
}
