// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Settings.h"

namespace zapquick {
// Protocol 4 has always supplied the per-activation signal window and owner.
// This presence token only makes us yield a hotkey. It never authorizes a
// clipboard read, identifies a paste destination or carries editor contents.
inline constexpr wchar_t routeChanged[]=L"Local\\ZapIME.Quick.Route.v1";
inline std::wstring activationName(DWORD pid,DWORD tid){
    return L"Local\\ZapIME.Quick.Tsf.v1."+std::to_wstring(pid)+L"."+std::to_wstring(tid);
}
inline HWND endpoint(DWORD thread){
    HWND w=nullptr;
    while((w=FindWindowExW(HWND_MESSAGE,w,L"Static",nullptr))!=nullptr){
        if(GetWindowThreadProcessId(w,nullptr)==thread&&GetPropW(w,zapipc::quickEndpoint))return w;
    }
    return nullptr;
}
class ActiveBridge {
    zapipc::Handle token;
    static void notify(){
        zapipc::Handle event(OpenEventW(EVENT_MODIFY_STATE,FALSE,routeChanged));
        if(event)SetEvent(event.h);
    }
public:
    explicit ActiveBridge(const zapipc::Channel &frame){
        DWORD owner=0;
        const auto tid=GetWindowThreadProcessId(reinterpret_cast<HWND>(frame.target),&owner);
        if(!tid||!owner||owner!=frame.owner)return;
        token.reset(CreateEventW(nullptr,TRUE,TRUE,activationName(owner,tid).c_str()));
        if(token)notify();
    }
    ~ActiveBridge(){
        if(token){token.reset();notify();}
    }
};

inline bool legacyForeground(){
    GUITHREADINFO info{sizeof(info)};
    if(!GetGUIThreadInfo(0,&info)||!info.hwndFocus||
       GetAncestor(info.hwndFocus,GA_ROOT)!=GetForegroundWindow())return false;
    DWORD owner=0;
    auto tid=GetWindowThreadProcessId(info.hwndFocus,&owner);
    if(!tid||!owner)return false;
    zapipc::Handle active(OpenEventW(SYNCHRONIZE,FALSE,activationName(owner,tid).c_str()));
    return active&&!endpoint(tid);
}

// Only the resident worker registers a shortcut. A legacy TSF sink already
// recognizes the physical chord. RegisterHotKey would prevent its delivery.
class Binding {
    int bound=0,slot=0;
    const int base;
public:
    explicit Binding(int range=0):slot(range),base(range){}
    ~Binding(){if(bound)UnregisterHotKey(nullptr,slot);}
    int code()const{return bound;}
    bool update(int desired,bool (*commit)(int)=nullptr){
        if(!desired||(!base&&legacyForeground())){
            if(bound&&!UnregisterHotKey(nullptr,slot))return false;
            bound=0;
            return true;
        }
        if(desired==bound)return !commit||commit(desired);
        // Rotate the ID also on reacquisition, so a queued WM_HOTKEY from
        // the prior owner cannot be delivered to a newly focused editor.
        const int next=base+(slot-base)%0x3fff+1;
        if(!RegisterHotKey(nullptr,next,zapset::modifiers(desired),desired&255))return false;
        if(commit&&!commit(desired)){
            UnregisterHotKey(nullptr,next);
            return false;
        }
        if(bound&&!UnregisterHotKey(nullptr,slot)){
            UnregisterHotKey(nullptr,next);
            return false;
        }
        slot=next;
        bound=desired;
        return true;
    }
    bool accepts(const MSG &msg)const{
        return msg.message==WM_HOTKEY&&!msg.hwnd&&bound&&msg.wParam==static_cast<WPARAM>(slot)&&
               HIWORD(msg.lParam)==(bound&255)&&LOWORD(msg.lParam)==(zapset::modifiers(bound)&~MOD_NOREPEAT)&&
               (base||!legacyForeground());
    }
};

// Out-of-context notifications only wake the worker. Never inspect a window's
// text, install a keyboard hook, or do file IO in the focus callback.
class FocusChanges {
    inline static thread_local HANDLE wake=nullptr;
    HWINEVENTHOOK foreground=nullptr,focus=nullptr;
    static void CALLBACK changed(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD){
        if(wake)SetEvent(wake);
    }
    static HWINEVENTHOOK watch(DWORD event){
        return SetWinEventHook(event,event,nullptr,changed,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    }
public:
    explicit FocusChanges(HANDLE event){
        wake=event;
        foreground=watch(EVENT_SYSTEM_FOREGROUND);
        focus=watch(EVENT_OBJECT_FOCUS);
    }
    ~FocusChanges(){
        if(foreground)UnhookWinEvent(foreground);
        if(focus)UnhookWinEvent(focus);
        wake=nullptr;
    }
    bool watching()const{return foreground&&focus;}
};
} // namespace zapquick
