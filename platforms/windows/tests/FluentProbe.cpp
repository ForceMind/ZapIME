// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../FluentHost.h"
#include <iostream>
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
    for(int id:{301,302,303,101,308,102,304,306,305,307}){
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
        if(loaded!=id){result=12;break;}
        std::cout<<"PASS WinUI synthetic layout "<<id<<std::endl;
    }
    render(nullptr,0,0,nullptr);
    DestroyWindow(hwnd);
    return result;
}

int wmain(){
    if(FAILED(OleInitialize(nullptr)))return 9;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto result=zaplib::fluent::launch(probe);
    OleUninitialize();
    std::cout<<"Fluent bootstrap result="<<result<<std::endl;
    return result;
}
