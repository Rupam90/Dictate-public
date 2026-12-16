#pragma once
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <filesystem>
#include <stdexcept>
#include <cstring>
inline Ort::Env parakeetEnvironment() {
    auto dll=LoadLibraryExW(std::filesystem::absolute("runtime/onnxruntime.dll").c_str(),nullptr,
                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) throw std::runtime_error("Cannot load ONNX Runtime");
    FARPROC address=GetProcAddress(dll,"OrtGetApiBase");
    decltype(&OrtGetApiBase) getBase=nullptr;
    std::memcpy(&getBase,&address,sizeof getBase);
    auto api=getBase?getBase()->GetApi(ORT_API_VERSION):nullptr;
    if (!api) throw std::runtime_error("Incompatible ONNX Runtime");
    Ort::InitApi(api);
    return Ort::Env(ORT_LOGGING_LEVEL_ERROR,"Dictate");
}
