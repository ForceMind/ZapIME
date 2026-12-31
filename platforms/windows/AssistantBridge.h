// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Channel.h"

// An empty capture returns metadata only. A nonzero ticket is a generation,
// not a capability. Only a mapping from the verified assistant may transfer
// a selected span or request a single text edit. No text in window messages.
namespace zapassistant {
constexpr UINT capture=WM_APP+292, transfer=WM_APP+293, release=WM_APP+294;
constexpr UINT wake=WM_APP+214;
constexpr wchar_t channelName[]=L"ZapIME.Assistant.Span.v1";
constexpr wchar_t windowClass[]=L"ZapIME.Assistant";
constexpr ULONG maxSelection=16384,maxAnswer=32768;
constexpr ULONG_PTR denied=1;
enum State:LONG { idle,read,insert,working,ok,changed,tooLarge,uncertain };
struct Frame {
    volatile LONG state;
    ULONG size;
    WCHAR text[maxAnswer+1];
};
struct Shared {
    zapipc::Handle memory;
    Frame *frame=nullptr;
    ~Shared(){if(frame)UnmapViewOfFile(frame);}
    bool map(){
        if(!memory)return false;
        frame=static_cast<Frame*>(MapViewOfFile(memory.h,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(Frame)));
        return frame!=nullptr;
    }
};
}
