#pragma once
#include <sstream>

// Snapshots contain the whole utterance. Only advance after the target
// accepts a chunk. The destination is never read, selected, or backspaced.
class ProgressiveText {
    using Words=std::vector<std::wstring>;
    Words previous,reference;
    size_t previousCommon=0;
    size_t committed=0;
    int lastSent=0;
    const int interval;

    static Words split(const std::wstring& text) {
        std::wistringstream stream(text);
        Words words;
        for (std::wstring word;stream>>word;) words.push_back(std::move(word));
        return words;
    }
    static std::wstring key(std::wstring word) {
        while (word.size()>1 && wcschr(L".,!?;:",word.back())) word.pop_back();
        for (auto& ch:word) ch=wchar_t(std::towlower(ch));
        return word;
    }
    // If an old word changes, align the last committed boundary to the new
    // wording. A straight word count would repeat or omit the following word
    // when e.g. "Git Hub" becomes "GitHub". Only compare the changed span.
    size_t boundary(const Words& now) const {
        size_t start=0;
        while (start<committed && start<now.size() &&
               (reference[start]==now[start] || key(reference[start])==key(now[start]))) ++start;
        if (start==committed || start==now.size()) return start;
        // Handle a word split exactly at the boundary before scoring edits.
        if (start+1==committed && start+1<now.size() &&
            key(reference[start])==key(now[start])+key(now[start+1])) return start+2;
        if (start+2==committed &&
            key(reference[start])+key(reference[start+1])==key(now[start])) return start+1;
        const auto rows=committed-start;
        const auto cols=std::min(now.size()-start,rows+8);
        std::vector<std::wstring> keys;
        for (size_t j=0;j<cols;++j) keys.push_back(key(now[start+j]));
        std::vector<int> cost(cols+1);
        for (size_t j=0;j<=cols;++j) cost[j]=int(j);
        for (size_t i=1;i<=rows;++i) {
            auto word=key(reference[start+i-1]);
            int diagonal=cost[0]++;
            for (size_t j=1;j<=cols;++j) {
                const int old=cost[j];
                cost[j]=std::min({old+1,cost[j-1]+1,diagonal+int(word!=keys[j-1])});
                diagonal=old;
            }
        }
        size_t best=0;
        int bestScore=INT_MAX;
        for (size_t j=0;j<=cols;++j) {
            int score=cost[j]*4;
            // The first uncommitted word breaks ties on splits and merges.
            if (committed<reference.size() && j<cols &&
                keys[j]==key(reference[committed])) score-=3;
            if (j && keys[j-1]==key(reference[committed-1])) score-=2;
            if (j==rows) --score;
            if (score<bestScore) { bestScore=score; best=j; }
        }
        return start+best;
    }
public:
    explicit ProgressiveText(bool terminal):interval((terminal?3:2)*updateSamples) {}
    bool hasText() const { return committed!=0; }

    // emit returns false when the caller needs to defer delivery, e.g. while
    // a modifier is held. Finalization always bypasses the rate limit.
    template<class Emit>
    void update(const std::string& snapshot,size_t completeBytes,int samples,bool final,Emit emit) {
        if (snapshot.empty()) { previous.clear(); previousCommon=0; return; }
        auto now=split(input::singleLine(wide(snapshot)));
        size_t end=now.size();
        if (!final) {
            size_t common=0;
            while (common<now.size() && common<previous.size() &&
                   previous[common]==now[common]) ++common;
            // Adjacent polls can return a duplicate guess before the decoder
            // revises it. Require three matches for unfinished words.
            size_t safe=std::min(previousCommon,now.size()>2 ? now.size()-2 : size_t(0));
            previousCommon=common;
            if (completeBytes) {
                size_t complete=completeBytes==snapshot.size()?now.size():
                    split(input::singleLine(wide(snapshot.substr(0,completeBytes)))).size();
                safe=std::max(safe,complete);
            }
            end=std::min(safe,common);
            previous=now;
            if (!end || samples-lastSent<interval) return;
        }
        size_t begin=boundary(now);
        if (begin>end || !end) return;
        std::wstring delta;
        // Punctuation may settle after a word was typed. Only add a missing
        // suffix, never replace characters the user may have changed.
        if (committed && begin) {
            const auto& old=reference[committed-1];
            const auto& next=now[begin-1];
            if (next.size()>old.size() && next.compare(0,old.size(),old)==0 &&
                next.find_first_not_of(L".,!?;:",old.size())==std::wstring::npos)
                delta=next.substr(old.size());
        }
        for (size_t i=begin;i<end;++i) {
            if (committed || i>begin) delta+=L' ';
            delta+=now[i];
        }
        if (delta.empty() || !emit(delta)) return;
        committed=end;
        reference=std::move(now);
        lastSent=samples;
    }
};
