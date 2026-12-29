// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../FluentHost.h"
#include <iostream>
#include <roerrorapi.h>
#include <winstring.h>

// Diagnostics for this synthetic probe only. Never suppress an error.
static LONG CALLBACK report(EXCEPTION_POINTERS *e){
    auto r=e->ExceptionRecord;
    if(r->ExceptionCode==0x40080201&&r->NumberParameters>=1){
        fprintf(stderr,"Probe WinRT error %08lx\n",static_cast<DWORD>(r->ExceptionInformation[0]));
        fflush(stderr);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// No settings, database, network or clipboard. Exercise the exact bootstrap
// and XAML layout in a dedicated native process before compiling the engine.
static int probe(zaplib::fluent::Publish render){
    HWND hwnd=CreateWindowExW(0,L"STATIC",L"ZapIME UI probe",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,1000,720,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!hwnd)return 10;
    static bool loaded=false;
    zaplib::fluent::dispatch=[](int id,const wchar_t*){if(id==-301)loaded=true;};
    ShowWindow(hwnd,SW_SHOWNOACTIVATE);
    int result=11;
    if(render(hwnd,980,650,R"({"nav":301,"account":{"page":0},"settings":{},"controls":{}})")){
        auto end=GetTickCount64()+5000;
        while(!loaded&&GetTickCount64()<end){
            MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
            MSG m{};
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
        }
        result=loaded?0:12;
    }
    render(nullptr,0,0,nullptr);
    DestroyWindow(hwnd);
    return result;
}

int wmain(){
    if(FAILED(OleInitialize(nullptr)))return 9;
    AddVectoredExceptionHandler(1,report);
    RoSetErrorReportingFlags(RO_ERROR_REPORTING_FORCEEXCEPTIONS);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto result=zaplib::fluent::launch(probe);
    OleUninitialize();
    std::cout<<"Fluent bootstrap result="<<result<<std::endl;
    return result;
}
