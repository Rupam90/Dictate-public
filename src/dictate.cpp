#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>
#ifndef DICTATE_PARAKEET
#include "api.h"
#endif
#include "vocabulary.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Error = std::runtime_error;
constexpr int rate = 16000;
constexpr int chunk = 1024; // 64 ms
constexpr int updateSamples = 4 * chunk;
#ifdef DICTATE_LITE
// Six 64 ms blocks (384 ms) pair with 2 encoder threads and the 350 ms clipboard hold.
constexpr int liveInterval = 6 * chunk;
#elif defined(DICTATE_FAST_DESKTOP)
// Five 64 ms blocks (320 ms) leave room for the 300 ms terminal clipboard hold.
constexpr int liveInterval = 5 * chunk;
#else
constexpr int liveInterval = 2 * updateSamples;
#endif
constexpr int maxSamples = 180 * rate;
#ifdef DICTATE_PARAKEET
constexpr auto modelDir = "models/parakeet-unified-en-0.6b";
constexpr auto modelName = "Parakeet Unified English INT8";
#elif defined(DICTATE_TINY)
constexpr auto modelDir = "models/moonshine-tiny-streaming-en";
constexpr auto modelArch = MOONSHINE_MODEL_ARCH_TINY_STREAMING;
constexpr auto modelName = "Moonshine Tiny English";
#else
constexpr auto modelDir = "models/moonshine-small-streaming-en";
constexpr auto modelArch = MOONSHINE_MODEL_ARCH_SMALL_STREAMING;
constexpr auto modelName = "Moonshine Small English";
#endif
constexpr auto terms = "Codex CLI,Herdr,TypeScript,GitHub,git diff,git status,npm,Rust,C++";

int millis(Clock::time_point start) {
    return int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count());
}

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset() {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = nullptr;
    }
};

std::wstring wide(const std::string& utf8) {
    const auto n = MultiByteToWideChar(CP_UTF8,0,utf8.data(),int(utf8.size()),nullptr,0);
    std::wstring result(n,L' ');
    if (n) MultiByteToWideChar(CP_UTF8,0,utf8.data(),int(utf8.size()),result.data(),n);
    return result;
}

std::string memory(bool peak=false) {
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof counters)) return "?";
    auto bytes = peak ? counters.PeakWorkingSetSize : counters.WorkingSetSize;
    char buf[48];
    std::snprintf(buf,sizeof buf,"%.1f MiB",double(bytes)/1048576);
    return buf;
}

void checkModel() {
    const std::pair<const char*,uintmax_t> files[]={
#ifdef DICTATE_PARAKEET
        {"ready.onnx",1004393},{"ready.data",652502016},
        {"decoder_joint.int8.onnx",8995064},{"vocab.txt",4929}
#elif defined(DICTATE_TINY)
        {"adapter.ort",1319616},{"cross_kv.ort",1287504},{"decoder_kv.ort",32748720},
        {"encoder.ort",7675392},{"frontend.model.ort",23392},{"frontend.weights.ort",2093416},
        {"streaming_config.json",509},{"tokenizer.bin",249974}
#else
        {"adapter.ort",2870320},{"cross_kv.ort",5356496},{"decoder_kv.ort",82043616},
        {"encoder.ort",44148536},{"frontend.model.ort",26992},{"frontend.weights.ort",7769416},
        {"streaming_config.json",512},{"tokenizer.bin",249974}
#endif
    };
    for (auto [name,bytes]:files) {
        auto f=fs::path(modelDir)/name;
        if (!fs::is_regular_file(f)||fs::file_size(f)!=bytes)
            throw Error("Missing or incomplete model file: "+f.string());
    }
    if (!fs::is_regular_file("runtime/onnxruntime.dll"))
        throw Error("Missing runtime/onnxruntime.dll. Run build.ps1.");
#ifndef DICTATE_PARAKEET
    if (!fs::is_regular_file("runtime/moonshine.dll"))
        throw Error("Missing runtime/moonshine.dll. Run build.ps1.");
#endif
}

