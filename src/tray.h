#pragma once
#include "worker.h"
#include "wave.h"

namespace tray {
constexpr UINT callback=WM_APP+5;
constexpr UINT toggle=10,cancel=11;
constexpr UINT_PTR refresh=1;
constexpr auto title=L"Dictate";
constexpr auto windowClass=L"MoonshineDictate.Indicator";
constexpr auto hint=L"Dictate  |  F4  |  Right-click to quit";

HICON makeIcon() {
    // A blue waveform in a dark circle, with a transparent surround.
    DWORD pixels[32*32]{};
    int bars[]={3,7,11,6,3};
    for (int y=0;y<32;y++) for (int x=0;x<32;x++) {
        if ((x-16)*(x-16)+(y-16)*(y-16)>235) continue;
        DWORD color=0xff161d28;
        for (int i=0;i<5;i++)
            if (std::abs(x-(6+i*5))<2 && std::abs(y-16)<=bars[i]) color=0xff399fff;
        pixels[32*y+x]=color;
    }
    WORD mask[64]{};
    ICONINFO info{TRUE,0,0,CreateBitmap(32,32,1,1,mask),CreateBitmap(32,32,1,32,pixels)};
    HICON icon=CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(info.hbmColor);
    return icon;
}

struct App {
    fs::path exe;
    HWND window=nullptr;
    NOTIFYICONDATAW tray{};
    UINT restart=RegisterWindowMessageW(L"TaskbarCreated");
    std::unique_ptr<Recording> active;
    WaveSurface surface;
    bool esc=false;
    explicit App(fs::path path):exe(std::move(path)) {}
    void installIcon() {
        tray.cbSize=sizeof tray;
        tray.hWnd=window;
        tray.uID=1;
        tray.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP;
        tray.uCallbackMessage=callback;
        if (!tray.hIcon) tray.hIcon=makeIcon();
        wcscpy_s(tray.szTip,hint);
        Shell_NotifyIconW(NIM_ADD,&tray);
    }
    // Show feedback only when the user hovers over the tray icon.
    void tip(const wchar_t* text) {
        wcscpy_s(tray.szTip,text);
        Shell_NotifyIconW(NIM_MODIFY,&tray);
    }
    void begin() {
        auto target=input::Target::capture();
        if (!target.window) { tip(L"Dictate | Focus a text field first."); return; }
        if (target.nativePassword()) { tip(L"Dictate | Password field skipped."); return; }
        auto worker=std::make_unique<Recording>();
        worker->launch(exe,target);
        active=std::move(worker);
        esc=RegisterHotKey(window,cancel,MOD_NOREPEAT,VK_ESCAPE)!=FALSE;
        tip(hint);
        if (!SetTimer(window,refresh,32,nullptr)) throw Error("Cannot update waveform.");
    }
    void end(DWORD code) {
        KillTimer(window,refresh);
        ShowWindow(window,SW_HIDE);
        surface.reset();
        if (esc) UnregisterHotKey(window,cancel);
        esc=false;
        if (active->cancelled!=input::Ok) code=active->cancelled;
        active.reset();
        switch(code) {
        case input::Ok: case input::Cancelled: tip(hint); break;
        case input::NoSpeech: tip(L"Dictate | No speech detected."); break;
        case input::FocusChanged: tip(L"Dictate | Focus changed. Recording stopped."); break;
        case input::DeviceError: tip(L"Dictate | Check the microphone and permissions."); break;
        case input::Password: tip(L"Dictate | Password field skipped."); break;
        case input::Busy: tip(L"Dictate | Release the shortcut after pressing it."); break;
        case input::InsertError: tip(L"Dictate | Could not type into this app."); break;
        case input::TimeOut: tip(L"Dictate | Recording timed out. Please try again."); break;
        default: tip(L"Dictate | Check the model and runtime files.");
        }
    }
    void updateWave(const Channel& c) {
        bool listening=c.phase==Listening && !c.stop && !c.cancel;
        // The dots are the cue to speak. Wait for waveInStart to succeed,
        // even when accessibility checks or device startup take a while.
        if (!IsWindowVisible(window)) {
            if (!listening) return;
            surface.place(window,c.target.window);
        }
        if (surface.wave.advance(c.samples,c.level,listening)) surface.draw(window);
    }
    void tick() {
        if (!active) return;
        if (WaitForSingleObject(active->process.h,0)==WAIT_OBJECT_0) {
            DWORD code=input::EngineError;
            GetExitCodeProcess(active->process.h,&code);
            end(code);
            return;
        }
        auto& c=*active->channel.data;
        if (!c.target.same() && !c.cancel) active->cancel(input::FocusChanged);
        int age=millis(active->started);
        if (active->cancelled!=input::Ok && millis(active->cancelledAt)>1200) {
            end(active->cancelled);
            return;
        }
        if (age>195000 || (c.phase==Starting && age>8000)) {
            end(input::TimeOut);
            return;
        }
        updateWave(c);
    }
    void menu() {
        auto popup=CreatePopupMenu();
        AppendMenuW(popup,MF_STRING|MF_GRAYED,0,L"Dictate    /    F4");
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        AppendMenuW(popup,MF_STRING,1,L"Quit Dictate");
        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(window);
        auto action=TrackPopupMenu(popup,TPM_RIGHTBUTTON|TPM_RETURNCMD,
                                   pt.x,pt.y,0,window,nullptr);
        DestroyMenu(popup);
        PostMessageW(window,WM_NULL,0,0);
        if (action==1) PostMessageW(window,WM_CLOSE,0,0);
    }
    LRESULT handle(UINT msg,WPARAM w,LPARAM l) {
        if (msg==restart && restart) { installIcon(); return 0; }
        switch (msg) {
        case WM_HOTKEY:
            if (w==toggle) {
                if (!active) begin();
                else InterlockedExchange(&active->channel.data->stop,1);
            } else if (w==cancel && active) active->cancel(input::Cancelled);
            return 0;
        case WM_TIMER:
            if (w==refresh) tick();
            return 0;
        case callback:
            if (l==WM_RBUTTONUP) menu();
            return 0;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_CLOSE:
            if (active) active->cancel(input::Cancelled);
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE,&tray);
            if (tray.hIcon) DestroyIcon(tray.hIcon);
            UnregisterHotKey(window,toggle);
            if (esc) UnregisterHotKey(window,cancel);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window,msg,w,l);
    }
    static LRESULT CALLBACK dispatch(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
        auto app=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (!app) return DefWindowProcW(hwnd,msg,w,l);
        try { return app->handle(msg,w,l); }
        catch (...) {
            if (app->active) app->end(input::EngineError);
            else app->tip(L"Dictate | Could not start recording.");
            return 0;
        }
    }
    int run() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        Handle single;
        single.h=CreateMutexW(nullptr,FALSE,L"Local\\MoonshineDictate.English");
        if (GetLastError()==ERROR_ALREADY_EXISTS) return 0;
        checkModel();
        WNDCLASSW cls{};
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.lpfnWndProc=dispatch;
        cls.lpszClassName=windowClass;
        if (!RegisterClassW(&cls)) throw Error("Could not create the recording indicator.");
        window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST|WS_EX_LAYERED|WS_EX_TRANSPARENT,
            windowClass,title,WS_POPUP,0,0,0,0,nullptr,nullptr,cls.hInstance,nullptr);
        if (!window) throw Error("Could not create the recording indicator.");
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        if (!RegisterHotKey(window,toggle,MOD_NOREPEAT,VK_F4))
            throw Error("F4 is already in use. Close the conflicting app and retry.");
        installIcon();
        MSG msg;
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }
};
} // namespace tray
