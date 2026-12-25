#pragma once
#include <ole2.h>
#include <shellapi.h>
#include <uiautomationclient.h>
#include <wrl/client.h>
#include <cwctype>

namespace input {
using Microsoft::WRL::ComPtr;

struct Target {
    HWND window=nullptr;
    HWND control=nullptr;
    DWORD pid=0;

    static Target capture() {
        Target t;
        t.window=GetForegroundWindow();
        GUITHREADINFO info{sizeof(GUITHREADINFO)};
        DWORD thread=GetWindowThreadProcessId(t.window,&t.pid);
        if (!thread || !GetGUIThreadInfo(thread,&info) || !info.hwndFocus ||
            (info.flags & (GUI_INMENUMODE|GUI_POPUPMENUMODE|GUI_INMOVESIZE)) ||
            t.pid==GetCurrentProcessId() || t.window==GetShellWindow()) return {};
        t.control=info.hwndFocus;
        return t;
    }
    bool same() const {
        auto current=capture();
        return window && current.window==window && current.control==control && current.pid==pid;
    }
    bool terminal() const {
        Handle proc;
        proc.h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        wchar_t path[1024];
        DWORD len=DWORD(std::size(path));
        if (!proc.h || !QueryFullProcessImageNameW(proc.h,0,path,&len)) return false;
        auto name=fs::path(path).filename().wstring();
        return !_wcsicmp(name.c_str(),L"herdr-app.exe") ||
               !_wcsicmp(name.c_str(),L"WindowsTerminal.exe");
    }
    bool nativePassword() const {
        wchar_t name[64]={};
        GetClassNameW(control,name,int(std::size(name)));
        return (!_wcsicmp(name,L"Edit") || !_wcsnicmp(name,L"RichEdit",8)) &&
               (GetWindowLongPtrW(control,GWL_STYLE)&ES_PASSWORD);
    }
};

// A browser may use one HWND for multiple fields. Compare accessibility
// identities too when available. Never read the contents of the field.
struct Field {
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationElement> initial;
    bool password=false;
    Field() {
        if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&automation))) &&
            SUCCEEDED(automation->GetFocusedElement(&initial)) && initial) {
            BOOL flag=FALSE;
            initial->get_CurrentIsPassword(&flag);
            password=flag!=FALSE;
        }
    }
    bool same() {
        if (!initial) return true;
        ComPtr<IUIAutomationElement> now;
        if (FAILED(automation->GetFocusedElement(&now)) || !now) return false;
        BOOL flag=FALSE,match=FALSE;
        now->get_CurrentIsPassword(&flag);
        if (flag) return false;
        return SUCCEEDED(automation->CompareElements(initial.Get(),now.Get(),&match)) && match;
    }
};

bool modifiersDown() {
    for (int key:{VK_CONTROL,VK_MENU,VK_SHIFT,VK_LWIN,VK_RWIN,VK_F4})
        if (GetAsyncKeyState(key)&0x8000) return true;
    return false;
}

INPUT key(WORD vkey,WORD scan,DWORD flags) {
    INPUT i{};
    i.type=INPUT_KEYBOARD;
    i.ki.wVk=vkey;
    i.ki.wScan=scan;
    i.ki.dwFlags=flags;
    return i;
}

std::wstring singleLine(std::wstring s) {
    for (auto& ch:s)
        if (ch<32 || (ch>=127 && ch<=159) || ch==0x2028 || ch==0x2029) ch=L' ';
    return s;
}

std::vector<INPUT> typing(const std::wstring& s) {
    std::vector<INPUT> events;
    events.reserve(2*s.size());
    for (auto ch:s) {
        events.push_back(key(0,ch,KEYEVENTF_UNICODE));
        events.push_back(key(0,ch,KEYEVENTF_UNICODE|KEYEVENTF_KEYUP));
    }
    return events;
}

