// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Identity.h"
#include "Session.h"
#include <shlobj.h>

namespace zapipc {
// Only manager processes follow the active installation. An input session
// stays pinned to the engine it negotiated until normal reactivation.
inline bool sameName(const fs::path &a,const fs::path &b){
    return !_wcsicmp(a.c_str(),b.c_str());
}
inline bool versionDir(const fs::path &p){
    auto id=p.filename().wstring();
    return id.size()==7&&id.find_first_not_of(L"0123456789abcdef")==id.npos;
}
inline void requireLocal(const fs::path &p){
    for(auto part=p;!part.empty()&&part!=part.root_path();part=part.parent_path()){
        auto attr=GetFileAttributesW(part.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES||(attr&FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("invalid installation path");
    }
}
inline fs::path activeManagerDir(const fs::path &root){
    const auto key=std::wstring(L"Software\\Classes\\CLSID\\")+ZapClsidText+L"\\InprocServer32";
    std::wstring buf(32768,0);
    DWORD length=static_cast<DWORD>(buf.size()*sizeof(wchar_t));
    if(RegGetValueW(HKEY_CURRENT_USER,key.c_str(),nullptr,RRF_RT_REG_SZ,nullptr,buf.data(),&length)!=ERROR_SUCCESS||
       length!=(wcslen(buf.c_str())+1)*sizeof(wchar_t))throw std::runtime_error("missing installation");
    fs::path dll(buf.c_str());
    auto dir=dll.parent_path();
    if(!sameName(dir.parent_path(),root)||!versionDir(dir)||!sameName(dll.filename(),L"ZapIMETsf.dll"))
        throw std::runtime_error("unexpected installation");
    requireLocal(dll);
    return dir;
}
inline bool forwardManager(const fs::path &path,HANDLE mapping,HANDLE source){
    std::wstring cmd=L"\""+path.wstring()+L"\"";
    STARTUPINFOEXW info{};
    info.StartupInfo.cb=sizeof(STARTUPINFOW);
    HANDLE list[]={mapping,source};
    std::vector<unsigned char> storage;
    SIZE_T bytes=0;
    DWORD flags=CREATE_NO_WINDOW;
    if(mapping){
        if(!source||!GetProcessId(source)||source==mapping)return false;
        cmd+=L" --manage-current "+std::to_wstring(reinterpret_cast<uintptr_t>(mapping));
        flags|=EXTENDED_STARTUPINFO_PRESENT;
        info.StartupInfo.cb=sizeof(info);
        InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        storage.resize(bytes);
        info.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if(!InitializeProcThreadAttributeList(info.lpAttributeList,1,0,&bytes))return false;
        if(!UpdateProcThreadAttribute(info.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                     list,sizeof(list),nullptr,nullptr)){
            DeleteProcThreadAttributeList(info.lpAttributeList);
            return false;
        }
    }else cmd+=L" --settings-current";
    PROCESS_INFORMATION pi{};
    auto ok=CreateProcessW(path.c_str(),cmd.data(),nullptr,nullptr,mapping!=nullptr,flags,
                           nullptr,path.parent_path().c_str(),&info.StartupInfo,&pi);
    if(mapping)DeleteProcThreadAttributeList(info.lpAttributeList);
    if(!ok)return false;
    CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    return true;
}
// true means that a verified successor is handling the request. Fail closed
// if the successor has changed again, instead of bouncing or showing old UI.
inline bool routeManager(bool forwarded,HANDLE mapping=nullptr,HANDLE source=nullptr){
    std::wstring buf(32768,0);
    auto len=GetModuleFileNameW(nullptr,buf.data(),static_cast<DWORD>(buf.size()));
    if(!len||len>=buf.size())throw std::runtime_error("manager module");
    buf.resize(len);
    fs::path self(buf);
    PWSTR local=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local)))
        throw std::runtime_error("local application data");
    fs::path root=fs::path(local)/L"Programs"/L"ZapIME";
    CoTaskMemFree(local);
    // Standalone build/test folders must never open a personal installation.
    if(!sameName(self.parent_path().parent_path(),root)){
        if(forwarded)throw std::runtime_error("invalid destination");
        return false;
    }
    if(!versionDir(self.parent_path())||GetDriveTypeW(root.root_path().c_str())!=DRIVE_FIXED)
        throw std::runtime_error("invalid manager origin");
    requireLocal(self);
    auto active=activeManagerDir(root);
    auto choices=releases(active);
    auto blocked=recovery(active).substr(0,64);
    for(const auto &hash:choices){
        if(hash==blocked)continue;
        auto path=active/("ZapIMEHost-"+hash+".exe");
        Handle image(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
        if(!image||!matches(image.h,hash))continue;
        if(!sameName(activeManagerDir(root),active)||choices!=releases(active)||
           blocked!=recovery(active).substr(0,64))break;
        if(sameName(self,path))return false;
        if(forwarded||!forwardManager(path,mapping,source))break;
        return true;
    }
    throw std::runtime_error("active manager unavailable");
}
}
