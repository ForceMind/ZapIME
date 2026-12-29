// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"
#include <roapi.h>
#pragma comment(lib,"runtimeobject.lib")

namespace zaplib::fluent {
// The input workers never load the CLR or XAML. Only the manager that
// already owns the session's single-instance gate invokes this entry.
using Publish=int (__cdecl *)(HWND,int,int,const char*);
using Dispatch=void (__cdecl *)(int,const wchar_t*);
using Run=int (__cdecl *)(Publish);
inline Run enter=nullptr;
inline Publish publish=nullptr;
inline Dispatch dispatch=nullptr;
constexpr UINT update=WM_APP+209;
inline int launch(Run run){
    if(FAILED(RoInitialize(RO_INIT_SINGLETHREADED)))return 5;
    struct Apartment{~Apartment(){RoUninitialize();}} apartment;
    wchar_t image[32768]{};
    if(!GetModuleFileNameW(nullptr,image,32768))return 2;
    auto root=fs::path(image).parent_path()/L"Fluent";
    safeLibraryDirectory(root);
    // Unpackaged WinRT can load dcompi.dll with LOAD_WITH_ALTERED_SEARCH_PATH.
    // Its relative load is incompatible with SetDefaultDllDirectories. Give
    // the manager the fixed app directory instead of the caller's CWD.
    auto installed=root.parent_path();
    if(!SetDllDirectoryW(installed.c_str()))return 2;
    if(!LoadLibraryExW((installed/L"dcompi.dll").c_str(),nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32))return static_cast<int>(HRESULT_FROM_WIN32(GetLastError()));
    auto lib=LoadLibraryExW((root/L"hostfxr.dll").c_str(),nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if(!lib)return 3;
    using Entry=int (__cdecl *)(int,const wchar_t**,const wchar_t*,const wchar_t*,const wchar_t*);
    auto main=reinterpret_cast<Entry>(GetProcAddress(lib,"hostfxr_main_startupinfo"));
    if(!main)return 4;
    auto dll=root/L"ZapIME.Fluent.dll",exe=root/L"ZapIME.Fluent.exe";
    const wchar_t *args[]={exe.c_str()};
    enter=run;
    int code=main(1,args,exe.c_str(),root.c_str(),dll.c_str());
    enter=nullptr;
    return code;
}
}


extern "C" __declspec(dllexport) int __cdecl ZapFluentRun(zaplib::fluent::Publish callback){
    using namespace zaplib::fluent;
    if(!enter||!callback)return 1;
    publish=callback;
    int status=1;
    try{status=enter(publish);}catch(...){}
    publish=nullptr;
    return status;
}
extern "C" __declspec(dllexport) void __cdecl ZapFluentAction(int id,const wchar_t *text){
    try{if(zaplib::fluent::dispatch)zaplib::fluent::dispatch(id,text);}catch(...){}
}
