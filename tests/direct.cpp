// The test never sends system input or touches the real clipboard.
#define wmain applicationMain
#include "../src/dictate.cpp"
#undef wmain
#include <cassert>

namespace {
void waveformChecks() {
    tray::Wave wave;
    for (UINT dpi:{96u,120u,144u,192u}) {
        RECT work{-1920,120,0,1200};
        auto bounds=tray::Wave::bounds(work,dpi);
        assert(std::abs(bounds.left+bounds.right+1920)<=1);
        assert(bounds.top==120+MulDiv(10,dpi,96));
        assert(bounds.right-bounds.left==MulDiv(76,dpi,96));
        assert(bounds.bottom-bounds.top==MulDiv(36,dpi,96));
    }
    constexpr int w=76,h=36;
    std::array<DWORD,w*h> quiet,voice;
    wave.render(quiet.data(),w,h);
    assert(!wave.advance(1024,0,true));
    assert(wave.advance(2048,100,true));
    assert(wave.heights[tray::Wave::radius]>0.f && wave.heights[0]==0.f);
    for (int i=3;i<10;++i) {
        wave.advance(1024*i,i%2?100:60,true);
        wave.advance(1024*i,0,true);
    }
    wave.render(voice.data(),w,h);
    int ink=0;
    for (auto pixel:voice) {
        if (!pixel) continue;
        assert((pixel&255)>=(pixel>>16&255)); // blue
        assert((pixel&255)<=(pixel>>24)); // premultiplied alpha
        ++ink;
    }
    assert(ink>400 && ink<w*h/2 && voice!=quiet);
    assert(!voice[0] && !voice[w*h-1]);
    for (int i=0;i<35;++i) wave.advance(1024*(10+i),0,true);
    wave.render(voice.data(),w,h);
    assert(voice==quiet);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto focus=GetForegroundWindow();
    DWORD style=WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT;
    auto overlay=CreateWindowExW(style,L"STATIC",L"",WS_POPUP,0,0,0,0,
                                 nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(overlay);
    tray::App app(L"");
    app.window=overlay;
    Channel c{};
    c.target.window=focus;
    app.updateWave(c);
    assert(!IsWindowVisible(overlay));
    c.phase=Listening;
    c.cancel=1;
    app.updateWave(c);
    assert(!IsWindowVisible(overlay));
    c.cancel=0;
    app.updateWave(c);
    RECT actual{};
    GetWindowRect(overlay,&actual);
    MONITORINFO screen{sizeof screen};
    GetMonitorInfoW(MonitorFromWindow(focus,MONITOR_DEFAULTTONEAREST),&screen);
    auto expected=tray::Wave::bounds(screen.rcWork,GetDpiForWindow(overlay));
    assert(EqualRect(&actual,&expected) && GetForegroundWindow()==focus);
    assert(GetWindowTextLengthW(overlay)==0 && IsWindowVisible(overlay));
    c.samples=1024;
    c.level=85;
    app.updateWave(c);
    assert(app.surface.wave.heights[tray::Wave::radius]>0);
    DestroyWindow(overlay);
    std::cout<<"Passed top-center placement, DPI, transparency, audio response, silence and focus tests.\n";
}

HWND edit;
bool held=false,rich=false;
int sends=0;
std::wstring clipboard=L"prior";
struct MockPaste {
    std::wstring old=clipboard;
    explicit MockPaste(HWND) {}
    bool set(const std::wstring& s) {
        if (rich) return false;
        clipboard=s;
        return true;
    }
    ~MockPaste() { clipboard=old; }
};
struct MockKeyboard {
    static bool busy() { return held; }
    static bool send(INPUT* keys,size_t count) {
        ++sends;
        if (keys[0].ki.wVk==VK_CONTROL) {
            assert(count==6);
            const WORD expected[]={VK_CONTROL,VK_SHIFT,'V','V',VK_SHIFT,VK_CONTROL};
            for (size_t i=0;i<count;++i) {
                assert(keys[i].ki.wVk==expected[i]);
                assert(keys[i].ki.dwFlags==DWORD(i<3?0:KEYEVENTF_KEYUP));
            }
            SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(clipboard.c_str()));
            return true;
        }
        assert(count%2==0);
        for (size_t i=0;i<count;i+=2) {
            auto down=keys[i].ki,up=keys[i+1].ki;
            assert(down.wVk==0 && down.dwFlags==KEYEVENTF_UNICODE);
            assert(up.dwFlags==(KEYEVENTF_UNICODE|KEYEVENTF_KEYUP) && up.wScan==down.wScan);
            assert(down.wScan>=32);
            SendMessageW(edit,WM_CHAR,down.wScan,0);
        }
        return true;
    }
};
std::wstring result() {
    wchar_t text[500]{};
    GetWindowTextW(edit,text,int(std::size(text)));
    return text;
}

void progressChecks() {
    using namespace input;
    assert(cleanPhrase("Use moon sign tiny, then Moonshine dining.")=="Use Moonshine Tiny, then Moonshine Tiny.");
    assert(cleanPhrase("Open the rave file!")=="Open the wave file!");
    assert(cleanPhrase("Rave form.")=="Waveform.");
    assert(cleanPhrase("Show me the Git div.")=="Show me the git diff.");
    assert(cleanPhrase("Edit the div in git div.html")=="Edit the div in git div.html");
    for (std::string s:{"What is my moon sign?", "Dining at a rave.", "A rave review.",
                        "rave file.txt", "crave files", "moon sign. Tiny", "um, go go go"})
        assert(cleanPhrase(s)==s);
    auto focused=[] {return true;};
    auto type=[&](const std::wstring& part) {
        return deliver<MockKeyboard,MockPaste>(part,false,nullptr,focused)==Ok;
    };
    SetWindowTextW(edit,L"before HERE after");
    SendMessageW(edit,EM_SETSEL,7,11);
    ProgressiveText live(false);
    int sample=4*updateSamples;
    auto update=[&](const std::string& words,bool final=false) {
        live.update(words,0,sample,final,type);
        sample+=updateSamples;
    };
    update("Open the Type one");
    assert(!live.hasText() && result()==L"before HERE after");
    update("Open the TypeScript file");
    assert(!live.hasText() && result()==L"before HERE after");
    update("Open the TypeScript file");
    assert(result()==L"before Open the after");
    update("Open the TypeScript file and");
    assert(result()==L"before Open the after"); // rate-limited
    held=true;
    update("Open the TypeScript file and run");
    assert(result()==L"before Open the after"); // defer without advancing
    held=false;
    update("Open the TypeScript file and run");
    assert(result()==L"before Open the TypeScript file after");
    update("Open the TypeScript file, and run the tests.",true);
    update("Open the TypeScript file, and run the tests.",true);
    assert(result()==L"before Open the TypeScript file, and run the tests. after");

    auto replay=[](std::string first,std::string final) {
        ProgressiveText stream(true);
        std::wstring out;
        auto add=[&](auto& s){ out+=s; return true; };
        stream.update(first,0,4*updateSamples,false,add);
        stream.update(first,0,5*updateSamples,false,add);
        stream.update(first,0,6*updateSamples,false,add);
        stream.update(final,0,7*updateSamples,true,add);
        return out;
    };
    assert(replay("run tests","Run tests.")==L"Run tests.");
    assert(replay("test the login and run","test login and run again")==L"test the login and run again");
    assert(replay("show Git Hub and run","show GitHub and run tests")==L"show Git Hub and run tests");
    assert(replay("show GitHub and run","show Git Hub and run tests")==L"show GitHub and run tests");
    assert(replay("run the old tests here","run the new tests here now")==L"run the old tests here now");
    assert(replay("go go go to school","go go go to school now")==L"go go go to school now");
    assert(replay(cleanPhrase("Use moon sign tiny for speech"),
                  cleanPhrase("Use Moonshine Tiny for speech."))==L"Use Moonshine Tiny for speech.");

    ProgressiveText revised(false);
    std::wstring typed;
    auto append=[&](const std::wstring& part){ typed+=part; return true; };
    for (int i=4;i<=5;++i) revised.update("Move the wave to wave.",0,i*updateSamples,false,append);
    revised.update("Move the waveform to the top",0,6*updateSamples,false,append);
    assert(typed==L"Move the");
    revised.update("Move the waveform to the top.",0,7*updateSamples,true,append);
    assert(typed==L"Move the waveform to the top.");

    ProgressiveText terminal(true);
    std::wstring out;
    auto add=[&](const std::wstring& delta){ out+=delta; return true; };
    std::string phrase="Hello.";
    terminal.update(phrase,phrase.size(),4*updateSamples,false,add);
    terminal.update(phrase,phrase.size(),5*updateSamples,false,add);
    assert(out==L"Hello.");
    terminal.update("Hello. Test this now",6,6*updateSamples,false,add);
    terminal.update("Hello. Test this now",6,7*updateSamples,false,add);
    assert(out==L"Hello.");
    terminal.update("Hello. Test this now",6,8*updateSamples,false,add);
    assert(out==L"Hello. Test"); // Esc skips the unconfirmed tail
    PasteSlot<MockPaste> slot;
    auto part=[&](const wchar_t* text) {
        return deliver<MockKeyboard,MockPaste>(text,true,nullptr,focused,&slot);
    };
    assert(part(L" first")==Ok);
    assert(clipboard==L" first" && slot.pending());
    assert(part(L" too soon")==Busy);
    slot.flush();
    assert(!slot.pending() && clipboard==L"prior");
    assert(part(L" last")==Ok);
    slot.flush();
    assert(clipboard==L"prior");
    std::cout<<"Passed incremental selection, cadence, deferral, revisions, repeated words, pauses and final flush.\n";
}
}

