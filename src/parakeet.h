#pragma once
#include "mel.h"
#include "parakeet_runtime.h"

inline std::string parakeetPiece(const std::string& word) {
    // The vocabulary mixes ## continuations and a standalone SentencePiece
    // word boundary. The latter must not appear in the typed text.
    if (word=="\u2581") return " ";
    return word.rfind("##",0)==0 ? word.substr(2) : " "+word;
}

// Buffered RNN-T decoding. Work in 80 ms encoder frames so a moving
// window never changes the alignment of an already consumed frame.
class Recognizer {
    static constexpr int blank=1024,frameSamples=1280;
    struct State {
        std::array<float,1280> h{},c{};
        int32_t last=blank;
        std::string text;
    };
    static Ort::Env initialize() {
        checkModel();
        return parakeetEnvironment();
    }
    Ort::Env env=initialize();
    Ort::MemoryInfo cpu=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    Ort::Session load(const char* file,int threads,bool prepared=false) {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(threads);
        if (prepared) {
            options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_DISABLE_ALL);
            // The input length varies. Reuse the CPU arena without keeping
            // a separate memory pattern for every encoder input shape.
            options.DisableMemPattern();
#ifdef DICTATE_FAST_DESKTOP
            // Avoid repacking the encoder at the start of every short prompt
            // so load stays ~0.75 s and private RAM stays ~105 MiB.
            options.AddConfigEntry("session.disable_prepacking","1");
#endif
        }
        options.AddConfigEntry("session.intra_op.allow_spinning","0");
        return Ort::Session(env,(fs::path(modelDir)/file).c_str(),options);
    }
#ifdef DICTATE_LITE
    // Two encoder threads keep active CPU low (~9% Task Manager) on unpacked weights.
    Ort::Session encoder=load("ready.onnx",2,true);
#else
    Ort::Session encoder=load("ready.onnx",4,true);
#endif
    Ort::Session decoder=load("decoder_joint.int8.onnx",1);
    MelFeatures mel;
    std::array<std::string,blank> pieces;
    // Only retain the encoder's left context and provisional tail.
    std::vector<float> audio;
    int lastVoice=0,consumed=0,quietSinceVoice=0,unchangedDecodes=0;
    bool hasVoice=false;
    size_t decodedSamples=0;
    std::string prefix,lastText,lastNewText;
    float previous=0;
    State saved;

    void resetUtterance(bool keepLead) {
        if (!lastText.empty()) prefix=lastText;
        constexpr int lead=4*frameSamples; // 320 ms rolling pre-speech lead-in
        if (keepLead && int(audio.size())>lead)
            audio.erase(audio.begin(),audio.end()-lead);
        else if (!keepLead)
            audio.clear();
        saved={};
        consumed=0;
        lastVoice=0;
        hasVoice=false;
        quietSinceVoice=0;
        unchangedDecodes=0;
        lastNewText.clear();
        decodedSamples=audio.size();
    }
    static std::string joinText(const std::string& a,const std::string& b) {
        if (a.empty()) return b;
        if (b.empty()) return a;
        return a+" "+b;
    }

    template<class T>
    Ort::Value tensor(T* data,size_t n,std::initializer_list<int64_t> dims) {
        return Ort::Value::CreateTensor(cpu,data,n,dims.begin(),dims.size());
    }
    void predict(State& s,float* frame) {
        const char* inputs[]={"encoder_outputs","targets","target_length","input_states_1","input_states_2"};
        const char* outputs[]={"outputs","output_states_1","output_states_2"};
        int32_t one=1;
        Ort::Value args[]={tensor(frame,1024,{1,1024,1}),tensor(&s.last,1,{1,1}),
            tensor(&one,1,{1}),tensor(s.h.data(),1280,{2,1,640}),tensor(s.c.data(),1280,{2,1,640})};
        for (int i=0;i<10;++i) {
            auto out=decoder.Run(Ort::RunOptions{nullptr},inputs,args,5,outputs,3);
            auto scores=out[0].GetTensorData<float>();
            int token=int(std::max_element(scores,scores+blank+1)-scores);
            if (token==blank) break;
            s.text+=pieces[token];
            s.last=token;
            std::copy_n(out[1].GetTensorData<float>(),1280,s.h.begin());
            std::copy_n(out[2].GetTensorData<float>(),1280,s.c.begin());
        }
    }
