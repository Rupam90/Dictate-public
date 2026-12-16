#pragma once

namespace tray {
// A short history of mic peaks, newest in the middle. The outer bars follow
// the same voice a few frames later. No artificial oscillation during silence.
struct Wave {
    static constexpr int radius=5;
    static constexpr int count=2*radius+1;
    std::array<float,radius+1> peaks{};
    std::array<float,count> heights{};
    LONG lastSamples=0;

    static RECT bounds(RECT work,UINT dpi) {
        int w=MulDiv(76,dpi,96),h=MulDiv(36,dpi,96);
        int x=work.left+(work.right-work.left-w)/2, y=work.top+MulDiv(10,dpi,96);
        return {x,y,x+w,y+h};
    }
    bool advance(LONG samples,LONG level,bool listening) {
        if (listening && samples!=lastSamples) {
            lastSamples=samples;
            for (int i=radius;i>0;--i) peaks[i]=peaks[i-1];
            peaks[0]=std::clamp((level-7.f)/85.f,0.f,1.f);
        }
        bool changed=false;
        constexpr float shape[]={1.f,.72f,.88f,.57f,.39f,.22f};
        for (int i=0;i<count;++i) {
            int distance=std::abs(i-radius);
            float goal=listening?peaks[distance]*shape[distance]:0.f;
            float& value=heights[i];
            if (value==goal) continue;
            value+=(goal-value)*(goal>value?.68f:.36f);
            if (std::abs(goal-value)<.008f) value=goal;
            changed=true;
        }
        return changed;
    }

    // Draw antialiased capsules directly into a transparent premultiplied
    // BGRA surface. The subtle darker edge keeps the blue visible over white.
    void render(DWORD* pixels,int width,int height) const {
        std::fill_n(pixels,width*height,DWORD(0));
        float scale=height/36.f;
        float r=1.95f*scale;
        for (int i=0;i<count;++i) {
            float cx=width*.5f+float(i-radius)*6.4f*scale;
            float half=(.25f+12.8f*heights[i])*scale;
            int left=std::max(0,int(cx-r-1.5f));
            int right=std::min(width,int(cx+r+2.f));
            for (int y=0;y<height;++y) {
                float dy=std::max(0.f,std::abs(y+.5f-height*.5f)-half);
                if (dy>r+1.4f) continue;
                float t=(y+.5f)/height;
                for (int x=left;x<right;++x) {
                    float dx=x+.5f-cx;
                    float d=std::sqrt(dx*dx+dy*dy)-r;
                    float a=std::clamp(.85f-d,0.f,1.f);
                    if (a==0.f) continue;
                    float inner=std::clamp(.35f-d,0.f,1.f);
                    auto channel=[&](float value){return DWORD(a*value+.5f);};
                    DWORD red=channel(11.f+inner*(68.f-45.f*t));
                    DWORD green=channel(60.f+inner*(154.f-104.f*t));
                    DWORD blue=channel(162.f+inner*93.f);
                    pixels[y*width+x]=(channel(255)<<24)|(red<<16)|(green<<8)|blue;
                }
            }
        }
    }
};

class WaveSurface {
    HDC dc=nullptr;
    HBITMAP bitmap=nullptr;
    HGDIOBJ prior=nullptr;
    DWORD* pixels=nullptr;
    POINT origin{};
    SIZE size{};
public:
    Wave wave;
    WaveSurface()=default;
    WaveSurface(const WaveSurface&)=delete;
    WaveSurface& operator=(const WaveSurface&)=delete;
    ~WaveSurface() { reset(); }
    void reset() {
        if (dc && prior) SelectObject(dc,prior);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc=nullptr; bitmap=nullptr; prior=nullptr; pixels=nullptr;
        wave={};
    }
    void place(HWND window,HWND target) {
        reset();
        MONITORINFO monitor{sizeof monitor};
        if (!GetMonitorInfoW(MonitorFromWindow(target,MONITOR_DEFAULTTONEAREST),&monitor))
            throw Error("Cannot locate the focused screen.");
        auto work=monitor.rcWork;
        // Move the hidden window to the target screen first to get its own DPI.
        SetWindowPos(window,HWND_TOPMOST,work.left,work.top,1,1,SWP_NOACTIVATE);
        auto rect=Wave::bounds(work,GetDpiForWindow(window));
        origin={rect.left,rect.top};
        size={rect.right-rect.left,rect.bottom-rect.top};
        BITMAPINFO info{};
        auto& header=info.bmiHeader;
        header.biSize=sizeof header;
        header.biWidth=size.cx;
        header.biHeight=-size.cy;
        header.biPlanes=1;
        header.biBitCount=32;
        header.biCompression=BI_RGB;
        dc=CreateCompatibleDC(nullptr);
        void* bits=nullptr;
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if (!dc || !bitmap || !bits) throw Error("Cannot allocate waveform.");
        pixels=static_cast<DWORD*>(bits);
        prior=SelectObject(dc,bitmap);
        draw(window);
        SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
    void draw(HWND window) {
        wave.render(pixels,size.cx,size.cy);
        POINT src{};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(window,nullptr,&origin,&size,dc,&src,0,&blend,ULW_ALPHA))
            throw Error("Cannot draw waveform.");
    }
};
} // namespace tray