int wmain(int argc,wchar_t** argv) {
    using namespace input;
    assert(argc==2);
#ifdef DICTATE_PARAKEET
    assert(parakeetPiece("is")+parakeetPiece("\u2581")+parakeetPiece("##very")==" is very");
    // Exercise the frontend at both window edges without an audio device.
    MelFeatures mel;
    std::vector<float> samples(16001);
    auto silence=mel.compute(samples.data(),int(samples.size()),101);
    assert(silence.size()==128*101);
    for (float x:silence) assert(x==0);
    samples.front()=samples.back()=1;
    auto impulses=mel.compute(samples.data(),int(samples.size()),101);
    for (float x:impulses) assert(std::isfinite(x));
    assert(*std::max_element(impulses.begin(),impulses.end())>1);
#endif
    waveformChecks();
    edit=CreateWindowExW(0,L"EDIT",L"before HERE after",WS_POPUP|ES_AUTOHSCROLL,0,0,300,50,
                         nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(edit);
    auto insert=[](const wchar_t* value,bool terminal,int checks=10) {
        return deliver<MockKeyboard,MockPaste>(value,terminal,nullptr,[&]{return --checks>=0;});
    };
    SendMessageW(edit,EM_SETSEL,7,11);
    assert(insert(L"TypeScript \u2014 git diff",false)==Ok);
    assert(result()==L"before TypeScript \u2014 git diff after");
    assert(insert(L"\nnext\rtest",true)==Ok);
    assert(result()==L"before TypeScript \u2014 git diff next test after");
    assert(clipboard==L"prior");
    rich=true;
    assert(insert(L"!",true)==Ok);
    assert(result()==L"before TypeScript \u2014 git diff next test! after");
    rich=false;
    assert(insert(L"",false)==NoSpeech);
    assert(insert(L"lost focus",false,0)==FocusChanged);
    assert(insert(L"moved",true,1)==FocusChanged);
    assert(clipboard==L"prior");
    held=true;
    assert(insert(L"modifier",false)==Busy);
    assert(sends==3);
    held=false;
    progressChecks();
    Target t{};
    t.control=edit;
    assert(!t.nativePassword());
    SendMessageW(edit,EM_SETPASSWORDCHAR,'*',0);
    assert(t.nativePassword());
    DestroyWindow(edit);
    std::cout<<"Passed selection, Unicode, terminal chord, single line, clipboard, focus, modifiers and password.\n";

    // A null target exercises the actual worker IPC, but cannot start capture.
    Recording worker;
    worker.launch(fs::absolute(argv[1]),{});
    assert(WaitForSingleObject(worker.process.h,4000)==WAIT_OBJECT_0);
    DWORD code=0;
    assert(GetExitCodeProcess(worker.process.h,&code) && code==FocusChanged);
    assert(worker.channel.data->phase==Starting);
    worker.cancel(Cancelled);
    assert(worker.channel.data->cancel==1);
    std::cout<<"Passed worker launch, early focus rejection and cancellation signaling.\n";
}
