// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"
#include <filesystem>
#include <array>

// Called only by the management window's worker. The TSF input channel never
// carries account data, credentials or network requests.
namespace zapaccount {
using zapipc::Handle;
using zapipc::Json;
namespace fs=std::filesystem;
inline void transfer(HANDLE pipe,void *data,DWORD size,bool send){
    auto p=static_cast<unsigned char*>(data);
    while(size){
        Handle ready(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        OVERLAPPED io{};io.hEvent=ready.h;
        DWORD n=0;
        if(!ready)throw std::runtime_error("event");
        BOOL ok=send?WriteFile(pipe,p,size,&n,&io):ReadFile(pipe,p,size,&n,&io);
        if(!ok){
            if(GetLastError()!=ERROR_IO_PENDING)throw std::runtime_error("pipe");
            if(WaitForSingleObject(ready.h,4000)!=WAIT_OBJECT_0){
                CancelIoEx(pipe,&io);
                GetOverlappedResult(pipe,&io,&n,TRUE);
                throw std::runtime_error("timeout");
            }
            if(!GetOverlappedResult(pipe,&io,&n,FALSE))throw std::runtime_error("io");
        }
        if(!n||n>size)throw std::runtime_error("closed");
        size-=n;p+=n;
    }
}
inline Json invoke(Json request)noexcept{
    try{
        std::string secret;
        struct Clear{std::string &s;~Clear(){if(!s.empty())SecureZeroMemory(s.data(),s.size());}} wipe{secret};
        const auto op=request.at("op");
        const char *key=op=="recover"?"code":"password";
        if(request.contains(key)){
            secret.swap(request.at(key).get_ref<std::string&>());
            request.erase(key);
        }
        std::wstring path(32768,L'\0');
        DWORD len=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size())),session=0;
        if(!len||len>=path.size()||!ProcessIdToSessionId(GetCurrentProcessId(),&session))
            throw std::runtime_error("module");
        path.resize(len);
        auto home=fs::path(path).parent_path();
        auto exe=(home/L"ZapIMESetup.exe").wstring();
        if(GetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",nullptr,0))
            return {{"status","unconfigured"},{"nativeAvailable",true},{"configured",false},{"candidateState","idle"}};
        auto name=L"\\\\.\\pipe\\ZapIME-W8-"+std::to_wstring(session)+L"-"+home.filename().wstring();
        Handle pipe,launcher;
        int attempts=0;
        for(int i=0;i<80&&!pipe;++i){
            pipe.reset(CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED|SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr));
            if(pipe)break;
            // The old account instance may hold the per-user mutex until
            // its next tick. Only restart an exited launcher before any send.
            if(GetLastError()==ERROR_FILE_NOT_FOUND&&i%10==0&&attempts<6&&
               (!launcher||WaitForSingleObject(launcher.h,0)==WAIT_OBJECT_0)){
                ++attempts;
                std::wstring args=L"\""+exe+L"\" --account";
                STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
                if(!CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                                   home.c_str(),&si,&pi))throw std::runtime_error("launch");
                CloseHandle(pi.hThread);launcher.reset(pi.hProcess);
            }
            Sleep(40);
        }
        ULONG pid=0;
        if(!pipe||!GetNamedPipeServerProcessId(pipe.h,&pid))throw std::runtime_error("pid");
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        path.resize(32768);len=static_cast<DWORD>(path.size());
        if(!process||!QueryFullProcessImageNameW(process.h,0,path.data(),&len)||_wcsicmp(path.c_str(),exe.c_str()))
            throw std::runtime_error("server");
        std::string data=request.dump();
        if(data.size()>65536||secret.size()>(op=="recover"?256u:512u))throw std::runtime_error("request");
        for(auto s:{&data,&secret}){
            DWORD n=static_cast<DWORD>(s->size());
            transfer(pipe.h,&n,4,true);transfer(pipe.h,s->data(),n,true);
        }
        DWORD size=0;transfer(pipe.h,&size,4,false);
        if(!size||size>4*1024*1024)throw std::runtime_error("reply");
        data.resize(size);transfer(pipe.h,data.data(),size,false);
        return Json::parse(data);
    }catch(...){return {{"status","error"},{"message",u8"无法连接本机账户服务，请重新打开账户页。"}};}
}
}
