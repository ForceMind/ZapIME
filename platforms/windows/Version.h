// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Settings.h"
#include "Session.h"
#include "Identity.h"
#include <fstream>

namespace zapset {
// Version labels are short build directories. Never expose a user's full path.
inline std::string buildLabel(const fs::path &image){
    auto id=image.parent_path().filename().u8string();
    if(id.size()>=7&&id.size()<=40&&id.find_first_not_of("0123456789abcdefABCDEF")==std::string::npos)
        return id.substr(0,7);
    return "开发构建";
}
inline bool localImage(const fs::path &image){
    return image.is_absolute()&&image.root_name().native().size()==2&&
           GetDriveTypeW(image.root_path().c_str())==DRIVE_FIXED&&
           !_wcsicmp(image.filename().c_str(),L"ZapIMETsf.dll");
}
inline const char *signature(const fs::path &dll){
    // Read only the embedded certificate directory, never perform online trust lookup.
    std::ifstream file(dll,std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if(!file.read(reinterpret_cast<char*>(&dos),sizeof(dos))||dos.e_magic!=IMAGE_DOS_SIGNATURE||
       dos.e_lfanew<=0||!file.seekg(dos.e_lfanew)||
       !file.read(reinterpret_cast<char*>(&nt),sizeof(nt))||nt.Signature!=IMAGE_NT_SIGNATURE||
       nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC||
       nt.OptionalHeader.NumberOfRvaAndSizes<=IMAGE_DIRECTORY_ENTRY_SECURITY)return "签名未知";
    return nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].Size?
        "有签名数据，未验证":"未签名开发版";
}
inline Json about(const Json &session){
    Json info={{"installed","未知"},{"loaded","未知"},{"service","未连接"},{"signature","签名未知"},
               {"protocol","未知"},{"advice","未取得完整版本信息，请重新读取。"},{"state","unknown"}};
    try{
        auto key=std::wstring(L"Software\\Classes\\CLSID\\")+ZapClsidText+L"\\InprocServer32";
        wchar_t path[32768]{};DWORD length=sizeof(path);
        fs::path installed;
        if(RegGetValueW(HKEY_CURRENT_USER,key.c_str(),nullptr,RRF_RT_REG_SZ,nullptr,path,&length)==ERROR_SUCCESS&&
           localImage(path)&&fs::is_regular_file(path)){
            installed=path;
            info["installed"]=buildLabel(installed);
            info["signature"]=signature(installed);
        }
        const auto source=reinterpret_cast<HANDLE>(session.at("source").get<uintptr_t>());
        if(!source||WaitForSingleObject(source,0)!=WAIT_TIMEOUT){
            info["advice"]="原输入会话已结束，请从输入框重新打开管理页。";
            return info;
        }
        auto loaded=fs::u8path(session.at("dll").get<std::string>());
        auto digest=session.at("service").get<std::string>();
        if(!localImage(loaded)||!fs::is_regular_file(loaded)||!zapipc::digestName(digest)||
           session.at("protocol")!=zapipc::protocol)return info;
        DWORD chars=32768;
        if(!QueryFullProcessImageNameW(source,0,path,&chars)||
           !fs::equivalent(path,loaded.parent_path()/("ZapIMEHost-"+digest+".exe")))return info;
        // The DLL verified the service digest before creating this very process.
        info["loaded"]=buildLabel(loaded);
        info["service"]=digest.substr(0,12)+"…";
        info["protocol"]="协议 "+std::to_string(zapipc::protocol);
        if(installed.empty())return info;
        if(!fs::equivalent(installed,loaded)){
            info["state"]="reopen";
            info["advice"]="请先保存工作，再完全退出并重新打开当前应用。";
        }else{
            auto list=zapipc::releases(installed.parent_path());
            if(list.empty())return info;
            std::ifstream manifest(installed.parent_path()/L"current.txt");
            std::string current;
            if(!std::getline(manifest,current)||current!=list.front())return info;
            if(current!=digest){
                info["state"]="switch";
                info["advice"]="服务版本不同。请完成组字后切换输入法，再重新核对。";
            }else{
                info["state"]="match";
                info["advice"]="当前应用已使用安装版本。";
            }
        }
        if(WaitForSingleObject(source,0)!=WAIT_TIMEOUT){
            info["service"]="未连接";info["protocol"]="未知";info["state"]="unknown";
            info["advice"]="原输入会话已结束，请从输入框重新打开管理页。";
        }
    }catch(...){}
    return info;
}
}