// Only the short-lived recording process loads the inference runtime.
#ifdef DICTATE_PARAKEET
#include "parakeet.h"
#else
class Recognizer {
    HMODULE dll;
    int t=-1,s=-1;
    template<class T> T symbol(const char* name) {
        FARPROC address=GetProcAddress(dll,name);
        if (!address) throw Error(std::string("Incompatible runtime: ")+name);
        T fn;
        static_assert(sizeof fn==sizeof address);
        std::memcpy(&fn,&address,sizeof fn);
        return fn;
    }
    static HMODULE load() {
        checkModel();
        auto h=LoadLibraryExW(fs::absolute("runtime/moonshine.dll").c_str(),nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!h) throw Error("Cannot load the Moonshine runtime. Windows error "+std::to_string(GetLastError()));
        return h;
    }
#define BIND(fn) decltype(&moonshine_##fn) fn=symbol<decltype(&moonshine_##fn)>("moonshine_" #fn)
    BIND(load_transcriber_from_files);
    BIND(transcriber_set_keyterms);
    BIND(create_stream);
    BIND(start_stream);
    BIND(transcribe_add_audio_to_stream);
    BIND(transcribe_stream);
    BIND(stop_stream);
    BIND(free_stream);
    BIND(free_transcriber);
    BIND(error_to_string);
#undef BIND
    int check(int code) {
        if (code<0) throw Error(std::string("Moonshine: ")+error_to_string(code));
        return code;
    }
public:
    Recognizer():dll(load()) {
        t=check(load_transcriber_from_files(modelDir,modelArch,
                                            nullptr,0,MOONSHINE_HEADER_VERSION));
        check(transcriber_set_keyterms(t,terms));
        s=check(create_stream(t,0));
        check(start_stream(t,s));
    }
    ~Recognizer() {
        if (s>=0) free_stream(t,s);
        if (t>=0) free_transcriber(t);
        // Windows releases the DLL and ONNX arenas when the worker exits.
    }
    void add(const int16_t* samples,int n) {
        std::array<float,chunk> audio;
        for (int i=0;i<n;++i) audio[i]=samples[i]/32768.f;
        check(transcribe_add_audio_to_stream(t,s,audio.data(),n,rate,0));
    }
    std::string decode(bool final,size_t& completeBytes) {
        if (final) check(stop_stream(t,s));
        transcript_t* out=nullptr;
        check(transcribe_stream(t,s,0,&out));
        std::string text;
        completeBytes=0;
        for (uint64_t i=0;out && i<out->line_count;++i) {
            auto p=out->lines[i].text;
            if (!p) continue;
            std::string line(p);
            for (char& c:line) if ((unsigned char)c<32 || c==127) c=' ';
            auto a=line.find_first_not_of(' ');
            if (a==std::string::npos) continue;
            if (!text.empty()) text+=' ';
            // Clean each line before measuring its completed UTF-8 prefix.
            text+=cleanPhrase(line.substr(a,line.find_last_not_of(' ')-a+1));
            if (out->lines[i].is_complete) completeBytes=text.size();
        }
        return text;
    }
};

#endif

struct Session {
    Clock::time_point started=Clock::now();
    Recognizer engine;
    int loadMs=millis(started),count=0;
#ifdef DICTATE_FAST_DESKTOP
    int nextUpdate=10*chunk;
#elif defined(DICTATE_PARAKEET)
    int nextUpdate=3*updateSamples;
#else
    int nextUpdate=4*updateSamples;
#endif
    int firstMs=-1,finishMs=0,peak=0,updates=0;
    size_t completeBytes=0;
    std::string text;
    void feed(const int16_t* samples,int n,bool allowDecode=true) {
        if (!n) return;
        engine.add(samples,n);
        count+=n;
        for (int i=0;i<n;++i) peak=std::max(peak,std::abs(int(samples[i])));
        if (!allowDecode || count<nextUpdate) return;
        text=engine.decode(false,completeBytes);
        ++updates;
        if (!text.empty() && firstMs<0) firstMs=millis(started);
#ifdef DICTATE_FAST_DESKTOP
        nextUpdate=count+(count<19*chunk ? 3*chunk : liveInterval);
#elif defined(DICTATE_PARAKEET)
        nextUpdate=count+(count<6*updateSamples ? updateSamples : liveInterval);
#else
        nextUpdate+=updateSamples;
#endif
    }
    void finish() {
        auto start=Clock::now();
        text=engine.decode(true,completeBytes);
        finishMs=millis(start);
    }
    std::string stats() const {
        char buf[220];
        std::snprintf(buf,sizeof buf,"%.1f s audio   |   Load %d ms   |   Final decode %d ms   |   Peak %s",
                      double(count)/rate,loadMs,finishMs,memory(true).c_str());
        return buf;
    }
};

