// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Version.h"
namespace zapupdate {
using zapipc::Json;
using zapipc::Handle;
namespace fs=std::filesystem;
inline fs::path directory(){
    wchar_t path[32768]{};
    auto n=GetModuleFileNameW(nullptr,path,32768);
    if(n==0||n>=32768)throw std::runtime_error("module");
    return fs::path(path).parent_path();
}
inline bool launch(const std::string &command)noexcept{
    try{
        if(command!="check"&&command!="download"&&command!="auto-on"&&command!="auto-off"&&
           command!="download-on"&&command!="download-off"&&command!="recover"&&command!="uninstall")return false;
        auto dir=directory();
        auto exe=dir/L"ZapIMESetup.exe";
        if(!fs::is_regular_file(dir/L"update.json")||!fs::is_regular_file(exe)||
           (GetFileAttributesW(exe.c_str())&FILE_ATTRIBUTE_REPARSE_POINT))return false;
        auto cmd=L"\""+exe.wstring()+L"\" --"+zapipc::widen(command);
        STARTUPINFOW si{};si.cb=sizeof(si);
        PROCESS_INFORMATION pi{};
        if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi))return false;
        if(command=="uninstall")AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
        return true;
    }catch(...){return false;}
}
inline std::string contents(const fs::path &path){
    Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!file)return {};
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file.h,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
       info.nFileSizeHigh||!info.nFileSizeLow||info.nFileSizeLow>65536)return {};
    std::string bytes(info.nFileSizeLow,'\0');DWORD got=0;
    if(!ReadFile(file.h,bytes.data(),info.nFileSizeLow,&got,nullptr)||got!=info.nFileSizeLow)return {};
    return bytes;
}
inline Json read(const Json &session){
    Json result={{"status","unavailable"},{"configured",false},{"automatic",false},{"download",false},
        {"installed","未知"},{"running","未连接"},{"target",""},{"progress",0},{"checked",""},
        {"history",Json::array()},{"runningState","unknown"}};
    try{
        auto about=zapset::about(session);
        auto state=about.value("state","");
        result["runningState"]=state;
        auto dir=directory();
        auto choices=zapipc::releases(dir);
        auto loaded=about.value("service","未连接");
        result["running"]=loaded;
        result["installed"]=about.value("installed","未知");
        if(!fs::exists(dir/L"update.json")||!fs::is_regular_file(dir/L"ZapIMESetup.exe"))return result;
        auto data=Json::parse(contents(dir/L"update.json"));
        for(auto key:{"status","configured","automatic","download","target","progress","checked","history"}){
            auto &value=data.at(key);
            if(value.type()!=result.at(key).type()&&!(value.is_number_integer()&&result.at(key).is_number_integer()))
                throw std::runtime_error("invalid update state");
            result[key]=value;
        }
        for(auto &row:result.at("history"))
            if(!row.at("version").is_string()||!row.at("result").is_string())throw std::runtime_error("invalid history");
        if(result["status"]=="checking"||result["status"]=="downloading"||
           result["status"]=="verifying"||result["status"]=="recovering"){
            Handle pending(CreateFileW((dir/L"watch.lock").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(pending||GetLastError()!=ERROR_SHARING_VIOLATION)result["status"]="storage";
        }
        const auto &versions=data.at("versions");
        auto label=[&](const std::string &id){return versions.value(id,id.substr(0,12)+"…");};
        if(!choices.empty())result["installed"]=label(choices[0]);
        auto running=session.value("service","");
        bool connected=state=="match"||state=="switch"||state=="reopen";
        if(connected&&zapipc::digestName(running))result["running"]=label(running);
        auto outcome=contents(dir/L"recovery.txt");
        if(!outcome.empty()&&!choices.empty()){
            auto bad=outcome.substr(0,64);
            auto prior=outcome.size()>65?outcome.substr(65):"";
            if(choices.front()==bad||choices.front()==prior){
                bool restored=zapipc::digestName(prior)&&choices.front()==prior;
                result["status"]=restored&&state=="match"?"recovered":restored?"unknown":"failed";
                result["target"]=label(bad);
                result["history"]=Json::array({Json{{"version",label(bad)},{"result",restored?"启动失败，已回退":"启动失败"}}});
                if(restored)result["history"].push_back({{"version",label(prior)},{"result",state=="match"?"正在使用":"已回退，待核对"}});
                return result;
            }
        }
        if(state=="reopen")result["status"]="reopen";
        else if(result["status"]=="ready"||result["status"]=="current"||result["status"]=="latest"||
                result["status"]=="idle"||result["status"]=="recovering"){
            if(state=="switch"&&!choices.empty()&&data.value("signedHash","")==choices.front())result["status"]="ready";
            else if(state=="match"&&(result["status"]=="ready"||result["status"]=="recovering"))result["status"]="current";
            else if(state=="unknown"&&(result["status"]=="ready"||result["status"]=="current"))result["status"]="unknown";
        }
    }catch(...){result["status"]="storage";result["history"]=Json::array();result["configured"]=false;}
    return result;
}
}
