#pragma once
#include <complex>

// NeMo's 16 kHz frontend: 25 ms Hann window, 10 ms hop, 128 Slaney
// filters. Recompute only the bounded window the encoder will consume.
class MelFeatures {
    using Complex=std::complex<float>;
    static constexpr int fftSize=512,bands=128;
    static constexpr double pi=3.141592653589793;
    std::array<Complex,fftSize/2> roots;
    std::array<int,fftSize> reversed{};
    std::array<float,400> hann;
    struct Weight { int bin; float value; };
    std::array<std::vector<Weight>,bands> filters;
public:
    MelFeatures() {
        for (int i=0;i<fftSize;++i) {
            for (int bit=0;bit<9;++bit)
                reversed[i]=2*reversed[i]+((i>>bit)&1);
        }
        for (int i=0;i<fftSize/2;++i) roots[i]=std::polar(1.f,float(-2*pi*i/fftSize));
        for (int i=0;i<400;++i) hann[i]=float(0.5-0.5*std::cos(2*pi*i/399));
        const double step=std::log(6.4)/27;
        double edges[bands+2];
        for (int i=0;i<bands+2;++i) {
            double mel=i*(15+std::log(8.)/step)/(bands+1);
            edges[i]=mel<15 ? mel*1000/15 : 1000*std::exp((mel-15)*step);
        }
        for (int b=0;b<bands;++b) {
            double lo=edges[b],mid=edges[b+1],hi=edges[b+2];
            for (int k=0;k<=fftSize/2;++k) {
                double hz=double(k*rate)/fftSize;
                double w=std::min((hz-lo)/(mid-lo),(hi-hz)/(hi-mid));
                if (w>0) filters[b].push_back({k,float(2*w/(hi-lo))});
            }
        }
    }
    std::vector<float> compute(const float* audio,int samples,int frames) const {
        std::vector<float> result(frames*bands);
        for (int t=0;t<frames;++t) {
            std::array<Complex,fftSize> bin{};
            for (int i=0;i<400;++i) {
                int j=t*160+i-200;
                if (j>=0 && j<samples) bin[reversed[i+56]]=audio[j]*hann[i];
            }
            for (int half=1;half<fftSize;half*=2) {
                for (int j=0;j<fftSize;j+=half*2) {
                    for (int k=0;k<half;++k) {
                        auto v=bin[j+k+half]*roots[k*(fftSize/2/half)];
                        bin[j+k+half]=bin[j+k]-v;
                        bin[j+k]+=v;
                    }
                }
            }
            for (int b=0;b<bands;++b) {
                float power=0;
                for (auto [k,w]:filters[b]) power+=w*std::norm(bin[k]);
                result[b*frames+t]=std::log(power+0x1p-24f);
            }
        }
        for (int b=0;b<bands;++b) {
            auto row=result.data()+b*frames;
            double mean=0,var=0;
            for (int i=0;i<frames;++i) mean+=row[i];
            mean/=frames;
            for (int i=0;i<frames;++i) var+=(row[i]-mean)*(row[i]-mean);
            auto scale=1/(std::sqrt(var/(frames-1))+1e-5);
            for (int i=0;i<frames;++i) row[i]=float((row[i]-mean)*scale);
        }
        return result;
    }
};
