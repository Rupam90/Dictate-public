#pragma once
#include <cwctype>
#include <sstream>

// Snapshots contain the whole utterance. Only advance after the target
// accepts a chunk. The destination is never read, selected, or backspaced.
class ProgressiveText {
    using Words=std::vector<std::wstring>;
    Words previous,reference;
    std::vector<int> exactRun,keyRun,firstExact,firstKey;
    size_t committed=0;
    int lastSent=0;
    size_t pendingEnd=0;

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
    static bool hasHeldPeriod(const std::wstring& word) {
        return word.size()>1 && word.back()==L'.' && word[word.size()-2]!=L'.' &&
            !(word.size()>=4 && word[word.size()-3]==L'.' && std::iswalpha(word[word.size()-2]));
    }
    static bool startsSentence(const std::wstring& word) {
        for (wchar_t ch:word) {
            if (std::iswalpha(ch)) return std::iswupper(ch)!=0;
            if (std::iswdigit(ch)) return false;
        }
        return false;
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
    bool hasText() const { return committed!=0; }

    // emit returns false when the caller needs to defer delivery, e.g. while
    // a modifier is held. Finalization and pause flushes bypass the rate limit.
    template<class Emit>
    void update(const std::string& snapshot,size_t completeBytes,int samples,bool final,Emit emit) {
        pendingEnd=0;
        if (snapshot.empty()) {
            previous.clear(); exactRun.clear(); keyRun.clear();
            firstExact.clear(); firstKey.clear();
            return;
        }
        auto now=split(input::singleLine(wide(snapshot)));
        size_t end=now.size();
        if (!final) {
            size_t begin=boundary(now);
            size_t prevBegin=previous.empty()?0:boundary(previous);
            std::vector<int> nextExact(now.size(),1),nextKey(now.size(),1);
            std::vector<int> nextFirstExact(now.size(),samples),nextFirstKey(now.size(),samples);
            // Match uncommitted words from the committed boundary so retroactive
            // punctuation changes on already-typed words never stall new output.
            for (size_t k=0;begin+k<now.size() && prevBegin+k<previous.size();++k) {
                const auto& prevWord=previous[prevBegin+k];
                const auto& curWord=now[begin+k];
                if (prevWord==curWord) {
                    nextExact[begin+k]=exactRun[prevBegin+k]+1;
                    nextKey[begin+k]=keyRun[prevBegin+k]+1;
                    nextFirstExact[begin+k]=firstExact[prevBegin+k];
                    nextFirstKey[begin+k]=firstKey[prevBegin+k];
                } else if (key(prevWord)==key(curWord)) {
                    nextExact[begin+k]=1;
                    nextKey[begin+k]=keyRun[prevBegin+k]+1;
                    nextFirstKey[begin+k]=firstKey[prevBegin+k];
                } else {
                    break;
                }
            }
            size_t complete=0;
            bool fullComplete=completeBytes && completeBytes==snapshot.size();
            if (completeBytes) {
                complete=fullComplete ? now.size() :
                    split(input::singleLine(wide(snapshot.substr(0,completeBytes)))).size();
            }
            // Hold back two unfinished words for multi-word phrase rules.
            // Require three polls on fast cadences (192/256/320 ms) or two polls
            // spanning at least 384 ms on slower cadences.
            constexpr int stableSpan=6*chunk;
            // If the entire uncommitted tail is 100% unchanged across at least
            // 3 consecutive decodes spanning >= 768 ms (Lite) or 960 ms (no new
            // words arriving), the speaker has paused even in a noisy room.
#ifdef DICTATE_LITE
            constexpr int frozenSpan=12*chunk;
#else
            constexpr int frozenSpan=15*chunk;
#endif
            bool tailFrozen=begin<now.size() &&
                (now.size()-begin)==(previous.size()-prevBegin) &&
                nextExact.back()>=3 && samples-nextFirstExact.back()>=frozenSpan;
            for (size_t i=begin;tailFrozen && i<now.size();++i)
                if (nextExact[i]<3) tailFrozen=false;
            size_t limit=tailFrozen ? now.size() :
                std::max(now.size()>2 ? now.size()-2 : size_t(0),complete);
            end=begin;
            while (end<limit) {
                bool ready=(end<complete || tailFrozen)
                    ? nextExact[end]>=2
                    : (nextExact[end]>=3 ||
                       (nextExact[end]>=2 && samples-nextFirstExact[end]>=stableSpan) ||
                       (nextExact[end]>=2 && (nextKey[end]>=3 || samples-nextFirstKey[end]>=stableSpan)));
                if (!ready) break;
                ++end;
            }
            bool tailPunct=begin>0 && prevBegin>0 && previous[prevBegin-1]==now[begin-1];
            previous=now;
            exactRun=std::move(nextExact);
            keyRun=std::move(nextKey);
            firstExact=std::move(nextFirstExact);
            firstKey=std::move(nextFirstKey);
            // Keep pause flushes atomic: if the final word just appeared for
            // the first time, hold the pause batch until all tail words match.
            if (fullComplete && end<now.size()) return;
            if ((end<=begin && !tailPunct) || (!(fullComplete || tailFrozen) && samples-lastSent<liveInterval)) return;
        }
        send(now,end,samples,emit,final);
    }
    // Retry only the prefix already verified by distinct recognition updates.
    // A newer snapshot supersedes it. Polling must never count as a match.
    template<class Emit>
    void retry(int samples,Emit emit) {
        if (pendingEnd) send(previous,pendingEnd,samples,emit,false);
    }
private:
    template<class Emit>
    void send(const Words& now,size_t end,int samples,Emit emit,bool final) {
        pendingEnd=0;
        size_t begin=boundary(now);
        if (begin>end || !end) return;
        std::wstring delta;
        // Punctuation may settle after a word was typed. Only add a missing
        // suffix, never replace characters the user may have changed.
        if (committed && begin) {
            const auto& old=reference[committed-1];
            const auto& next=now[begin-1];
            if (next.size()>old.size() && next.compare(0,old.size(),old)==0 &&
                next.find_first_not_of(L".,!?;:",old.size())==std::wstring::npos) {
                auto suffix=next.substr(old.size());
                bool heldDot=suffix==L"." && hasHeldPeriod(next);
                if (!heldDot || (end>begin ? startsSentence(now[begin]) : final))
                    delta=std::move(suffix);
            }
        }
        bool holdLast=!final && end>begin && hasHeldPeriod(now[end-1]);
        for (size_t i=begin;i<end;++i) {
            if (committed || i>begin) delta+=L' ';
            if (holdLast && i+1==end) delta.append(now[i],0,now[i].size()-1);
            else delta+=now[i];
        }
        if (delta.empty()) return;
        if (!emit(delta)) { pendingEnd=end; return; }
        committed=end;
        reference=now;
        if (holdLast) reference[end-1].pop_back();
        lastSent=samples;
    }
};
