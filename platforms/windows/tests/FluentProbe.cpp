// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../FluentHost.h"
#include <iostream>
#include <string>
#include <psapi.h>
#include <winstring.h>

// Inspect exception codes in the probe's own synthetic child only. Stowed
// WinRT errors are otherwise collapsed to STATUS_STOWED_EXCEPTION.
static int diagnose(){
    wchar_t path[32768]{};
    if(!GetModuleFileNameW(nullptr,path,32768))return 20;
    STARTUPINFOW info{sizeof(info)};
    PROCESS_INFORMATION pi{};
    std::wstring cmd=L"\""+std::wstring(path)+L"\" --child";
    if(!CreateProcessW(path,cmd.data(),nullptr,nullptr,FALSE,DEBUG_ONLY_THIS_PROCESS,
                       nullptr,nullptr,&info,&pi))return 21;
    CloseHandle(pi.hThread);
    zapipc::Handle child(pi.hProcess);
    DEBUG_EVENT event{};
    while(WaitForDebugEvent(&event,15000)){
        DWORD how=DBG_CONTINUE;
        if(event.dwDebugEventCode==CREATE_PROCESS_DEBUG_EVENT)CloseHandle(event.u.CreateProcessInfo.hFile);
        if(event.dwDebugEventCode==LOAD_DLL_DEBUG_EVENT&&event.u.LoadDll.hFile)CloseHandle(event.u.LoadDll.hFile);
        if(event.dwDebugEventCode==EXCEPTION_DEBUG_EVENT){
            const auto &record=event.u.Exception.ExceptionRecord;
            if(record.ExceptionCode!=EXCEPTION_BREAKPOINT)how=DBG_EXCEPTION_NOT_HANDLED;
            const auto arg=record.ExceptionInformation;
            if((record.ExceptionCode==0x40080201||record.ExceptionCode==0x40080202)&&record.NumberParameters)
                fprintf(stderr,"Probe WinRT %08lx\n",static_cast<DWORD>(arg[0]));
            if(record.ExceptionCode==0xc000027b&&record.NumberParameters==2){
                struct Header{DWORD length,signature,hr,form;ULONG_PTR address; DWORD word,count;const void *frames;};
                for(ULONG_PTR i=0;i<arg[1]&&i<12;i++){
                    const void *stowed=nullptr;
                    Header header{};
                    if(ReadProcessMemory(child.h,reinterpret_cast<LPCVOID>(arg[0]+i*sizeof(void*)),&stowed,sizeof(stowed),nullptr)&&
                       ReadProcessMemory(child.h,stowed,&header,sizeof(header),nullptr))
                    {
                        fprintf(stderr,"Probe stowed %08lx form=%lu\n",header.hr,header.form&3);
                        if((header.form&3)==2){
                            wchar_t text[200]{};
                            if(ReadProcessMemory(child.h,reinterpret_cast<void *>(header.address),text,sizeof(text)-2,nullptr))
                                fprintf(stderr,"Probe message %.199ls\n",text);
                        }
                        if((header.form&3)==1&&header.word==8){
                            ULONG_PTR frames[25]{};
                            size_t n=std::min<DWORD>(25,header.count);
                            if(ReadProcessMemory(child.h,header.frames,frames,n*8,nullptr)){
                                for(size_t j=0;j<n;++j){
                                    MEMORY_BASIC_INFORMATION info{};
                                    wchar_t image[MAX_PATH]{};
                                    if(VirtualQueryEx(child.h,reinterpret_cast<void*>(frames[j]),&info,sizeof(info))&&
                                        GetModuleFileNameExW(child.h,(HMODULE)info.AllocationBase,image,MAX_PATH)){
                                        auto file=wcsrchr(image,L'\\');
                                        fprintf(stderr,"Probe frame %ls+%zx\n",file?file+1:image,frames[j]-(ULONG_PTR)info.AllocationBase);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        if(event.dwDebugEventCode==OUTPUT_DEBUG_STRING_EVENT){
            const auto &o=event.u.DebugString;
            if(!o.fUnicode&&o.nDebugStringLength>0&&o.nDebugStringLength<1500){
                char message[1500]{};
                if(ReadProcessMemory(child.h,o.lpDebugStringData,message,o.nDebugStringLength,nullptr))
                    fprintf(stderr,"Probe runtime %.600s\n",message);
            }
        }
        ContinueDebugEvent(event.dwProcessId,event.dwThreadId,how);
        if(event.dwDebugEventCode==EXIT_PROCESS_DEBUG_EVENT)return static_cast<int>(event.u.ExitProcess.dwExitCode);
    }
    return 22;
}

// No settings, database, network or clipboard. Exercise the exact bootstrap
// and XAML layout in a dedicated native process before compiling the engine.
static void activation(){
    for(auto name:{L"Microsoft.UI.Dispatching.DispatcherQueueController",L"Microsoft.Windows.ApplicationModel.Resources.ResourceManager",L"Microsoft.UI.Composition.Compositor"}){
        HSTRING key{};
        WindowsCreateString(name,static_cast<UINT32>(wcslen(name)),&key);
        IActivationFactory *factory=nullptr;
        HRESULT hr=RoGetActivationFactory(key,IID_PPV_ARGS(&factory));
        fprintf(stderr,"Probe factory %ls %08lx\n",name,hr);
        if(factory)factory->Release();
        WindowsDeleteString(key);
    }
}
static int probe(zaplib::fluent::Publish render){
    activation();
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

int wmain(int argc,wchar_t **argv){
    if(argc==2&&!wcscmp(argv[1],L"--diagnose"))return diagnose();
    if(FAILED(OleInitialize(nullptr)))return 9;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto result=zaplib::fluent::launch(probe);
    OleUninitialize();
    std::cout<<"Fluent bootstrap result="<<result<<std::endl;
    return result;
}
