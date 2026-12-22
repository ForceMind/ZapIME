// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"
#include "../common/zapime.h"
#include <filesystem>
#include <shlobj.h>
#include <memory>
#include <algorithm>

namespace zaplib {
using Json=zapipc::Json;
namespace fs=std::filesystem;
inline std::wstring wide(const std::string &s){return zapipc::widen(s);}
inline std::string utf8(const std::wstring &s){
    if(s.empty())return {};
    int count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
    if(!count)throw std::runtime_error("UTF16");
    std::string text(count,'\0');
    if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),text.data(),count,nullptr,nullptr))
        throw std::runtime_error("UTF16");
    return text;
}
inline fs::path root(){
    PWSTR raw=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&raw)))throw std::runtime_error("app data");
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> storage(raw,&CoTaskMemFree);
    auto dir=fs::path(raw)/L"ZapIME";
    // A synthetic process may opt into an isolated namespace, never an
    // arbitrary file or an alternative production database.
    wchar_t label[34]{};
    auto n=GetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",label,34);
    if(n){
        if(n!=32||wcsspn(label,L"0123456789abcdef")!=32)throw std::runtime_error("test scope");
        dir=dir/L"isolated"/label;
    }
    return dir;
}
inline void safeLibraryDirectory(const fs::path &path){
    DWORD attr=GetFileAttributesW(path.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES){
        DWORD error=GetLastError();
        if(error!=ERROR_PATH_NOT_FOUND&&error!=ERROR_FILE_NOT_FOUND)throw std::runtime_error("account directory");
    }else if((attr&FILE_ATTRIBUTE_REPARSE_POINT)||!(attr&FILE_ATTRIBUTE_DIRECTORY))throw std::runtime_error("account directory");
}
inline fs::path database(){
    auto dir=root()/L"windows";
    safeLibraryDirectory(dir);
    zapipc::Handle route(CreateFileW((dir/L"account-route.txt").c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!route){
        DWORD error=GetLastError();
        if(error!=ERROR_PATH_NOT_FOUND&&error!=ERROR_FILE_NOT_FOUND)throw std::runtime_error("account route");
    }else{
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(route.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
           info.nFileSizeHigh||info.nFileSizeLow<4||info.nFileSizeLow>130)throw std::runtime_error("account route");
        std::string text(info.nFileSizeLow,'\0');DWORD read=0;
        if(!ReadFile(route.h,&text[0],info.nFileSizeLow,&read,nullptr)||read!=info.nFileSizeLow)throw std::runtime_error("account route");
        auto end=text.find('\n');
        if(end==std::string::npos||text.back()!='\n')throw std::runtime_error("account route");
        auto base=text.substr(0,end),active=text.substr(end+1,text.size()-end-2);
        auto valid=[](const std::string &key){return key=="-"||(key.size()==64&&key.find_first_not_of("0123456789abcdef")==std::string::npos);};
        if(!valid(base)||!valid(active))throw std::runtime_error("account route");
        if(active!="-"&&active!=base){
            dir/=L"accounts";safeLibraryDirectory(dir);
            dir/=wide(active);safeLibraryDirectory(dir);
            dir/=L"data";safeLibraryDirectory(dir);
        }
    }
    return dir/L"library.sqlite3";
}
inline Json request(Json op,const fs::path &expected={},bool includeProfile=false)noexcept{
    try{
        auto path=database();
        if(!expected.empty()&&expected!=path)return Json{{"error","account_changed"}};
        fs::create_directories(path.parent_path());
        op["db"]=path.u8string();
        const auto input=op.dump();
        auto buffer=zapime_library(reinterpret_cast<const uint8_t*>(input.data()),input.size());
        struct Guard{ZapBuffer b; ~Guard(){zapime_buffer_free(b);}} guard{buffer};
        if(buffer.data&&buffer.len){
            auto answer=Json::parse(buffer.data,buffer.data+buffer.len);
            if(includeProfile&&database()!=path)return Json{{"error","account_changed"}};
            if(includeProfile&&answer.is_object())answer["_profile"]=path.u8string();
            return answer;
        }
    }catch(...){}
    return Json{{"error","storage"}};
}
int runManager(bool clipboard,const std::wstring &query,const Json &session,HANDLE handoff=nullptr);
}
