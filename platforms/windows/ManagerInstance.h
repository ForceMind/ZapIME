// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Session.h"


// Only the manager process enters this code, after current.txt routing. Engine
// activation and the keyboard path never wait on this lock or send UI messages.
namespace zaplib::instance {
using zapipc::Handle;
using zapipc::Json;
constexpr UINT activate=WM_APP+195;
constexpr wchar_t ready[]=L"ZapIME.Manager.Owner.v1";
constexpr wchar_t parcel[]=L"ZapIME.Manager.Request.v1";

inline LUID logon(HANDLE process){
    Handle token;
    TOKEN_STATISTICS stats{};
    DWORD size=0;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token.h)||
       !GetTokenInformation(token.h,TokenStatistics,&stats,sizeof(stats),&size))
        throw std::runtime_error("manager session");
    return stats.AuthenticationId;
}
inline std::wstring image(HANDLE process){
    std::wstring name(32768,L'\0');
    DWORD size=static_cast<DWORD>(name.size());
    if(!QueryFullProcessImageNameW(process,0,name.data(),&size))throw std::runtime_error("manager path");
    name.resize(size);
    return name;
}
inline std::wstring key(){
    auto id=logon(GetCurrentProcess());
    auto path=image(GetCurrentProcess());
    Handle file(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(!file||!GetFileInformationByHandle(file.h,&info))throw std::runtime_error("manager identity");
    return L"Local\\ZapIME.Manager."+std::to_wstring(id.HighPart)+L"."+std::to_wstring(id.LowPart)+
        L"."+std::to_wstring(info.dwVolumeSerialNumber)+L"."+std::to_wstring(info.nFileIndexHigh)+
        L"."+std::to_wstring(info.nFileIndexLow);
}
inline bool peer(HWND hwnd,Handle &process,DWORD access){
    DWORD pid=0,session=0,own=0;
    if(!GetWindowThreadProcessId(hwnd,&pid)||!pid||pid==GetCurrentProcessId()||
       !ProcessIdToSessionId(pid,&session)||!ProcessIdToSessionId(GetCurrentProcessId(),&own)||session!=own)return false;
    process.reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|access,FALSE,pid));
    if(!process)return false;
    try{
        auto a=logon(process.h),b=logon(GetCurrentProcess());
        return a.HighPart==b.HighPart&&a.LowPart==b.LowPart&&
            !_wcsicmp(image(process.h).c_str(),image(GetCurrentProcess()).c_str());
    }catch(...){return false;}
}

struct Request {
    Json info;
    Handle source;
    std::wstring query;
    bool clipboard=false,general=false,models=false;
};
// The signal contains only the launcher's short-lived window. Copy the
// original private mapping and restricted source handle while it waits.
inline std::unique_ptr<Request> receive(HWND sender){
    Handle launcher;
    if(!sender||!peer(sender,launcher,PROCESS_DUP_HANDLE))return {};
    auto handle=GetPropW(sender,parcel);
    if(!handle)return {};
    auto request=std::make_unique<Request>();
    if(handle==reinterpret_cast<HANDLE>(2)){
        request->models=true;
        return request;
    }
    if(handle==reinterpret_cast<HANDLE>(1)){
        request->general=true;
        request->info={{"general",true},{"source",0}};
        return request;
    }
    Handle copy;
    if(!DuplicateHandle(launcher.h,handle,GetCurrentProcess(),&copy.h,FILE_MAP_READ,FALSE,0))return {};
    auto frame=static_cast<const zapipc::Channel*>(MapViewOfFile(copy.h,FILE_MAP_READ,0,0,sizeof(zapipc::Channel)));
    if(!frame)return {};
    struct View {const void *p;~View(){UnmapViewOfFile(p);}} view{frame};
    auto data=frame->read();
    const auto &query=data.at("query").get_ref<const std::string&>();
    const auto &service=data.at("service").get_ref<const std::string&>();
    const auto &dll=data.at("dll").get_ref<const std::string&>();
    if(query.size()>1024||query.find('\0')!=query.npos||dll.size()>32768||
       !zapipc::digestName(service)||data.at("protocol")!=zapipc::protocol)return {};
    request->clipboard=data.at("clipboard").get<bool>();
    auto source=reinterpret_cast<HANDLE>(data.at("source").get<uintptr_t>());
    if(!DuplicateHandle(launcher.h,source,GetCurrentProcess(),&request->source.h,
        SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,0)||!GetProcessId(request->source.h))return {};
    request->query=zapipc::widen(query).substr(0,256);
    request->info={{"dll",dll},{"service",service},{"protocol",zapipc::protocol},{"history",data.value("history",false)},
                   {"source",reinterpret_cast<uintptr_t>(request->source.h)}};
    return request;
}

class Gate {
    Handle mutex;
    bool owner=false;
public:
    ~Gate(){if(owner)ReleaseMutex(mutex.h);}
    // 1 creates the UI, 0 handed off, -1 failed without opening a duplicate.
    int enter(const wchar_t *name,HANDLE handoff,bool models=false){
        mutex.reset(CreateMutexW(nullptr,FALSE,key().c_str()));
        if(!mutex)return -1;
        const auto end=GetTickCount64()+8000;
        for(;;){
            auto state=WaitForSingleObject(mutex.h,0);
            if(state==WAIT_OBJECT_0||state==WAIT_ABANDONED){owner=true;return 1;}
            if(state!=WAIT_TIMEOUT||GetTickCount64()>=end)return -1;
            for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,name,nullptr));){
                Handle process;
                if(!GetPropW(h,ready)||!peer(h,process,0))continue;
                HWND sender=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
                if(!sender)return -1;
                DWORD_PTR ack=0;
                if(SetPropW(sender,parcel,handoff?handoff:reinterpret_cast<HANDLE>(models?2ull:1ull))){
                    AllowSetForegroundWindow(GetProcessId(process.h));
                    SendMessageTimeoutW(h,activate,reinterpret_cast<WPARAM>(sender),0,
                                        SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,3000,&ack);
                }
                DestroyWindow(sender);
                if(ack==1)return 0;
                if(IsWindow(h)&&GetPropW(h,ready))return -1;
                break;
            }
            Sleep(25);
        }
    }
};
}
