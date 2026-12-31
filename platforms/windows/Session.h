// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"
#include <filesystem>
#include <memory>
#include <bcrypt.h>
#include <array>
#include <vector>
namespace zapipc {
namespace fs=std::filesystem;
inline bool digestName(const std::string &s){
    return s.size()==64&&s.find_first_not_of("0123456789abcdef")==std::string::npos;
}
inline std::vector<std::string> releases(const fs::path &root){
    Handle file(CreateFileW((root/L"current.txt").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    char buffer[132]{};DWORD n=0;
    if(!file||!ReadFile(file.h,buffer,sizeof(buffer),&n,nullptr)||!n||n==sizeof(buffer))return {};
    std::string content(buffer,n);
    if(content.back()=='\n')content.pop_back();
    auto last=content.find('\n');
    std::vector<std::string> result;
    auto first=content.substr(0,last);
    if(digestName(first))result.push_back(first);
    if(last!=std::string::npos){
        auto prior=content.substr(last+1);
        if(digestName(prior)&&prior!=first)result.push_back(prior);
    }
    return result;
}
// A failed primary is quarantined until explicit recovery or a different release.
inline std::string recovery(const fs::path &root){
    Handle file(CreateFileW((root/L"recovery.txt").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    char buffer[130]{};DWORD n=0;
    if(!file||!ReadFile(file.h,buffer,sizeof(buffer),&n,nullptr)||(n!=66&&n!=129))return {};
    std::string text(buffer,n);
    if(text[64]!='\n'||!digestName(text.substr(0,64))||
       (text.substr(65)!="-"&&!digestName(text.substr(65))))return {};
    return text;
}
inline bool replaceRecord(const fs::path &temp,const fs::path &path,const std::string &data){
    DeleteFileW(temp.c_str());
    Handle file(CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    DWORD n=0;
    if(!file||!WriteFile(file.h,data.data(),static_cast<DWORD>(data.size()),&n,nullptr)||
       n!=data.size()||!FlushFileBuffers(file.h))return false;
    file.reset();
    return MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
}
inline void recordRecovery(const fs::path &root,const std::vector<std::string> &choices,const std::string &prior){
    // A host may fall back locally during cold start. An initial package (or an
    // unpacked archive) must never be republished by an editor process. Persist
    // recovery only for the exact service staged by the update helper.
    if(choices.empty())return;
    {
        Handle state(CreateFileW((root/L"update.json").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                                 nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!state)return;
        std::vector<char> bytes(65537);DWORD read=0;
        if(!ReadFile(state.h,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)||read==bytes.size())return;
        auto metadata=Json::parse(bytes.data(),bytes.data()+read,nullptr,false);
        if(!metadata.is_object()||metadata.value("signedHash","")!=choices.front()||
           (prior=="-"&&metadata.value("status","")!="ready"))return;
    }
    Handle lock(CreateFileW((root/L"update.lock").c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,
                            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!lock||releases(root)!=choices)return;
    if(replaceRecord(root/L"recovery.tmp",root/L"recovery.txt",choices.front()+"\n"+prior)&&prior!="-")
        replaceRecord(root/L"current.tmp",root/L"current.txt",prior);
}
// Pin the image without share-write/delete until CreateProcess returns. The
// trusted installer publishes hashes; this is integrity checking, not signing.
inline bool matches(HANDLE file,const std::string &expected){
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
       info.nFileSizeHigh||!info.nFileSizeLow||info.nFileSizeLow>64*1024*1024)return false;
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0))return false;
    bool ok=!BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0);
    std::array<unsigned char,16384> data;
    DWORD remaining=info.nFileSizeLow;
    while(ok&&remaining){
        DWORD n=0;
        ok=ReadFile(file,data.data(),static_cast<DWORD>(data.size()),&n,nullptr)&&n&&n<=remaining&&
           !BCryptHashData(hash,data.data(),n,0);
        if(ok)remaining-=n;
    }
    unsigned char out[32]{};
    if(ok)ok=!BCryptFinishHash(hash,out,sizeof(out),0);
    if(hash)BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg,0);
    const char *hex="0123456789abcdef";
    for(size_t i=0;i<32&&ok;++i)ok=expected[2*i]==hex[out[i]>>4]&&expected[2*i+1]==hex[out[i]&15];
    return ok;
}
// The isolated editor owns this opt-in property. No persistent diagnostics.
inline void activationStage(uintptr_t stage){
    auto editor=GetFocus();
    if(editor&&GetPropW(editor,L"ZapIME.ActivationProbe"))
        SetPropW(editor,L"ZapIME.ActivationProbe",reinterpret_cast<HANDLE>(stage));
}
class Session {
    Handle memory,send,reply,stop,process,job;
    Mapping map;
    uint32_t serial=0;
    bool busy=false;
    HWND sink=nullptr;
    fs::path verifiedImage;
    std::string verifiedHash;
public:
    ~Session(){
        if(stop)SetEvent(stop.h);
        if(process)WaitForSingleObject(process.h,40);
        // Closing the private kill-on-close job also covers a hung worker.
    }
    bool alive() const{return process&&WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;}
    bool assistantPeer(HANDLE peer)const{
        if(!peer||!alive())return false;
        wchar_t path[32768]{};
        DWORD n=32768,session=0,self=0;
        return ProcessIdToSessionId(GetProcessId(peer),&session)&&
            ProcessIdToSessionId(GetCurrentProcessId(),&self)&&session==self&&
            QueryFullProcessImageNameW(peer,0,path,&n)&&!_wcsicmp(path,verifiedImage.c_str());
    }
    LONG64 keyboard()const{
        return map.p?InterlockedCompareExchange64(&map.p->routing,0,0):0;
    }
    bool start(const fs::path &root,const std::string &hash,HWND target){
        if(!target||!digestName(hash))return false;
        sink=target;
        auto path=root/("ZapIMEHost-"+hash+".exe");
        Handle image(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
        if(!image||!matches(image.h,hash))return false;
        job.reset(CreateJobObjectW(nullptr,nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(!job||!SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))return false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        memory.reset(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr));
        send.reset(CreateEventW(&sa,FALSE,FALSE,nullptr));
        reply.reset(CreateEventW(&sa,FALSE,FALSE,nullptr));
        stop.reset(CreateEventW(&sa,TRUE,FALSE,nullptr));
        if(!memory||!send||!reply||!stop)return false;
        map.open(memory.h);
        map.p->version=protocol;map.p->owner=GetCurrentProcessId();
        map.p->target=reinterpret_cast<uintptr_t>(target);
        HANDLE handles[]={memory.h,send.h,reply.h,stop.h};
        SIZE_T bytes=0;
        InitializeProcThreadAttributeList(nullptr,2,0,&bytes);
        std::vector<unsigned char> storage(bytes);
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        std::wstring command=L"\""+path.wstring()+L"\"";
        for(auto h:handles)command+=L" "+std::to_wstring(reinterpret_cast<uintptr_t>(h));
        if(!InitializeProcThreadAttributeList(si.lpAttributeList,2,0,&bytes))return false;
        PROCESS_INFORMATION pi{};
        bool launched=UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                handles,sizeof(handles),nullptr,nullptr)&&
                      UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                                &job.h,sizeof(HANDLE),nullptr,nullptr)&&
                      CreateProcessW(path.c_str(),command.data(),nullptr,nullptr,TRUE,
                                     EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,nullptr,root.c_str(),&si.StartupInfo,&pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
        for(auto h:handles)SetHandleInformation(h,HANDLE_FLAG_INHERIT,0);
        if(!launched)return false;
        CloseHandle(pi.hThread);process.reset(pi.hProcess);
        verifiedImage=path;verifiedHash=hash;
        HANDLE wait[]={process.h,reply.h};
        DWORD state=WaitForMultipleObjects(2,wait,FALSE,1800);
        if(state==WAIT_OBJECT_0){
            DWORD exitCode=0;GetExitCodeProcess(process.h,&exitCode);
            activationStage(100+(exitCode&255));
        }else activationStage(state==WAIT_TIMEOUT?20:21);
        return state==WAIT_OBJECT_0+1&&
               map.p->ready==1&&map.p->version==protocol&&map.p->read().at("image")==path.filename().u8string();
    }
    // Launch outside the short-lived popup job. Pass the optional term in
    // a private inherited mapping, never in the process command line.
    bool manage(bool clipboard,const std::string &term,const std::string &dll,bool history=false){
        Handle image(CreateFileW(verifiedImage.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
        if(!image||!matches(image.h,verifiedHash)||term.size()>1024)return false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        Handle handoff(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr));
        if(!handoff)return false;
        Mapping view;view.open(handoff.h);view.p->version=protocol;
        Handle source;
        if(!DuplicateHandle(GetCurrentProcess(),process.h,GetCurrentProcess(),&source.h,
                            SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,0))return false;
        HANDLE allowedHandles[]={handoff.h,source.h};
        view.p->write({{"clipboard",clipboard},{"history",history},{"query",term},{"dll",dll},
                       {"service",verifiedHash},{"protocol",protocol},
                       {"source",reinterpret_cast<uintptr_t>(source.h)}});
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        std::vector<unsigned char> storage(bytes);
        STARTUPINFOEXW info{};info.StartupInfo.cb=sizeof(info);
        info.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        auto cmd=L"\""+verifiedImage.wstring()+L"\" --manage "+std::to_wstring(reinterpret_cast<uintptr_t>(handoff.h));
        auto dir=verifiedImage.parent_path();
        if(!InitializeProcThreadAttributeList(info.lpAttributeList,1,0,&bytes))return false;
        PROCESS_INFORMATION pi{};
        bool ok=UpdateProcThreadAttribute(info.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          allowedHandles,sizeof(allowedHandles),nullptr,nullptr)&&
                CreateProcessW(verifiedImage.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                               EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,nullptr,dir.c_str(),&info.StartupInfo,&pi);
        DeleteProcThreadAttributeList(info.lpAttributeList);
        if(ok){CloseHandle(pi.hThread);CloseHandle(pi.hProcess);}
        return ok;
    }
    Json call(const Json &input){
        if(busy||!alive())throw std::runtime_error("service unavailable");
        busy=true;
        struct Guard{bool &v;~Guard(){v=false;}} guard{busy};
        map.p->write(input);map.p->sequence=++serial;
        HANDLE wait[]={process.h,reply.h};
        auto status=SetEvent(send.h)?WaitForMultipleObjects(2,wait,FALSE,180):WAIT_FAILED;
        if(status!=WAIT_OBJECT_0+1||map.p->sequence!=serial||map.p->ready!=1){
            DWORD exitCode=0;GetExitCodeProcess(process.h,&exitCode);
            auto reason=status==WAIT_TIMEOUT?100+map.p->phase:200+exitCode;
            SetPropW(sink,L"ZapIME.ServiceFailure",reinterpret_cast<HANDLE>(static_cast<uintptr_t>(reason)));
            throw std::runtime_error("service unavailable");
        }
        return map.p->read();
    }
};
} // namespace zapipc
