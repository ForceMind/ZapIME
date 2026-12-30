// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../FluentHost.h"
#include <iostream>
#include <chrono>
// Mirror the manager export with a fixed in-memory response. No access to
// the actual policy or journal, even when an installed profile is present.
extern "C" __declspec(dllexport) char* __cdecl ZapLocalInput(HWND,const char*){
    const auto expiry=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()+60000;
    const std::string data=std::string(R"({"policy":{"rev":1,"history":true,"stats":true,"hours":24,"key":840,"excluded":[]},
        "count":1,"total":1,"apps":["example.exe"],"rows":[{"app":"example.exe","id":1,"version":1,
        "last":1780000000000,"expires":)")+std::to_string(expiry)+R"(,"parts":[{"at":1780000000000,"text":"合成测试"}]}],
        "days":[[0,15,12000,2,1,3,3,2,0,1],[2,0,0,0,0,0,0,0,0,0]]})";
    auto copy=static_cast<char*>(CoTaskMemAlloc(data.size()+1));
    if(copy)memcpy(copy,data.c_str(),data.size()+1);
    return copy;
}
// No settings, database, network or clipboard. Exercise the exact bootstrap
// and XAML layout in a dedicated native process before compiling the engine.
static int probe(zaplib::fluent::Publish render){
    HWND hwnd=CreateWindowExW(0,L"STATIC",L"ZapIME UI probe",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,1000,720,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!hwnd)return 10;
    static int loaded=0;
    zaplib::fluent::dispatch=[](int id,const wchar_t*){if(id<0)loaded=-id;};
    ShowWindow(hwnd,SW_SHOWNOACTIVATE);
    int result=0;
    // Layout every native route with synthetic data, including a theme transition.
    for(int id:{301,302,303,101,308,102,541,542,543,544,545,304,306,305,307}){
        const auto sample=std::string("{\"nav\":")+std::to_string(id)+
            ",\"dark\":"+(id==302?"true":"false")+
            R"(,"account":{"page":0},"settings":{},"controls":{},
            "library":{"ready":true,"size":6,"total":1,"profileEpoch":1,
              "rows":[{"id":"synthetic","rev":1,"text":"合成","created":1}]},
            "clip":{"ready":true,"history":{},"rows":[],"preview":null}})";
        if(!render(hwnd,980,650,sample.c_str())){result=11;break;}
        auto end=GetTickCount64()+5000;
        while(loaded!=id&&GetTickCount64()<end){
            MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
            MSG m{};
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
        }
        if(loaded!=id){
            std::cerr<<"WinUI layout timeout destination="<<id<<" last="<<loaded<<std::endl;
            result=12;break;
        }
        std::cout<<"PASS WinUI synthetic layout "<<id<<std::endl;
    }
    render(nullptr,0,0,nullptr);
    DestroyWindow(hwnd);
    return result;
}

int wmain(){
    GUID scope{};
    if(FAILED(CoCreateGuid(&scope)))return 8;
    std::wstring label;
    for(size_t n=0;n<sizeof(scope);++n){
        constexpr wchar_t digits[]=L"0123456789abcdef";
        auto b=reinterpret_cast<const unsigned char*>(&scope)[n];
        label+=digits[b>>4];label+=digits[b&15];
    }
    if(!SetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",label.c_str()))return 8;
    if(FAILED(OleInitialize(nullptr)))return 9;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto result=zaplib::fluent::launch(probe);
    OleUninitialize();
    std::cout<<"Fluent bootstrap result="<<result<<std::endl;
    return result;
}
