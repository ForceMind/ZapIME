// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Settings.h"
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
    std::thread watcher;
    HANDLE changed=INVALID_HANDLE_VALUE;
    void refresh(){
        auto result=load();
        std::lock_guard<std::mutex> guard(lock);
        if(result.contains("error"))current.learning=false;
        else current=result.get<Settings>();
        InterlockedExchange64(&channel.routing,routing(current));
        if(updated)SetEvent(updated.h);
    }
    void watch(){
        for(;;){
            HANDLE events[]={stop.h,changed};
            bool watching=changed!=INVALID_HANDLE_VALUE;
            DWORD rc=WaitForMultipleObjects(watching?2:1,events,FALSE,watching?INFINITE:1500);
            if(rc==WAIT_OBJECT_0||rc==WAIT_FAILED)return;
            if(watching&&!FindNextChangeNotification(changed)){
                FindCloseChangeNotification(changed);changed=INVALID_HANDLE_VALUE;
            }
            refresh();
        }
    }
public:
    Handle updated{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    explicit Monitor(zapipc::Channel &frame):channel(frame){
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
};
}
