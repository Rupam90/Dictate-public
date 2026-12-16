#pragma once
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>

// Match whole English phrases only. Keep punctuation, repeated words and
// unrelated uses of "moon sign", "dining" and "rave" intact.
inline std::string cleanPhrase(std::string line) {
    struct Rule { std::string_view heard, written; };
    // Keep matches within the current word plus the two held-back words.
    static constexpr Rule rules[]={
        {"moon sign tiny","Moonshine Tiny"},
        {"moon sign dining","Moonshine Tiny"},
        {"moon sign streaming","Moonshine streaming"},
        {"moon sign model","Moonshine model"},
        {"moonchine tiny","Moonshine Tiny"},
        {"moonshine tiny","Moonshine Tiny"},
        {"moonshine dining","Moonshine Tiny"},
        {"moonshine model","Moonshine model"},
        {"moonshine streaming","Moonshine streaming"},
        {"git div","git diff"},
        {"rave file","wave file"},
        {"rave form","waveform"}
    };
    for (size_t i=0;i<line.size();) {
        for (auto [heard,written]:rules) {
            const auto end=i+heard.size();
            if (end>line.size() || _strnicmp(line.data()+i,heard.data(),heard.size())) continue;
            if (end<line.size() && line[end]!=' ' &&
                (!std::strchr(".,!?;:",line[end]) || (end+1<line.size() && line[end+1]!=' '))) continue;
            bool capital=line[i]>='A' && line[i]<='Z' && written!="git diff";
            line.replace(i,heard.size(),written);
            if (capital) line[i]=char(std::toupper(static_cast<unsigned char>(line[i])));
            i+=written.size();
            break;
        }
        auto space=line.find(' ',i);
        if (space==std::string::npos) break;
        i=space+1;
    }
    return line;
}
