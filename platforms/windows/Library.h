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
inline Json request(Json op)noexcept{
    try{
        static thread_local const auto file=[]{
            auto dir=root()/L"windows";
            fs::create_directories(dir);
            return (dir/L"library.sqlite3").u8string();
        }();
        op["db"]=file;
        const auto input=op.dump();
        auto buffer=zapime_library(reinterpret_cast<const uint8_t*>(input.data()),input.size());
        struct Guard{ZapBuffer b; ~Guard(){zapime_buffer_free(b);}} guard{buffer};
        if(buffer.data&&buffer.len)return Json::parse(buffer.data,buffer.data+buffer.len);
    }catch(...){}
    return Json{{"error","storage"}};
}
int runManager(bool clipboard,const std::wstring &query,const Json &session);
}
