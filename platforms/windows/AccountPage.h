// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"
#include <array>

namespace zapaccountui {
using zaplib::Json;

enum class Page { login=1, home, waiting, devices, conflict, recovery, copies };
inline constexpr const char *scopes[]={"words","phrases","favorites"};
inline constexpr const wchar_t *scopeNames[]={L"手动个人词",L"常用短语",L"收藏"};

inline int statusCode(const std::string &status){
    static const char *values[]={"reading","unconfigured","signedOut","waiting","local","syncing",
        "synced","offline","expired","revoked","recovery","conflict","error","paused"};
    for(size_t i=0;i<std::size(values);++i)if(status==values[i])return static_cast<int>(i)+1;
    return 13;
}

struct View {
    Json snapshot=Json::object();
    Page page=Page::login;
    std::array<bool,3> selection{false,false,false};
    std::string choice="both";
    std::string dismissedConflict;
    bool deferredRecovery=false,known=false;

    std::string state()const{return known?snapshot.value("status","error"):"reading";}
    bool signedIn()const{
        const auto s=state();
        return !snapshot.value("account","").empty()&&s!="signedOut"&&s!="expired"&&s!="revoked"&&s!="unconfigured";
    }
    bool enabled(size_t i)const{return signedIn()?snapshot.value(scopes[i],false):selection[i];}
    bool any()const{return enabled(0)||enabled(1)||enabled(2);}
    Json conflict()const{return snapshot.value("conflict",Json(nullptr));}
    Json devices()const{return snapshot.value("devices",Json::array());}
    Json copies()const{return snapshot.value("copies",Json::array());}
    std::string conflictKey()const{
        auto c=conflict();return c.is_object()?c.value("id","")+"/"+c.value("version",""):std::string{};
    }
    bool keepBoth()const{
        auto c=conflict();return c.is_object()&&!c.value("localDeleted",false)&&!c.value("remoteDeleted",false);
    }
    void read(Json result){
        if(!result.is_object()||!result.contains("status")||!result["status"].is_string()){
            // A failed IPC status read keeps the last locally known account, scopes and drafts.
            result=snapshot;
            result["status"]="error";
            result["message"]="无法读取账户状态，请重试。";
        }
        const auto oldKey=conflictKey();
        const auto previous=state();
        if(result.value("status","")=="error"&&!result.contains("account")&&signedIn()){
            auto merged=snapshot;
            merged["status"]="error";
            merged["message"]=result.value("message","");
            result=std::move(merged);
        }
        if(result.value("status","")=="expired"||result.value("status","")=="revoked"){
            for(size_t i=0;i<selection.size();++i)selection[i]=result.value(scopes[i],enabled(i));
        }
        snapshot=std::move(result);known=true;
        auto next=state();
        const auto key=conflictKey();
        if(key!=oldKey){choice=keepBoth()?"both":"";dismissedConflict.clear();}
        if(next!="recovery"&&next!="paused")deferredRecovery=false;
        if(next=="waiting"){page=Page::waiting;return;}
        if(!signedIn()){page=Page::login;return;}
        if(next=="recovery"&&!deferredRecovery){page=Page::recovery;return;}
        if(next=="conflict"&&!key.empty()&&dismissedConflict!=key&&page!=Page::copies){
            page=Page::conflict;return;
        }
        if(page==Page::login||page==Page::waiting||
           (page==Page::conflict&&(key.empty()||next!="conflict"))||
           (page==Page::recovery&&next!="recovery"&&next!="paused")||
           (page==Page::copies&&copies().empty()))page=Page::home;
        if((previous=="expired"||previous=="revoked")&&signedIn())page=Page::home;
    }
    void back(){
        if(page==Page::conflict)dismissedConflict=conflictKey();
        if(page==Page::recovery)deferredRecovery=true;
        page=Page::home;
    }
    void review(){
        if(state()=="recovery"||state()=="paused"){deferredRecovery=false;page=Page::recovery;}
        else if(conflict().is_object()){dismissedConflict.clear();page=Page::conflict;}
    }
    Json login(bool only)const{
        Json request={{"op","login"},{"only",only}};
        for(size_t i=0;i<selection.size();++i)request[scopes[i]]=!only&&selection[i];
        return request;
    }
    Json changeScope(size_t i)const{
        Json request={{"op","scopes"}};
        for(size_t n=0;n<selection.size();++n)request[scopes[n]]=n==i?!enabled(n):enabled(n);
        return request;
    }
    Json resolution()const{
        auto c=conflict();
        if(!c.is_object()||(choice!="local"&&choice!="remote"&&!(choice=="both"&&keepBoth())))return nullptr;
        return {{"op","resolve"},{"id",c.at("id")},{"version",c.at("version")},{"choice",choice}};
    }
};
}
