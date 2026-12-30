// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../Session.h"
#include <iostream>
#include <string>
using namespace zapipc;

namespace {
void expect(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
template<class Test> void waitFor(Test test,const char *why){
    auto start=GetTickCount64();
    while(!test()){
        if(GetTickCount64()-start>8000)throw std::runtime_error(why);
        Sleep(25);
    }
}
uintptr_t prop(HWND h,const wchar_t *key){return reinterpret_cast<uintptr_t>(GetPropW(h,key));}
HWND checkWindow(const fs::path &dir,int page,bool close=true){
    auto image=dir/("ZapIMEHost-"+releases(dir).at(0)+".exe");
    HWND window=nullptr;
    waitFor([&]{
        window=FindWindowW(L"ZapIME.LibraryManager",nullptr);
        return window&&IsWindowVisible(window);
    },"no manager");
    DWORD pid=0;
    GetWindowThreadProcessId(window,&pid);
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));
    wchar_t path[32768]{};DWORD len=32768;
    expect(process&&QueryFullProcessImageNameW(process.h,0,path,&len)&&!_wcsicmp(path,image.c_str()),"stale manager image");
    expect(GetClassLongPtrW(window,GCLP_HICONSM)!=0,"manager title icon");
    auto rendered=[&](int id){
        waitFor([&]{return prop(window,L"ZapIME.FluentReady")==static_cast<uintptr_t>(id);},"WinUI page not rendered");
    };
    if(page){
        waitFor([&]{return prop(window,L"ZapIME.LibraryPage")==static_cast<uintptr_t>(page);},"manager page");
        rendered(page==1?101:102);
        if(page==1){
            wchar_t query[32]{};
            SendMessageW(GetDlgItem(window,104),WM_GETTEXT,32,reinterpret_cast<LPARAM>(query));
            expect(std::wstring(query)==L"fixture","private query not preserved");
        }
    }else{
        waitFor([&]{return prop(window,L"ZapIME.SettingsPage")==1&&IsWindowEnabled(GetDlgItem(window,307));},"settings");
        rendered(301);
        expect(prop(window,L"ZapIME.ActiveNav")==301,"initial general selection");
        SendMessageW(window,WM_COMMAND,MAKEWPARAM(307,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(window,307)));
        try{
            waitFor([&]{return prop(window,L"ZapIME.AccountReady")==1;},"account not ready");
        }catch(...){
            std::cerr<<"nav="<<prop(window,L"ZapIME.ActiveNav")
                     <<" page="<<prop(window,L"ZapIME.AccountPage")
                     <<" status="<<prop(window,L"ZapIME.AccountStatus")<<std::endl;
            throw;
        }
        expect(prop(window,L"ZapIME.AccountStatus")==3&&prop(window,L"ZapIME.AccountPage")==8,"live signed-out account response");
        rendered(307);
        expect(prop(window,L"ZapIME.ActiveNav")==307,"account selection");
        auto checkServer=[&]{
            RECT edit{},detect{},next{};
            auto control=[&](int id,RECT &box){
                HWND item=GetDlgItem(window,id);
                expect(item&&IsWindowVisible(item)&&GetWindowRect(item,&box),"server form control");
            };
            control(452,edit);control(456,detect);control(410,next);
            expect(edit.right-edit.left>140&&edit.right<detect.left&&edit.top>=detect.top&&
                   edit.bottom<=detect.bottom&&detect.bottom<next.top,"server row alignment");
            expect(!IsWindowEnabled(GetDlgItem(window,410)),"next enabled before detection");
        };
        checkServer();
        auto dpi=GetDpiForWindow(window);
        expect(SetWindowPos(window,nullptr,0,0,MulDiv(747,dpi,96),MulDiv(578,dpi,96),
                            SWP_NOZORDER|SWP_NOMOVE|SWP_NOACTIVATE)!=FALSE,"compact size");
        checkServer();
        for(int id:{302,303,304,301}){
            waitFor([&]{return IsWindowEnabled(GetDlgItem(window,id));},"settings navigation enabled");
            SendMessageW(window,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(window,id)));
            waitFor([&]{return prop(window,L"ZapIME.SettingsPage")==static_cast<uintptr_t>(id-300)&&
                               prop(window,L"ZapIME.ActiveNav")==static_cast<uintptr_t>(id)&&
                               !IsWindowVisible(GetDlgItem(window,452));},"selected setting and hidden account form");
        }
        waitFor([&]{return IsWindowEnabled(GetDlgItem(window,307));},"settings settled");
    }
    expect(!FindWindowExW(nullptr,window,L"ZapIME.LibraryManager",nullptr),"duplicate manager");
    if(!close)return window;
    PostMessageW(window,WM_CLOSE,0,0);
    expect(WaitForSingleObject(process.h,5000)==WAIT_OBJECT_0,"manager shutdown");
    return window;
}
void startSettings(const fs::path &exe,Handle *child=nullptr){
    STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
    std::wstring cmd=L"\""+exe.wstring()+L"\" --settings";
    expect(CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                          exe.parent_path().c_str(),&si,&pi)!=FALSE,"launch settings");
    CloseHandle(pi.hThread);
    if(child)child->reset(pi.hProcess);else CloseHandle(pi.hProcess);
}
}
int wmain(int argc,wchar_t **argv){
    try{
        wchar_t run[32]{},fixture[32]{};
        expect(argc==3&&GetEnvironmentVariableW(L"GITHUB_RUN_ID",run,32)&&
               GetEnvironmentVariableW(L"ZAPIME_EMPTY_ZH_FIXTURE",fixture,32)&&!wcscmp(run,fixture)&&
               !GetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",nullptr,0),"isolated registration fixture only");
        fs::path old=argv[1],active=argv[2];
        expect(!FindWindowW(L"ZapIME.LibraryManager",nullptr),"foreign manager");
        HWND editor=CreateWindowExW(0,L"STATIC",L"",0,0,0,100,100,nullptr,nullptr,nullptr,nullptr);
        auto hashes=releases(old);
        Session session;
        expect(editor&&session.start(old,hashes.at(1),editor),"old session startup");
        std::cout<<"ready"<<std::endl;
        std::string command;
        expect(static_cast<bool>(std::getline(std::cin,command)),"missing upgrade signal");
        // .NET Framework redirected stdin can begin with a UTF-8 preamble.
        if(command.compare(0,3,"\xef\xbb\xbf")==0)command.erase(0,3);
        expect(command=="check","invalid upgrade signal");
        expect(session.alive(),"old session exited during upgrade");
        auto dll=(old/L"ZapIMETsf.dll").u8string();
        expect(session.manage(false,"fixture",dll),"word handoff");
        HWND main=checkWindow(active,1,false);
        DWORD pid=0;GetWindowThreadProcessId(main,&pid);
        Handle first(OpenProcess(SYNCHRONIZE,FALSE,pid));
        ShowWindowAsync(main,SW_MINIMIZE);
        waitFor([&]{return IsIconic(main);},"minimize first manager");
        expect(session.manage(true,"",dll),"clipboard handoff");
        expect(checkWindow(active,2,false)==main&&!IsIconic(main),"same clipboard window restored");
        expect(session.manage(false,"fixture",dll),"word reuse");
        expect(checkWindow(active,1,false)==main,"query in original manager");
        std::cerr<<"checking setup entry"<<std::endl;
        startSettings(active/L"ZapIMESetup.exe");
        expect(checkWindow(active,0,false)==main&&WaitForSingleObject(first.h,0)==WAIT_TIMEOUT,"same settings process");
        // Stale service within the current installation also follows current.txt.
        expect(session.manage(true,"",dll),"second clipboard handoff");
        expect(checkWindow(active,2,false)==main,"clipboard again");
        std::cerr<<"checking stale entry"<<std::endl;
        startSettings(active/("ZapIMEHost-"+releases(active).at(1)+".exe"));
        expect(checkWindow(active,0)==main,"stale settings handoff");
        // Two simultaneous cold starts elect one owner after the last one exits.
        auto host=active/("ZapIMEHost-"+releases(active).at(0)+".exe");
        Handle a,b;startSettings(host,&a);startSettings(host,&b);
        HANDLE all[]={a.h,b.h};
        DWORD done=WaitForMultipleObjects(2,all,FALSE,8000);
        expect(done==WAIT_OBJECT_0||done==WAIT_OBJECT_0+1,"two cold owners");
        DWORD code=1;
        expect(GetExitCodeProcess(all[done-WAIT_OBJECT_0],&code)&&code==0,"cold forwarding failed");
        expect(WaitForSingleObject(all[1-(done-WAIT_OBJECT_0)],0)==WAIT_TIMEOUT,"missing cold owner");
        std::cerr<<"checking concurrent entry"<<std::endl;
        checkWindow(active,0);
        expect(session.alive(),"old session closed");
        DestroyWindow(editor);
        return 0;
    }catch(const std::exception &e){std::cerr<<"manager probe: "<<e.what()<<std::endl;return 1;}
}