// WinMM queues audio while the model loads so speech at the beginning is retained.
struct Microphone {
    static constexpr int capacity=80;
    struct Block { WAVEHDR header{}; int16_t data[chunk]{}; };
    std::vector<Block> buffers=std::vector<Block>(capacity);
    HWAVEIN mic=nullptr;
    int head=0;
    static WAVEFORMATEX format() {
        return {WAVE_FORMAT_PCM,1,rate,rate*2,2,16,0};
    }
    static void check(MMRESULT result) {
        if (!result) return;
        char error[256]={};
        waveInGetErrorTextA(result,error,sizeof error);
        throw Error(std::string("Microphone: ")+error+
                    " Check Windows Sound input and microphone privacy settings.");
    }
    static void query() {
        auto fmt=format();
        check(waveInOpen(nullptr,WAVE_MAPPER,&fmt,0,0,WAVE_FORMAT_QUERY));
    }
    void start() {
        auto fmt=format();
        check(waveInOpen(&mic,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL));
        for (auto& b:buffers) {
            b.header.lpData=reinterpret_cast<LPSTR>(b.data);
            b.header.dwBufferLength=sizeof b.data;
            check(waveInPrepareHeader(mic,&b.header,sizeof b.header));
            check(waveInAddBuffer(mic,&b.header,sizeof b.header));
        }
        check(waveInStart(mic));
    }
    bool done(int index) const { return (buffers[index].header.dwFlags&WHDR_DONE)!=0; }
    void pump(Session& session,bool draining=false,const volatile LONG* stopFlag=nullptr) {
        if (!draining && done((head+capacity-1)%capacity))
            throw Error("Audio could not keep up. Please retry with fewer busy applications.");
        for (int i=0;i<(draining?capacity:4) && done(head);++i) {
            auto& b=buffers[head];
            int n=int(b.header.dwBytesRecorded/2);
            if (n>chunk) throw Error("Invalid microphone buffer.");
            bool allow=!draining && (!stopFlag || !*stopFlag);
            session.feed(b.data,n,allow);
            if (!draining) {
                b.header.dwBytesRecorded=0;
                check(waveInAddBuffer(mic,&b.header,sizeof b.header));
            }
            head=(head+1)%capacity;
        }
    }
    void stop(Session& session) {
        check(waveInReset(mic)); // returns the last partial buffer too
        pump(session,true);
        close();
    }
    void close() {
        if (!mic) return;
        waveInReset(mic);
        for (auto& b:buffers) if (b.header.dwFlags&WHDR_PREPARED)
            waveInUnprepareHeader(mic,&b.header,sizeof b.header);
        waveInClose(mic);
        mic=nullptr;
    }
    ~Microphone() { close(); }
};

#include "tray.h"

