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
#include <iterator>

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
        int evidence=0;
        std::string reading;
        bool snippet()const{return record.is_object()&&record.value("kind","")=="snippet";}
        bool trial()const{return record.is_object()&&record.value("local",false)&&record.value("kind","")=="word";}
        bool customizable()const{return complete&&!symbol&&!snippet();}
    };
    std::vector<Entry> entries;
    std::string code;
    fs::path profile;
    uint64_t revision=0;
    bool available=false;
    size_t sentenceCount=0;
    Json singles;
    bool mixed=false,adaptive=true;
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
    size_t rankablePrefix(bool contextual=false)const{
        size_t count=0;
        for(auto &entry:entries){
            if(entry.source==SIZE_MAX||!entry.complete||
               (entry.preferred&&!(contextual&&entry.evidence)))break;
            if(sentenceCount){
                if(count>=sentenceCount||entry.source>=sentenceCount)break;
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
        mixed=state.value("mixed",false);
        state.erase("mixed");
        auto readings=state.contains("readings")?std::move(state.at("readings")):Json::object();
        state.erase("readings");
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
            auto &entry=entries.back();
            entry.single=full&&singles.contains(entry.text);
            if(readings.contains(entry.text))entry.reading=readings.at(entry.text).get<std::string>();
        }
        state.erase("exact");
    }
    void applyLookup(Json &state,const Json &result){
        if(result.contains("error"))return;
        profile=fs::u8path(result.value("_profile",""));
        available=!profile.empty();if(!available)return;
        revision=result.at("version").get<uint64_t>();
        std::vector<Entry> priority,recent;
        auto merge=[&](const Json &row,bool related){
            const auto value=row.at("text").get<std::string>();
            auto matches=[&](const Entry &e){return e.text==value;};
            if(std::any_of(priority.begin(),priority.end(),matches))return;
            auto found=std::find_if(entries.begin(),entries.end(),matches);
            const bool manual=!related&&(row.at("pinned").get<bool>()||!row.at("learned").get<bool>());
            if(manual){
                Entry entry{value,SIZE_MAX,true,row,false,true};
                if(found!=entries.end()){
                    if(found->complete){entry.source=found->source;entry.exact=found->exact;}
                    entries.erase(found);
                }
                priority.push_back(std::move(entry));
                return;
            }
            if(found!=entries.end()&&!found->complete)return;
            const int score=row.value("strength",row.value("learning_priority",0));
            if(found==entries.end()){
                if(adaptive&&score>=3&&row.value("recalled",false)){
                    if(std::any_of(recent.begin(),recent.end(),matches))return;
                    // A learned combination absent from the decoder uses the
                    // normal ID/revision check before any direct insertion.
                    entries.push_back({value,SIZE_MAX,true,row});
                    found=std::prev(entries.end());
                    found->reading=row.at("spelling").get<std::string>();
                }else{
                    if(!related)recent.push_back({value,SIZE_MAX,true,row});
                    return;
                }
            }
            if(!related||score>found->evidence)found->record=row;
            if(adaptive&&!found->single&&(found->exact||!found->reading.empty())&&score>found->evidence){
                found->evidence=score;
                found->preferred=score>=3;
            }
        };
        for(const auto &row:result.at("rows"))merge(row,false);
        if(adaptive&&result.contains("related"))
            for(const auto &row:result.at("related"))merge(row,true);
        // A single choice buys one place. Established preferences can reach
        // the front but never pass a stronger preference or a manual entry.
        for(size_t i=1;i<entries.size();++i){
            const int strength=entries[i].evidence;
            if(!strength)continue;
            size_t step=strength>=3?i:static_cast<size_t>(strength);
            for(size_t j=i;j&&step&&entries[j-1].evidence<strength;--j,--step)
                std::swap(entries[j-1],entries[j]);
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
        // Exact, provisional combinations have no ranking evidence yet. Keep
        // the normal first answer and every established preference ahead.
        if(adaptive&&result.contains("trials")&&(!entries.empty()||!priority.empty())){
            size_t slot=entries.empty()?0:1;
            while(slot<entries.size()&&entries[slot].preferred)++slot;
            for(const auto &row:result.at("trials")){
                const auto value=row.at("text").get<std::string>();
                auto matches=[&](const Entry &e){return e.text==value;};
                if(row.at("code")!=code||std::any_of(priority.begin(),priority.end(),matches)||
                   std::any_of(entries.begin(),entries.end(),matches))continue;
                Entry trial{value,SIZE_MAX,true,row};
                trial.reading=row.at("spelling").get<std::string>();
                entries.insert(entries.begin()+slot++,std::move(trial));
            }
        }
        entries.insert(entries.begin(),priority.begin(),priority.end());
        publish(state);
    }
    void publish(Json &state){
        if(entries.size()>40)entries.resize(40);
        auto &words=state.at("candidates");
        words=Json::array();state.erase("complete");
        for(auto &entry:entries)words.push_back(entry.text);
    }
    void project(Json &state,bool enabled,LibraryWorker &worker,bool learning=true){
        initialize(state);
        adaptive=learning;
        if(enabled&&!code.empty()){
            Json lookup={{"op","lookup"},{"code",code}};
            if(learning&&!singles.empty())lookup["singles"]=singles;
            if(learning&&code.size()>=2)lookup["trials"]=true;
            if(learning&&mixed&&code.size()>=2){
                Json readings=Json::object();
                for(const auto &entry:entries)
                    if(entry.complete&&!entry.reading.empty())readings[entry.text]=entry.reading;
                lookup["mixed"]=true;
                lookup["readings"]=std::move(readings);
            }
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
        if((action=="pin"||action=="unpin")&&entry.complete){
            auto target=entry.record.is_object()?entry.record.value("code",code):code;
            Json op={{"op","candidate"},{"code",target},{"text",entry.text},{"pinned",action=="pin"},{"version",revision}};
            if(entry.trial()){
                op["id"]=entry.record.at("id");op["rev"]=entry.record.at("rev");
            }
            return op;
        }
        return nullptr;
    }
};

// A partial selection is provisional. Only the final TSF acknowledgement
// can turn consecutive pieces of one composition into a learned phrase.
struct SelectionChain {
    std::string text,reading,remaining;
    bool includesSingle=false;
    fs::path profile;
    uint64_t settings=0;
    bool continues(const PersonalRows &rows,uint64_t revision)const{
        return !text.empty()&&remaining==rows.code&&profile==rows.profile&&settings==revision;
    }
    void append(const PersonalRows &rows,const PersonalRows::Entry &piece,
                const Json &result,uint64_t revision){
        if(!continues(rows,revision))*this={};
        auto key=piece.reading;
        key.erase(std::remove(key.begin(),key.end(),' '),key.end());
        auto suffix=normalized(result.value("code",""));
        if(key.empty()||suffix.empty()||key+suffix!=rows.code||result.at("commit")!=piece.text||
           reading.size()+1+piece.reading.size()>128||text.size()+piece.text.size()>96){
            *this={};return;
        }
        text+=piece.text;
        includesSingle|=piece.reading.find(' ')==std::string::npos;
        if(!reading.empty())reading+=' ';
        reading+=piece.reading;
        remaining=std::move(suffix);profile=rows.profile;settings=revision;
    }
    bool combine(Json &ack,const std::string &context)const{
        if(text.empty()||(!ack.value("whole",false)&&!ack.value("literalSingle",false))||
           ack.value("trial",false)||ack.value("_profile","")!=profile.u8string())return false;
        auto combined=text+ack.at("text").get<std::string>();
        auto tail=ack.at("code").get<std::string>();
        auto spelling=reading+" "+tail;
        tail.erase(std::remove(tail.begin(),tail.end(),' '),tail.end());
        if((includesSingle||ack.value("literalSingle",false))&&tail!=remaining)return false;
        if(spelling.size()>128||context.size()<combined.size()||
           context.compare(context.size()-combined.size(),combined.size(),combined)!=0)return false;
        ack["text"]=combined;ack["code"]=spelling;ack["exact"]=false;ack["whole"]=true;
        if(tail==remaining)ack["trial"]=true;
        return true;
    }
};
}
