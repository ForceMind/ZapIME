// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"
#include <deque>
#include <future>
#include <condition_variable>
#include <thread>
#include <mutex>
#include <chrono>
#include <functional>

namespace zaplib {
// One ordered lane per engine service. Never issue SQLite calls from an
// editor, compositor or decoder. Saturation drops optional lookups first.
class LibraryWorker {
    using Work=std::function<void()>;
    std::mutex gate;
    std::condition_variable changed;
    std::deque<Work> jobs;
    bool stopping=false;
    std::thread thread;
    void loop(){
        for(;;){
            Work fn;
            {
                std::unique_lock<std::mutex> hold(gate);
                changed.wait(hold,[this]{return stopping||!jobs.empty();});
                if(stopping&&jobs.empty())return;
                fn=std::move(jobs.front());jobs.pop_front();
            }
            try{fn();}catch(...){}
        }
    }
public:
    LibraryWorker():thread([this]{loop();}){}
    ~LibraryWorker(){
        {std::lock_guard<std::mutex> hold(gate);stopping=true;}
        changed.notify_one();thread.join();
    }
    bool post(Work fn){
        {
            std::lock_guard<std::mutex> hold(gate);
            if(stopping||jobs.size()>=32)return false;
            jobs.push_back(std::move(fn));
        }
        changed.notify_one();return true;
    }
    Json bounded(Json op,int ms=10,const fs::path &expected={}){
        auto promise=std::make_shared<std::promise<Json>>();
        auto result=promise->get_future();
        if(post([op=std::move(op),promise,expected]{promise->set_value(request(op,expected,true));})&&
           result.wait_for(std::chrono::milliseconds(ms))==std::future_status::ready)return result.get();
        return Json{{"error","storage"}};
    }
};
inline std::string normalized(std::string code){
    code.erase(std::remove(code.begin(),code.end(),'\''),code.end());
    if(code.size()>128||code.find_first_not_of("abcdefghijklmnopqrstuvwxyz")!=std::string::npos)return {};
    return code;
}
// Published alongside one engine generation. A partial decoder result must
// always keep its own select operation and its remaining syllables.
struct PersonalRows {
    struct Entry {
        std::string text;
        size_t source;
        bool complete;
        Json record=nullptr;
        bool exact=false;
        bool preferred=false;
        bool single=false;
        int strength=0;
        bool symbol=false;
        bool snippet()const{return record.is_object()&&record.value("kind","")=="snippet";}
        bool customizable()const{return complete&&!symbol&&!snippet();}
    };
    std::vector<Entry> entries;
    std::string code;
    fs::path profile;
    uint64_t revision=0;
    bool available=false;
    size_t sentenceCount=0;
    Json singles;
    std::vector<unsigned> flags()const{
        std::vector<unsigned> out;
        if(available)for(auto &entry:entries){
            unsigned bits=entry.customizable()?4u:0u;
            if(!entry.record.is_null()){
                if(entry.record.at("pinned").get<bool>())bits|=1;
                if(entry.record.at("learned").get<bool>())bits|=2;
            }
            out.push_back(bits);
        }
        return out;
    }
    size_t rankablePrefix()const{
        size_t count=0;
        for(auto &entry:entries){
            if(entry.source==SIZE_MAX||!entry.complete||entry.preferred)break;
            if(sentenceCount){
                if(count>=sentenceCount||entry.source!=count)break;
            }else if(entries.front().single){
                if(!entry.single)break;
            }else if(!entry.exact)break;
            ++count;
        }
        return count;
    }
    void initialize(Json &state){
        entries.clear();available=false;profile.clear();
        code=normalized(state.value("code",""));
        auto &words=state.at("candidates");
        singles=state.contains("singles")?std::move(state.at("singles")):Json(nullptr);
        state.erase("singles");
        sentenceCount=state.value("sentence_count",size_t{0});
        state.erase("sentence_count");
        if(sentenceCount<2||sentenceCount>3||sentenceCount>words.size())sentenceCount=0;
        for(size_t i=0;i<words.size();++i){
            const bool full=state.contains("complete")&&i<state.at("complete").size()&&
                            state.at("complete").at(i).get<bool>();
            const bool exact=state.contains("exact")&&state.at("exact").is_array()&&
                             i<state.at("exact").size()&&state.at("exact")[i].is_boolean()&&
                             state.at("exact")[i].get<bool>();
            entries.push_back({words[i].get<std::string>(),i,full,nullptr,exact});
            entries.back().single=full&&singles.contains(entries.back().text);
        }
        state.erase("exact");
    }
    void applyLookup(Json &state,const Json &result){
        if(result.contains("error"))return;
        profile=fs::u8path(result.value("_profile",""));
        available=!profile.empty();if(!available)return;
        revision=result.at("version").get<uint64_t>();
        std::vector<Entry> priority,recent;
        for(auto &row:result.at("rows")){
            auto value=row.at("text").get<std::string>();
            auto found=std::find_if(entries.begin(),entries.end(),[&](const Entry &e){return e.text==value;});
            const bool explicitPreference=row.at("pinned").get<bool>()||!row.at("learned").get<bool>();
            const bool learnedPreference=found!=entries.end()&&found->complete&&found->exact&&
                                         row.value("learning_priority",0)>0;
            const bool promote=explicitPreference||learnedPreference;
            if(found!=entries.end()&&!promote){
                if(found->complete)found->record=row;
                continue;
            }
            Entry entry{value,SIZE_MAX,true,row,false,promote};
            if(found!=entries.end()){
                if(found->complete){entry.source=found->source;entry.exact=found->exact;}
                entries.erase(found);
            }
            if(promote)priority.push_back(std::move(entry));
            else recent.push_back(std::move(entry));
        }
        // Single characters can move only within existing single-character
        // slots. Never outrank manual entries or materialize an absent word.
        if(result.contains("single_scores")&&!result.at("single_scores").empty()){
            auto &scores=result.at("single_scores");
            for(size_t i=0;i<entries.size();++i){
                auto &e=entries[i];
                if(!e.single)continue;
                int score=scores.value(e.text,0);
                if(!score)continue;
                // Confirmed direct choices win ties over transferred evidence.
                bool direct=!e.record.is_null()&&e.record.value("learning_priority",0)>0;
                e.strength=score*2+(direct?1:0);
                size_t step=score>=3?i:static_cast<size_t>(score);
                for(size_t j=i;j&&step&&entries[j-1].single&&entries[j-1].strength<entries[j].strength;--j,--step)
                    std::swap(entries[j-1],entries[j]);
            }
        }
        entries.insert(entries.begin()+std::min<size_t>(5,entries.size()),recent.begin(),recent.end());
        entries.insert(entries.begin(),priority.begin(),priority.end());
        publish(state);
    }
    void publish(Json &state){
        if(entries.size()>40)entries.resize(40);
        auto &words=state.at("candidates");
        words=Json::array();state.erase("complete");
        for(auto &entry:entries)words.push_back(entry.text);
    }
    void project(Json &state,bool enabled,LibraryWorker &worker){
        initialize(state);
        if(enabled&&!code.empty()){
            Json lookup={{"op","lookup"},{"code",code}};
            if(!singles.empty())lookup["singles"]=std::move(singles);
            applyLookup(state,worker.bounded(std::move(lookup)));
        }
        // Exact raw spelling only. Keep the leading words and the original
        // decoder indices, even when a private session has no library.
        if(code!="you"||state.at("code")!="you")return;
        size_t slot=std::min<size_t>(3,entries.size());
        for(auto text:{u8"\U0001F449",u8"\u2192"}){
            auto found=std::find_if(entries.begin(),entries.end(),[&](const Entry &e){return e.text==text;});
            if(found!=entries.end()){
                if(static_cast<size_t>(found-entries.begin())<slot||!found->record.is_null())continue;
                entries.erase(found);
            }
            Entry entry{text,SIZE_MAX,true};
            entry.symbol=true;
            entries.insert(entries.begin()+slot++,std::move(entry));
        }
        publish(state);
    }
    Json change(const std::string &action,size_t index)const{
        if(!available||index>=entries.size())return nullptr;
        auto &entry=entries[index];
        if(entry.symbol||entry.snippet())return nullptr;
        if(action=="delete"&&!entry.record.is_null()&&entry.record.at("learned").get<bool>())
            return {{"op","delete"},{"id",entry.record.at("id")},{"rev",entry.record.at("rev")}};
        if((action=="pin"||action=="unpin")&&entry.complete)
            return {{"op","candidate"},{"code",code},{"text",entry.text},{"pinned",action=="pin"},{"version",revision}};
        return nullptr;
    }
};
}
