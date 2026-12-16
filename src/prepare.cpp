#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "parakeet_runtime.h"
#include <iostream>

// Do graph optimization once at build time. Keep the weights external
// so the worker can map them without parsing a 650 MB protobuf.
int main() {
    try {
        auto env=parakeetEnvironment();
        Ort::SessionOptions opt;
        opt.SetIntraOpNumThreads(4);
        opt.SetOptimizedModelFilePath(L"models/parakeet-unified-en-0.6b/ready.onnx");
        opt.AddConfigEntry("session.optimized_model_external_initializers_file_name","ready.data");
        opt.AddConfigEntry("session.optimized_model_external_initializers_min_size_in_bytes","4096");
        Ort::Session enc(env,L"models/parakeet-unified-en-0.6b/encoder.int8.onnx",opt);
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
