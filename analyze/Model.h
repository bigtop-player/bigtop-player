/// @file Model.h
/// @brief The beat model run through ONNX Runtime, one chunk of samples at a time.
#pragma once
#include <span>
#include <string>
#include <vector>

#include <onnxruntime_cxx_api.h>

namespace bigtop::analyze {

/// @brief A loaded beat model (tools/build-beat-model.py): 22.05 kHz mono samples in, one beat and
///        one downbeat logit per 441-sample frame out.
///
/// ONNX Runtime runs with its memory arena off, so memory goes back after each chunk, and with 2
/// intra-op threads, so the show system keeps cores free for the app.
class Model {
public:
    /// @brief Loads the model.
    /// @param path Model file, UTF-8.
    /// @throws Ort::Exception when the file cannot be read or is no valid model.
    explicit Model(const std::string& path);

    /// @brief Runs the model on one chunk.
    /// @param samples Mono samples at 22.05 kHz, at least 513 (the spectrogram's padding).
    /// @param beat Receives the beat logit of each frame: samples.size() / 441 + 1 of them.
    /// @param downbeat Receives the downbeat logit of each frame, as many as `beat`.
    /// @throws Ort::Exception when ONNX Runtime fails.
    void run(std::span<const float> samples, std::vector<float>& beat, std::vector<float>& downbeat);

private:
    Ort::Env env_;
    Ort::Session session_{nullptr};
};

}  // namespace bigtop::analyze