public:
    Recognizer() {
        std::ifstream vocab(fs::path(modelDir)/"vocab.txt");
        // This export omits the unknown piece at ID 0. ## joins a word.
        for (int i=1;i<blank;++i) {
            std::string word;
            if (!std::getline(vocab,word)) throw Error("Incomplete Parakeet vocabulary");
            pieces[i]=parakeetPiece(word);
        }
    }
    void add(const int16_t* samples,int n) {
        constexpr int preSpeechCap=4*frameSamples; // 320 ms rolling pre-speech buffer
        for (int i=0;i<n;++i) {
            float value=samples[i]/32768.f;
            int mag=std::abs(int(samples[i]));
            if (!hasVoice) {
                // Keep a fresh 320 ms rolling lead-in before speech starts so soft
                // initial consonants are preserved while faint breaths (<= 180)
                // never trigger phantom words.
                audio.push_back(value-0.97f*previous);
                previous=value;
                if (mag>180) {
                    if (int(audio.size())>preSpeechCap)
                        audio.erase(audio.begin(),audio.end()-preSpeechCap);
                    hasVoice=true;
                    lastVoice=int(audio.size());
                    quietSinceVoice=0;
                } else if (int(audio.size())>=2*preSpeechCap) {
                    audio.erase(audio.begin(),audio.end()-preSpeechCap);
                }
                continue;
            }
            if (mag<=64) {
                ++quietSinceVoice;
                // After >= 2 s of quiet following a finalized utterance, freeze
                // it into prefix and switch back to the rolling 320 ms pre-speech
                // buffer so faint breaths never hallucinate and resumed speech
                // keeps soft initial consonants on a fresh acoustic window.
                if (quietSinceVoice>=2*rate && decodedSamples==audio.size()) {
                    resetUtterance(true);
                    continue;
                }
                if (int(audio.size())-lastVoice>=rate) continue;
            } else {
                quietSinceVoice=0;
            }
            audio.push_back(value-0.97f*previous);
            previous=value;
            if (mag>64) lastVoice=int(audio.size());
        }
    }
    std::string decode(bool final,size_t& completeBytes) {
        completeBytes=0;
        if (!hasVoice || audio.size()<1600) {
            completeBytes=prefix.size();
            return prefix;
        }
        bool complete=final || int(audio.size())-lastVoice>rate*3/5;
        if (decodedSamples==audio.size()) {
            completeBytes=complete ? lastText.size() : prefix.size();
            return lastText;
        }
        int n=int(audio.size());
        int64_t frames=(n+159)/160;
        auto features=mel.compute(audio.data(),n,int(frames));
        const char* names[]={"audio_signal","length"};
        const char* results[]={"outputs","encoded_lengths"};
        Ort::Value args[]={tensor(features.data(),features.size(),{1,128,frames}),tensor(&frames,1,{1})};
        auto encoded=encoder.Run(Ort::RunOptions{nullptr},names,args,2,results,2);
        auto shape=encoded[0].GetTensorTypeAndShapeInfo().GetShape();
        auto length=*encoded[1].GetTensorData<int64_t>();
        if (shape.size()!=3 || shape[0]!=1 || shape[1]!=1024 || length<0 || length>shape[2])
            throw Error("Invalid Parakeet output");
        const float* data=encoded[0].GetTensorData<float>();
        State draft=saved;
        int freezeLimit=int(length)-16;
        State safeDouble=saved,safeSingle=saved,fallback=saved,prevState=saved;
        int cDouble=-1,cSingle=-1,cFallback=-1;
        bool prevBlank=false;
        // Keep at least 1.28 s provisional. Prefer freezing inside a >= 2-frame
        // blank gap so subwords are never split and boundary tokens cannot jitter
        // behind consumed on the next window shift.
        for (int t=consumed;t<length;++t) {
            float frame[1024];
            for (int k=0;k<1024;++k) frame[k]=data[k*shape[2]+t];
            size_t beforeLen=draft.text.size();
            predict(draft,frame);
            bool emitted=draft.text.size()>beforeLen;
            if (!final && t+1<=freezeLimit) {
                if (!emitted) {
                    if (prevBlank) { safeDouble=prevState; cDouble=t; }
                    safeSingle=draft; cSingle=t+1;
                }
                if (t+1==freezeLimit) { fallback=draft; cFallback=t+1; }
            } else if (!final && t==freezeLimit && !emitted && prevBlank && cDouble<t) {
                safeDouble=prevState; cDouble=t;
            }
            prevState=draft;
            prevBlank=!emitted;
        }
        if (!final && freezeLimit>consumed) {
            if (cDouble>consumed) { saved=safeDouble; consumed=cDouble; }
            else if (cSingle>consumed && freezeLimit-consumed>=4) { saved=safeSingle; consumed=cSingle; }
            else if (cFallback>consumed && freezeLimit-consumed>=8) { saved=fallback; consumed=cFallback; }
        }
        // Discard only whole encoder frames and preserve the silence timer
        // relative to the new origin. Keep 1.92 s (fast) or 2.56 s of left context.
#ifdef DICTATE_FAST_DESKTOP
        constexpr int maxLeft=24;
#else
        constexpr int maxLeft=32;
#endif
        if (consumed>maxLeft) {
            int drop=(consumed-maxLeft)*frameSamples;
            audio.erase(audio.begin(),audio.begin()+drop);
            lastVoice=std::max(lastVoice-drop,-rate*10);
            consumed=maxLeft;
        }
        auto first=draft.text.find_first_not_of(' ');
        std::string cur=first==std::string::npos ? std::string{} : cleanPhrase(draft.text.substr(first));
        if (cur==lastNewText) ++unchangedDecodes;
        else { lastNewText=cur; unchangedDecodes=0; }
        decodedSamples=audio.size();
        lastText=joinText(prefix,cur);
        completeBytes=complete ? lastText.size() : prefix.size();
        // In a noisy room (where abs > 64 prevents quietSinceVoice), reset the
        // window once the transcript has been frozen for >= 2.5 s with no
        // provisional tail left.
        if (!final && unchangedDecodes>=8 && draft.text==saved.text && !lastText.empty()) {
            resetUtterance(true);
            completeBytes=prefix.size();
        }
        return lastText;
    }
};
