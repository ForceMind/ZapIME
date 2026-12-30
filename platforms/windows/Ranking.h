// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"
#include "../common/zapime.h"
#include <atomic>
#include <algorithm>
#include <string_view>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace zaprank {
using zapipc::Json;

#include "FirstFrame.inc"

// No file access, model initialization or waiting on the scoring worker.
// Inspect only the already eligible prefix. A known collocation wins over
// the fallback, and a repeated lead character protects topic-specific names.
inline size_t firstFrame(const std::vector<std::wstring>& words,size_t count,std::wstring_view context,
                         bool personalLeader=false){
    if(count<2||count>8||count>words.size()||context.size()>32)return 0;
    auto pair=[](std::wstring_view s){return (uint64_t(s[0])<<16)|s[1];};
    for(size_t i=0;i<count;++i)if(words[i].size()!=2)return 0;
    if(context.size()>=2){
        const auto left=pair(context.substr(context.size()-2))<<32;
        for(size_t i=0;i<count;++i)
            if(std::binary_search(std::begin(contexts),std::end(contexts),left|pair(words[i])))return i;
    }
    if(personalLeader||context.find(words.front()[0])!=std::wstring_view::npos)return 0;
    const auto lead=pair(words.front())<<32;
    for(size_t i=1;i<count;++i)
        if(std::binary_search(std::begin(alternatives),std::end(alternatives),lead|pair(words[i])))return i;
    return 0;
}

// Only the final word varies. Score it against the shared decoded prefix,
// leaving the displayed sentences and engine indices intact.
inline bool sentenceTails(const std::vector<std::wstring>& words,size_t count,
                          std::vector<std::wstring>& tails,std::wstring& prefix){
    if(count<2||count>3||count>words.size()||words.front().size()<=2)return false;
    const auto length=words.front().size()-2;
    for(size_t i=0;i<count;++i){
        if(words[i].size()!=length+2||words[i].compare(0,length,words.front(),0,length)!=0)return false;
        auto tail=words[i].substr(length);
        if(!std::all_of(tail.begin(),tail.end(),[](wchar_t c){return c>=0x3400&&c<=0x9fff;}))return false;
        tails.push_back(std::move(tail));
    }
    size_t start=length;
    while(start&&length-start<32&&words[0][start-1]>=0x3400&&words[0][start-1]<=0x9fff)--start;
    prefix=words[0].substr(start,length-start);
    return !prefix.empty();
}

// Only the popup changes order. The engine and TSF keep their original,
// generation-bound indices, including menu commands and partial selections.
struct Order {
    size_t promoted=0;
    size_t original(size_t visible)const{
        if(visible>promoted)return visible;
        return visible==0?promoted:visible-1;
    }
};

inline Json score(const Json &request){
    const auto bytes=request.dump();
    auto b=zapime_windows_rank(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size());
    struct Guard{ZapBuffer b;~Guard(){zapime_buffer_free(b);}} guard{b};
    if(!b.data||!b.len)return nullptr;
    return Json::parse(b.data,b.data+b.len);
}

// A single-use result belongs to one confirmed commit. A late worker can
// finish its own slot but cannot replace the forecast for a newer edit.
struct Forecast {
    HWND editor;
    uint64_t revision;
    size_t fingerprint;
    std::atomic<bool> ready{false};
    std::unordered_map<wchar_t,double> scores;
    Forecast(HWND window,uint64_t settings,const std::string &context)
        :editor(window),revision(settings),fingerprint(std::hash<std::string>{}(context)){}
    void fill(const Json &result){
        if(!result.contains("prediction"))return;
        for(auto &row:result.at("prediction")){
            auto word=zapipc::widen(row.at(0).get<std::string>());
            if(word.size()==1)scores.emplace(word[0],row.at(1).get<double>());
        }
        ready.store(true);
    }
    size_t pick(HWND window,uint64_t settings,const std::string &context,
                const std::vector<std::wstring> &words,size_t count)const{
        if(!ready.load()||window!=editor||revision!=settings||context.empty()||
           fingerprint!=std::hash<std::string>{}(context)||count<2||count>8||count>words.size())return 0;
        size_t best=0;
        double high=-1e9,second=-1e9;
        for(size_t i=0;i<count;++i){
            if(words[i].size()!=1)return 0;
            auto it=scores.find(words[i][0]);
            if(it==scores.end())continue;
            if(it->second>high){second=high;high=it->second;best=i;}
            else second=std::max(second,it->second);
        }
        // Keep the learned order on weak evidence or a near tie.
        return high>-5.0&&high-second>0.45?best:0;
    }
};

// One running job and one replaceable slot. No model work under the mutex.
// Tickets also guard UI messages already enqueued when selection begins.
class Worker {
public:
    using Ticket=std::shared_ptr<std::atomic<bool>>;
    using Publish=std::function<void(Ticket,size_t)>;
private:
    std::mutex mutex;
    std::condition_variable wake;
    Ticket current;
    std::function<void()> next;
    bool stopping=false;
    std::thread thread;
    std::string resources;
    void loop(){
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        // Load weights only when this service first has an eligible ambiguity.
        for(;;){
            std::function<void()> work;
            {
                std::unique_lock<std::mutex> guard(mutex);
                wake.wait(guard,[this]{return stopping||next;});
                if(stopping)return;
                work.swap(next);
            }
            try{work();}catch(...){} // Optional scores never retire the engine.
        }
    }
public:
    void start(std::string path)noexcept{
        resources=std::move(path);
        try{thread=std::thread([this]{loop();});}catch(...){}
    }
    void cancel(){
        if(!current)return;
        current->store(false);
        current.reset();
        std::lock_guard<std::mutex> guard(mutex);
        next=nullptr;
    }
    std::shared_ptr<Forecast> predict(HWND editor,uint64_t revision,std::string context){
        if(!thread.joinable()||!editor||context.empty()||context.size()>96)return {};
        cancel();
        auto result=std::make_shared<Forecast>(editor,revision,context);
        auto job=[this,slot=std::weak_ptr<Forecast>(result),context=std::move(context)]{
            auto live=slot.lock();
            if(live)live->fill(score({{"resources",resources},{"stage","predict"},
                                      {"words",Json::array()},{"context",context}}));
        };
        {std::lock_guard<std::mutex> guard(mutex);next=std::move(job);}
        wake.notify_one();
        return result;
    }
    void submit(Json words,std::string context,Publish publish,size_t initial=0){
        if(!thread.joinable())return;
        cancel();
        current=std::make_shared<std::atomic<bool>>(true);
        auto job=[this,words=std::move(words),context=std::move(context),publish=std::move(publish),live=current,initial]{
            if(!live->load())return;
            Json input={{"resources",resources},{"words",words},{"context",context},{"stage","desktop"}};
            auto result=score(input);
            if(!live->load())return;
            // A complete desktop result already includes keyboard scores.
            if(!result.value("ready",false)){
                input["stage"]="keyboard";
                result=score(input);
            }
            size_t pick=result.value("pick",size_t{0});
            if(live->load()&&result.value("scored",false)&&pick!=initial&&pick<words.size())publish(live,pick);
        };
        {std::lock_guard<std::mutex> guard(mutex);next=std::move(job);}
        wake.notify_one();
    }
    ~Worker(){
        cancel();
        {std::lock_guard<std::mutex> guard(mutex);stopping=true;}
        wake.notify_one();
        if(thread.joinable())thread.join();
    }
};
}
