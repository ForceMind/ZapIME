// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Settings.h"
#include "TypingJournal.h"
#include <mutex>
#include <thread>

namespace zapset {
// One watcher per active input service. Only the short snapshot copy is locked.
// The watcher outlives all accesses to the shared channel, not its mapping.
class Monitor {
    zapipc::Channel &channel;
    Handle stop{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    std::mutex lock;
    Settings current;
    bool settingsValid=false;
    std::string source;
    std::thread watcher;
    HANDLE changed=INVALID_HANDLE_VALUE;
    void refresh(){
        auto result=load();
        const auto journal=result.contains("error")?0:zapjournal::routing(source);
        std::lock_guard<std::mutex> guard(lock);
        settingsValid=!result.contains("error");
        if(!settingsValid)current.learning=false;
        else current=result.get<Settings>();
        InterlockedExchange64(&channel.routing,routing(current)|journal);
        if(updated)SetEvent(updated.h);
    }
    void watch(){
        for(;;){
            HANDLE events[]={stop.h,changed};
            bool watching=changed!=INVALID_HANDLE_VALUE;
            DWORD rc=WaitForMultipleObjects(watching?2:1,events,FALSE,1200);
            if(rc==WAIT_OBJECT_0||rc==WAIT_FAILED)return;
            if(rc==WAIT_TIMEOUT&&watching){
                const auto journal=zapjournal::routing(source);
                std::lock_guard<std::mutex> guard(lock);
                InterlockedExchange64(&channel.routing,routing(current)|(settingsValid?journal:0));
                continue;
            }
            if(watching&&!FindNextChangeNotification(changed)){
                FindCloseChangeNotification(changed);changed=INVALID_HANDLE_VALUE;
            }
            refresh();
        }
    }
public:
    Handle updated{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    explicit Monitor(zapipc::Channel &frame):channel(frame){
        source=zapjournal::application(frame.owner);
        try{
            changed=FindFirstChangeNotificationW(directory().c_str(),FALSE,FILE_NOTIFY_CHANGE_FILE_NAME);
        }catch(...){}
        refresh();
        if(stop)watcher=std::thread([this]{watch();});
    }
    ~Monitor(){
        if(stop)SetEvent(stop.h);
        if(watcher.joinable())watcher.join();
        if(changed!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(changed);
    }
    Settings snapshot(){
        std::lock_guard<std::mutex> guard(lock);
        return current;
    }
    const std::string& application()const{return source;}
    LONG64 journal(){return InterlockedCompareExchange64(&channel.routing,0,0);}
};
}