// Herdr uses Ctrl+Shift+V for text. Windows Terminal supports the same chord.
// Restore plain text only if no other program has changed the clipboard.
// Rich content is left untouched and uses the Unicode typing path instead.
class TemporaryText {
    HWND owner;
    DWORD seq=0;
    HGLOBAL oldText=nullptr;
    UINT noHistory=RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    bool open() {
        for (int i=0;i<10;++i) {
            if (OpenClipboard(owner)) return true;
            Sleep(10);
        }
        return false;
    }
    static HGLOBAL allocate(const void* bytes,SIZE_T n) {
        auto h=GlobalAlloc(GMEM_MOVEABLE,n);
        auto p=h?GlobalLock(h):nullptr;
        if (!p) { if (h) GlobalFree(h); return nullptr; }
        std::memcpy(p,bytes,n);
        GlobalUnlock(h);
        return h;
    }
    bool canSave() {
        for (UINT f=EnumClipboardFormats(0);f;f=EnumClipboardFormats(f)) {
            if (f!=CF_TEXT && f!=CF_OEMTEXT && f!=CF_UNICODETEXT && f!=CF_LOCALE)
                return false;
        }
        if (!CountClipboardFormats()) return true;
        auto handle=GetClipboardData(CF_UNICODETEXT);
        if (!handle) return false;
        auto size=GlobalSize(handle);
        if (!size || size>4*1024*1024) return false;
        auto data=GlobalLock(handle);
        if (!data) return false;
        oldText=allocate(data,size);
        GlobalUnlock(handle);
        return oldText!=nullptr;
    }
    void restore() {
        if (!EmptyClipboard()) return;
        if (oldText && SetClipboardData(CF_UNICODETEXT,oldText)) oldText=nullptr;
    }
public:
    explicit TemporaryText(HWND window):owner(window) {}
    bool set(const std::wstring& text) {
        if (!noHistory || !open()) return false;
        if (!canSave()) { CloseClipboard(); return false; }
        DWORD exclude=1;
        auto mark=allocate(&exclude,sizeof exclude);
        auto data=allocate(text.c_str(),(text.size()+1)*sizeof(wchar_t));
        if (data && mark && EmptyClipboard()) {
            if (SetClipboardData(noHistory,mark)) {
                mark=nullptr;
                if (SetClipboardData(CF_UNICODETEXT,data)) data=nullptr;
            }
            if (data) restore();
            else seq=GetClipboardSequenceNumber();
        }
        if (data) GlobalFree(data);
        if (mark) GlobalFree(mark);
        CloseClipboard();
        return seq!=0;
    }
    ~TemporaryText() {
        if (seq && open()) {
            if (seq==GetClipboardSequenceNumber()) restore();
            CloseClipboard();
        }
        if (oldText) GlobalFree(oldText);
    }
};

enum Result { Ok=0, Cancelled=2, FocusChanged, NoSpeech, DeviceError, InsertError,
              EngineError, Password, Busy, TimeOut };

struct Keyboard {
    static bool busy() {
        if (modifiersDown()) return true;
        // Let the application finish moving the caret before inserting text.
        for (int key:{VK_LBUTTON,VK_LEFT,VK_RIGHT,VK_UP,VK_DOWN,VK_HOME,VK_END,VK_PRIOR,VK_NEXT})
            if (GetAsyncKeyState(key)&0x8000) return true;
        return false;
    }
    static bool send(INPUT* keys,size_t n) {
        return SendInput(UINT(n),keys,sizeof(INPUT))==n;
    }
};

// Keep temporary terminal paste data available while the mic keeps running.
// Restore it on the recording loop or before returning from the worker.
template<class Paste=TemporaryText>
class PasteSlot {
    std::unique_ptr<Paste> active;
    Clock::time_point until{};
public:
    bool pending() {
        if (active && Clock::now()>=until) active.reset();
        return active!=nullptr;
    }
    void keep(std::unique_ptr<Paste> value) {
        active=std::move(value);
#ifdef DICTATE_LITE
        until=Clock::now()+std::chrono::milliseconds(350);
#elif defined(DICTATE_FAST_DESKTOP)
        until=Clock::now()+std::chrono::milliseconds(300);
#else
        until=Clock::now()+std::chrono::milliseconds(400);
#endif
    }
    void flush() {
        while (pending()) Sleep(10);
    }
    ~PasteSlot() { flush(); }
};

template<class Keys=Keyboard,class Paste=TemporaryText,class StillFocused>
Result deliver(const std::wstring& raw,bool terminal,HWND owner,StillFocused valid,
               PasteSlot<Paste>* slot=nullptr) {
    auto s=singleLine(raw);
    if (s.empty()) return NoSpeech;
    if (!valid()) return FocusChanged;
    if (Keys::busy() || (slot && slot->pending())) return Busy;
    if (terminal) {
        auto paste=std::make_unique<Paste>(owner);
        if (paste->set(s)) {
            INPUT chord[]={key(VK_CONTROL,0,0),key(VK_SHIFT,0,0),key('V',0,0),
                           key('V',0,KEYEVENTF_KEYUP),key(VK_SHIFT,0,KEYEVENTF_KEYUP),
                           key(VK_CONTROL,0,KEYEVENTF_KEYUP)};
            if (!valid()) return FocusChanged;
            if (Keys::busy()) return Busy;
            if (!Keys::send(chord,std::size(chord))) return InsertError;
            if (slot) slot->keep(std::move(paste));
#ifdef DICTATE_LITE
            else Sleep(350);
#elif defined(DICTATE_FAST_DESKTOP)
            else Sleep(300);
#else
            else Sleep(400);
#endif
            return Ok;
        }
    }
    auto keys=typing(s);
    if (!valid()) return FocusChanged;
    if (Keys::busy()) return Busy;
    return Keys::send(keys.data(),keys.size())?Ok:InsertError;
}
} // namespace input
