// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace zapipc {
using Json=nlohmann::json;
constexpr UINT picked=WM_APP+181;
constexpr UINT quickShortcut=WM_APP+182;
constexpr wchar_t quickEndpoint[]=L"ZapIME.QuickEndpoint.1";
constexpr uint32_t protocol=4;
constexpr size_t capacity=256*1024;
// Per activation, unnamed, no network endpoint. There is one in-flight request
// per apartment. Events publish the request and reply, never WM_COPYDATA.
struct Channel {
    uint32_t version,sequence,length;
    LONG ready;
    volatile LONG phase;
    uint64_t target;
    DWORD owner;
    alignas(8) volatile LONG64 routing;
    char payload[capacity];
    void write(const Json &value){
        auto bytes=value.dump();
        if(bytes.size()>capacity)throw std::length_error("IPC size");
        if(length>bytes.size()&&length<=capacity)
            SecureZeroMemory(payload+bytes.size(),length-bytes.size());
        memcpy(payload,bytes.data(),bytes.size());
        length=static_cast<uint32_t>(bytes.size());
    }
    Json read()const{
        auto n=length;
        if(version!=protocol||!n||n>capacity)throw std::runtime_error("IPC frame");
        return Json::parse(payload,payload+n);
    }
};
struct Handle {
    HANDLE h=nullptr;
    Handle()=default;
    explicit Handle(HANDLE value):h(value){}
    Handle(const Handle &)=delete;
    ~Handle(){reset();}
    void reset(HANDLE next=nullptr){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);h=next;}
    explicit operator bool()const{return h&&h!=INVALID_HANDLE_VALUE;}
};
struct Mapping {
    Channel *p=nullptr;
    Mapping()=default;
    Mapping(const Mapping &)=delete;
    ~Mapping(){if(p)UnmapViewOfFile(p);}
    void open(HANDLE h){
        p=static_cast<Channel*>(MapViewOfFile(h,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(Channel)));
        if(!p)throw std::runtime_error("IPC map");
    }
};
inline std::wstring widen(const std::string &s){
    if(s.empty())return {};
    int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!count)throw std::runtime_error("UTF8");
    std::wstring result(count,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),result.data(),count);
    return result;
}
} // namespace zapipc
