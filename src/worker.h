#pragma once
#include "input.h"
#include "progress.h"

// Unnamed shared memory contains controls and meter readings only.
// Speech and text never leave the short-lived worker until insertion.
enum Phase : LONG { Starting, Listening, Finishing, Inserting };
struct Channel {
    input::Target target;
    volatile LONG stop, cancel, phase, level, samples, inserted;
};
struct Mapping {
    Handle file;
    Channel* data=nullptr;
    void map() {
        data=static_cast<Channel*>(MapViewOfFile(file.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(Channel)));
        if (!data) throw Error("Cannot connect to Dictate.");
    }
    void create() {
        SECURITY_ATTRIBUTES attr{sizeof attr,nullptr,TRUE};
        file.h=CreateFileMappingW(INVALID_HANDLE_VALUE,&attr,PAGE_READWRITE,0,sizeof(Channel),nullptr);
        if (!file.h) throw Error("Cannot allocate recording controls.");
        map();
        new(data) Channel{};
    }
    ~Mapping() { if (data) UnmapViewOfFile(data); }
};

struct ComScope {
    HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
};

struct PasteOwner {
    HWND window=nullptr;
    explicit PasteOwner(bool terminal) {
        if (terminal) window=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,
                                             HWND_MESSAGE,nullptr,nullptr,nullptr);
    }
    ~PasteOwner() { if (window) DestroyWindow(window); }
};

int dictate(Channel& c) {
    using namespace input;
    auto valid=[&] { return !c.cancel && c.target.same(); };
    if (!valid()) return FocusChanged;
    if (c.target.nativePassword()) return Password;
    ComScope com;
    Field field;
    if (field.password) return Password;
    if (!valid()) return FocusChanged;
    if (c.stop) return NoSpeech;
    PasteOwner owner(c.target.terminal());
    PasteSlot<> paste;
    ProgressiveText live;
    Microphone mic;
    try { mic.start(); }
    catch (...) { return DeviceError; }
    InterlockedExchange(&c.phase,Listening);
    Session session;
    auto publish=[&](bool final,bool retry=false) {
        Result status=Ok;
        auto emit=[&](const std::wstring& delta) {
            if (!final && (c.stop || paste.pending() || Keyboard::busy())) return false;
            if (!valid() || !field.same()) { status=FocusChanged; return false; }
            if (c.target.nativePassword()) { status=Password; return false; }
            if (!final && c.stop) return false;
            status=deliver(delta,owner.window!=nullptr,owner.window,valid,&paste);
            if (status!=Ok) return false;
            InterlockedExchange(&c.inserted,1);
            return true;
        };
        if (retry) live.retry(session.count,emit);
        else live.update(session.text,session.completeBytes,session.count,final,emit);
        return status;
    };
    auto lastAudio=Clock::now();
    try {
        while (session.count<maxSamples && !c.stop) {
            if (c.cancel) return Cancelled;
            if (!c.target.same()) return FocusChanged;
            paste.pending();
            int before=session.count,priorUpdates=session.updates;
            mic.pump(session,false,&c.stop);
            if (session.count>before) {
                lastAudio=Clock::now();
                InterlockedExchange(&c.samples,session.count);
                InterlockedExchange(&c.level,std::min(100,int(180*std::sqrt(session.peak/32768.))));
                session.peak=0;
            }
            if (!c.stop) {
                auto status=publish(false,session.updates==priorUpdates);
                if (status!=Ok && status!=Busy) return status;
            }
            if (millis(lastAudio)>3000) return DeviceError;
            Sleep(10);
        }
        InterlockedExchange(&c.phase,Finishing);
        if (c.cancel) return Cancelled;
        mic.stop(session);
    } catch (...) { return DeviceError; }
    session.finish();
    if (session.text.empty()) return live.hasText()?Ok:NoSpeech;
    paste.flush();
    auto since=Clock::now();
    while (Keyboard::busy() && millis(since)<2000 && !c.cancel) Sleep(10);
    if (!valid()) return FocusChanged;
    InterlockedExchange(&c.phase,Inserting);
    return publish(true);
}

struct Recording {
    Mapping channel;
    Handle process,job;
    Clock::time_point started=Clock::now();
    Clock::time_point cancelledAt{};
    input::Result cancelled=input::Ok;
    void launch(const fs::path& exe,input::Target target) {
        channel.create();
        channel.data->target=target;
        // Shut the microphone down even if the tray process closes unexpectedly.
        job.h=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job.h || !SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof limits))
            throw Error("Cannot prepare recorder.");
        std::wstring cmd=L"\""+exe.wstring()+L"\" --record "+
            std::to_wstring(reinterpret_cast<uintptr_t>(channel.file.h));
        STARTUPINFOW si{};
        si.cb=sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                            CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi))
            throw Error("Cannot start recording.");
        Handle thread;
        process.h=pi.hProcess;
        thread.h=pi.hThread;
        if (!AssignProcessToJobObject(job.h,process.h) || ResumeThread(thread.h)==DWORD(-1)) {
            TerminateProcess(process.h,input::Cancelled);
            throw Error("Could not start the microphone worker.");
        }
    }
    void cancel(input::Result why) {
        if (channel.data->phase==Inserting || cancelled!=input::Ok) return;
        cancelled=why;
        cancelledAt=Clock::now();
        InterlockedExchange(&channel.data->cancel,1);
    }
};
