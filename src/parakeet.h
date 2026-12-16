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
        }
        options.AddConfigEntry("session.intra_op.allow_spinning","0");
        return Ort::Session(env,(fs::path(modelDir)/file).c_str(),options);
    }
    Ort::Session encoder=load("ready.onnx",4,true);
    Ort::Session decoder=load("decoder_joint.int8.onnx",1);
    MelFeatures mel;
    std::array<std::string,blank> pieces;
    // Only retain the encoder's left context and provisional tail.
    std::vector<float> audio;
    int lastVoice=0,consumed=0;
    size_t decodedSamples=0;
    std::string lastText;
    float previous=0;
    State saved;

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
        for (int i=0;i<n;++i) {
            float value=samples[i]/32768.f;
            // Bound silence before the first word, and skip sustained quiet
            // after a pause. Keep one second for punctuation and context.
            if (std::abs(int(samples[i]))<=64 && int(audio.size())-lastVoice>=rate) continue;
            audio.push_back(value-0.97f*previous);
            previous=value;
            if (std::abs(int(samples[i]))>64) lastVoice=int(audio.size());
        }
    }
    std::string decode(bool final,size_t& completeBytes) {
        completeBytes=0;
        if (!lastVoice || audio.size()<1600) return {};
        bool complete=final || int(audio.size())-lastVoice>rate/2;
        if (decodedSamples==audio.size()) {
            if (complete) completeBytes=lastText.size();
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
        // Keep 1.28 s provisional. Later windows can revise these tokens;
        // older frames are represented by the cached recurrent state.
        for (int t=consumed;t<length;++t) {
            float frame[1024];
            for (int k=0;k<1024;++k) frame[k]=data[k*shape[2]+t];
            predict(draft,frame);
            if (!final && t+1==length-16) {
                saved=draft;
                consumed=t+1;
            }
        }
        // Discard only whole encoder frames. Keep 2.56 s of left context
        // and preserve the silence timer relative to the new origin.
        if (consumed>32) {
            int drop=(consumed-32)*frameSamples;
            audio.erase(audio.begin(),audio.begin()+drop);
            lastVoice-=drop;
            consumed=32;
        }
        auto first=draft.text.find_first_not_of(' ');
        decodedSamples=audio.size();
        lastText=first==std::string::npos ? std::string{} : cleanPhrase(draft.text.substr(first));
        if (complete) completeBytes=lastText.size();
        return lastText;
    }
};
