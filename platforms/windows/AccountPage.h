// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"
#include <array>

namespace zapaccountui {
using zaplib::Json;

enum class Page { login=1, home, waiting, devices, conflict, recovery, copies,
                  server, nativeLogin, registration, forgot, consent, switchPending, password };
inline constexpr const char *scopes[]={"words","phrases","favorites","clipboard"};
inline constexpr const wchar_t *scopeNames[]={L"个人词库",L"常用短语",L"收藏",L"云剪贴板"};

inline int statusCode(const std::string &status){
    static const char *values[]={"reading","unconfigured","signedOut","waiting","local","syncing",
        "synced","offline","expired","revoked","recovery","conflict","error","paused"};
    for(size_t i=0;i<std::size(values);++i)if(status==values[i])return static_cast<int>(i)+1;
    return 13;
}

struct View {
    Json snapshot=Json::object();
    Page page=Page::login;
    std::array<bool,4> selection{false,false,false,false};
    std::string choice="both";
    std::string dismissedConflict;
    bool deferredRecovery=false,known=false;
    bool serverEditing=false,firstConsentDismissed=false;

    std::string candidate()const{return snapshot.value("candidateServer","");}
    std::string candidateState()const{return snapshot.value("candidateState","idle");}
    bool detected()const{
        auto state=candidateState();
        return !candidate().empty()&&(state=="detected"||state=="registered"||state=="resetSent");
    }
    bool native()const{return snapshot.value("activeNative",false);}
    std::string server()const{return snapshot.value("server","");}
    bool modern()const{return snapshot.contains("candidateState")||snapshot.value("nativeAvailable",false);}
    bool configuring()const{return serverEditing;}
    void configure(){serverEditing=true;page=Page::server;}
    void cancelServer(){serverEditing=false;page=signedIn()?Page::home:Page::server;}
    int pending()const{return std::max(0,snapshot.value("candidatePending",0));}

    std::string state()const{return known?snapshot.value("status","error"):"reading";}
    bool signedIn()const{
        const auto s=state();
        return !snapshot.value("account","").empty()&&s!="signedOut"&&s!="expired"&&s!="revoked"&&s!="unconfigured";
    }
    bool enabled(size_t i)const{return signedIn()?snapshot.value(scopes[i],false):selection[i];}
    bool any()const{
        for(size_t i=0;i<selection.size();++i)if(enabled(i))return true;
        return false;
    }
    void toggleSelection(size_t index,HWND row){
        selection.at(index)=!selection.at(index);
        // BS_OWNERDRAW can paint the released button before BN_CLICKED.
        // Its caption is unchanged and WS_CLIPCHILDREN excludes it from parent paints.
        if(row)InvalidateRect(row,nullptr,FALSE);
    }
    size_t selectionCount()const{return std::count(selection.begin(),selection.end(),true);}
    void toggleAll(){selection.fill(selectionCount()!=selection.size());}
    bool firstSync()const{return signedIn()&&native()&&snapshot.value("firstConsent",false);}
    bool anySelected()const{return std::any_of(selection.begin(),selection.end(),[](bool selected){return selected;});}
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
        const auto previousServer=server();
        const auto previousAccount=snapshot.value("account","");
        const auto previousCandidate=candidateState();
        const auto wasEditing=serverEditing;
        if(result.value("status","")=="error"&&!result.contains("account")&&(signedIn()||modern())){
            auto merged=snapshot;
            merged["status"]="error";
            merged["message"]=result.value("message","");
            if(configuring()){
                merged["candidateState"]="error";
                merged["candidateError"]=result.value("message","");
            }
            result=std::move(merged);
        }
        if(result.value("status","")=="expired"||result.value("status","")=="revoked"){
            for(size_t i=0;i<selection.size();++i)selection[i]=result.value(scopes[i],enabled(i));
        }
        snapshot=std::move(result);known=true;
        auto next=state();
        const bool accountChanged=server()!=previousServer||snapshot.value("account","")!=previousAccount;
        if(accountChanged){firstConsentDismissed=false;selection.fill(false);}
        const auto key=conflictKey();
        if(key!=oldKey){choice=keepBoth()?"both":"";dismissedConflict.clear();}
        if(next!="recovery"&&next!="paused")deferredRecovery=false;
        if(modern()&&wasEditing){
            if(signedIn()&&candidateState()=="idle"&&
                (accountChanged||previousCandidate=="signingIn")){
                serverEditing=false;
                page=Page::home;
            }else return;
        }
        if(next=="waiting"){page=Page::waiting;return;}
        if(!signedIn()){
            page=modern()&&(!snapshot.value("configured",false)||native())?Page::server:Page::login;
            return;
        }
        if(page==Page::consent&&!firstSync())page=Page::home;
        if(modern()&&firstSync()&&!firstConsentDismissed&&
            (page==Page::home||page==Page::server||page==Page::login)){
            page=Page::consent;return;
        }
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
        for(size_t i=0;i<3;++i)request[scopes[i]]=!only&&selection[i];
        return request;
    }
    Json changeScope(size_t i)const{
        Json request={{"op","scopes"}};
        for(size_t n=0;n<(native()?selection.size():3);++n)request[scopes[n]]=n==i?!enabled(n):enabled(n);
        return request;
    }
    Json consent()const{
        Json request={{"op","scopes"}};
        for(size_t i=0;i<selection.size();++i)request[scopes[i]]=selection[i];
        return request;
    }
    Json resolution()const{
        auto c=conflict();
        if(!c.is_object()||(choice!="local"&&choice!="remote"&&!(choice=="both"&&keepBoth())))return nullptr;
        return {{"op","resolve"},{"id",c.at("id")},{"version",c.at("version")},{"choice",choice}};
    }
};
}
