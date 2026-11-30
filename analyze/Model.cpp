#include "Model.h"

#include <array>
#include <cstdint>
#include <filesystem>

namespace bigtop::analyze {

namespace {

/// ONNX Runtime's session options for the helper: no memory arena, so a chunk's buffers are freed
/// when it is done, and 2 intra-op threads, so analysis never takes the whole show system.
Ort::SessionOptions sessionOptions() {
    Ort::SessionOptions options;
    options.DisableCpuMemArena();
    options.SetIntraOpNumThreads(2);
    return options;
}

/// The model path in the form ONNX Runtime wants (UTF-16 on Windows).
std::filesystem::path fromUtf8(const std::string& path) { return std::filesystem::path(std::u8string(path.begin(), path.end())); }

/// Copies the float tensor `value` into `out`.
void copyOut(const Ort::Value& value, std::vector<float>& out) {
    const size_t n = value.GetTensorTypeAndShapeInfo().GetElementCount();
    const float* data = value.GetTensorData<float>();
    out.assign(data, data + n);
}

}  // namespace

// Fatal only: ONNX Runtime's own warnings would end up on stderr, where the app expects at most
// our one-line error message.
Model::Model(const std::string& path)
    : env_(ORT_LOGGING_LEVEL_FATAL, "bigtop-analyze"), session_(env_, fromUtf8(path).c_str(), sessionOptions()) {}

void Model::run(std::span<const float> samples, std::vector<float>& beat, std::vector<float>& downbeat) {
    const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::array<int64_t, 1> shape{static_cast<int64_t>(samples.size())};
    // ONNX Runtime wants a mutable pointer but only reads an input tensor.
    const Ort::Value input = Ort::Value::CreateTensor<float>(memory, const_cast<float*>(samples.data()), samples.size(),
                                                             shape.data(), shape.size());
    const std::array<const char*, 1> inputNames{"samples"};
    const std::array<const char*, 2> outputNames{"beat", "downbeat"};
    auto outputs = session_.Run(Ort::RunOptions{nullptr}, inputNames.data(), &input, 1, outputNames.data(), outputNames.size());
    copyOut(outputs[0], beat);
    copyOut(outputs[1], downbeat);
}

}  // namespace bigtop::analyze