// File mode exercises the same streaming engine without opening an audio device.
int fromWave(const fs::path& path,bool paced) {
    std::ifstream in(path,std::ios::binary);
    auto read=[&](void* dst,size_t size) {
        if (!in.read(static_cast<char*>(dst),size)) throw Error("Missing or truncated WAV file.");
    };
    char riff[12];
    read(riff,sizeof riff);
    if (std::memcmp(riff,"RIFF",4)||std::memcmp(riff+8,"WAVE",4))
        throw Error("Expected RIFF WAV audio.");
    bool valid=false;
    uint32_t bytes=0;
    for (;;) {
        char id[4];
        uint32_t len;
        read(id,4);
        read(&len,4);
        if (!std::memcmp(id,"data",4)) { bytes=len; break; }
        auto pos=in.tellg();
        if (!std::memcmp(id,"fmt ",4) && len>=16) {
            WAVEFORMATEX fmt{};
            read(&fmt,16);
            valid=fmt.wFormatTag==WAVE_FORMAT_PCM && fmt.nChannels==1 &&
                fmt.nSamplesPerSec==rate && fmt.wBitsPerSample==16 && fmt.nBlockAlign==2;
        }
        in.seekg(pos+std::streamoff(len)+std::streamoff(len%2));
    }
    if (!valid || bytes%2 || bytes>2*maxSamples || !bytes)
        throw Error("Use 16 kHz mono, signed 16-bit PCM WAV of up to 180 seconds.");
    Session session;
    ProgressiveText progress,terminal;
    int firstTerminal=-1;
    std::wstring draft,terminalDraft;
    auto appendTerminal=[&](const std::wstring& delta) {
        if (firstTerminal<0) firstTerminal=millis(session.started);
        if (paced) std::cout<<"Terminal batch "<<millis(session.started)<<" ms\n";
        terminalDraft+=delta;
        return true;
    };
    auto append=[&](const std::wstring& delta) {
        draft+=delta;
        return true;
    };
    auto utf8=[](const std::wstring& value) {
        int n=WideCharToMultiByte(CP_UTF8,0,value.data(),int(value.size()),nullptr,0,nullptr,nullptr);
        std::string text(n,' ');
        if (n) WideCharToMultiByte(CP_UTF8,0,value.data(),int(value.size()),text.data(),n,nullptr,nullptr);
        return text;
    };
    while (bytes) {
        int16_t block[chunk];
        auto size=std::min<uint32_t>(sizeof block,bytes);
        read(block,size);
        if (paced) {
            int due=int((session.count+size/2)*1000LL/rate);
            int wait=due-millis(session.started);
            if (wait>0) Sleep(DWORD(wait));
        }
        int prior=session.updates;
        session.feed(block,int(size/2));
        bytes-=size;
        if (session.updates!=prior) {
            auto before=draft.size();
            progress.update(session.text,session.completeBytes,session.count,false,append);
            terminal.update(session.text,session.completeBytes,session.count,false,appendTerminal);
            if (draft.size()>before)
                std::cout<<"Live  "<<session.count*1000LL/rate<<" ms  +"<<utf8(draft.substr(before))<<'\n';
        }
    }
    session.finish();
    progress.update(session.text,session.completeBytes,session.count,true,append);
    terminal.update(session.text,session.completeBytes,session.count,true,appendTerminal);
    if (paced) std::cout<<"First terminal output "<<firstTerminal<<" ms   |   End delay "
                       <<millis(session.started)-session.count*1000LL/rate<<" ms\n";
    std::cout<<"Draft  "<<utf8(draft)<<"\n";
    std::cout<<"Terminal  "<<utf8(terminalDraft)<<"\n";
    std::cout<<"Final  "<<session.text<<"\n"<<session.stats()<<"\n";
    return session.text.empty()?2:0;
}

int wmain(int argc,wchar_t** argv) {
    try {
        std::wstring path(32768,L'\0');
        auto n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
        if (!n || n>=path.size()) throw Error("Cannot find the executable directory.");
        path.resize(n);
        fs::path exe(path);
        std::wstring mode=argc>1?argv[1]:L"";
        bool paced=mode==L"--paced-wav";
        auto wav=(mode==L"--wav" || paced) && argc==3 ? fs::absolute(argv[2]) : fs::path();
        fs::current_path(exe.parent_path());
        if (argc==1) return tray::App(exe).run();
        // Only the short-lived worker and file tests need interactive speed.
        // If Windows declines the hint, keep its default scheduling policy.
        PROCESS_POWER_THROTTLING_STATE power{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                              PROCESS_POWER_THROTTLING_EXECUTION_SPEED,0};
        SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof power);
        if (argc==2 && mode==L"--check") {
            Session test;
            std::cout<<modelName<<" ready in "<<test.loadMs<<" ms. RAM "<<memory()<<".\n";
            Microphone::query();
            std::cout<<"Windows accepts 16 kHz mono input. Microphone was not opened.\n";
            return 0;
        }
        if (argc==3 && (mode==L"--wav" || paced)) return fromWave(wav,paced);
        if (argc==3 && mode==L"--record") {
            Mapping ipc;
            ipc.file.h=reinterpret_cast<HANDLE>(std::stoull(argv[2]));
            ipc.map();
            return dictate(*ipc.data);
        }
        std::cerr<<"Usage: Dictate.exe [--check | --wav FILE | --paced-wav FILE]\n";
        return 1;
    } catch (const std::exception& e) {
        if (argc==1) MessageBoxW(nullptr,wide(e.what()).c_str(),L"Dictate",MB_OK|MB_ICONWARNING);
        else std::cerr<<e.what()<<'\n';
        return argc==3 && std::wstring(argv[1])==L"--record" ? int(input::EngineError) : 1;
    }
}
