// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"
#include "../common/zapime.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace zaprank {
using zapipc::Json;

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
    void submit(Json words,std::string context,Publish publish){
        if(!thread.joinable())return;
        cancel();
        current=std::make_shared<std::atomic<bool>>(true);
        auto job=[this,words=std::move(words),context=std::move(context),publish=std::move(publish),live=current]{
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
            if(live->load()&&result.value("ready",false)&&pick&&pick<words.size())publish(live,pick);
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
