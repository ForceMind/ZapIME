// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "QuickRouting.h"
#include "ManagerInstance.h"
#include "AssistantBridge.h"
// Runs in the verified user-session host. No clipboard listener, keyboard hook,
// simulated keystrokes or text on a command line.
namespace zapquick {
using namespace zapipc;
namespace fs=std::filesystem;

struct Origin {
    HWND field=nullptr,root=nullptr;
    DWORD thread=0,pid=0;
    RECT anchor{},bounds{};
    DWORD pos=0;
    DWORD_PTR length=0;

    bool send(UINT msg, WPARAM w, LPARAM l, DWORD_PTR &result) const {
        return SendMessageTimeoutW(field,msg,w,l,SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,200,&result)!=0;
    }
    bool current() const {
        GUITHREADINFO gui{sizeof(gui)};
        DWORD owner=0;
        return field && GetWindowThreadProcessId(field,&owner)==thread && owner==pid &&
               GetAncestor(field,GA_ROOT)==root && GetForegroundWindow()==root &&
               GetGUIThreadInfo(0,&gui) && gui.hwndFocus==field && !gui.hwndCapture &&
               !gui.hwndMenuOwner && !gui.hwndMoveSize && IsWindowEnabled(field) && IsWindowVisible(field);
    }
    bool identify() {
        GUITHREADINFO gui{sizeof(gui)};
        if(!GetGUIThreadInfo(0,&gui)||!gui.hwndFocus)return false;
        field=gui.hwndFocus;
        root=GetAncestor(field,GA_ROOT);
        thread=GetWindowThreadProcessId(field,&pid);
        if(!thread||pid==GetCurrentProcessId()||GetPropW(field,L"ZapIME.RecordShortcut")||
           !GetWindowRect(field,&bounds)||!current())return false;
        anchor=bounds;
        if(gui.hwndCaret==field && gui.rcCaret.bottom>gui.rcCaret.top){
            anchor=gui.rcCaret;
            MapWindowPoints(field,HWND_DESKTOP,reinterpret_cast<POINT*>(&anchor),2);
        }else anchor.bottom=anchor.top+24;
        return true;
    }
    bool snapshot() {
        wchar_t name[64]{};
        if(!GetClassNameW(field,name,64))return false;
        // Native Win32 (including Windows Forms) EDIT/RichEdit only. No
        // fallback to Ctrl+V when a framework supplies no usable caret.
        const bool native=!_wcsicmp(name,L"Edit")||!_wcsicmp(name,L"RichEdit20W")||
                          !_wcsicmp(name,L"RichEdit50W")||!_wcsicmp(name,L"RichEditD2DPT")||
                          !_wcsnicmp(name,L"WindowsForms10.EDIT.",20)||
                          !_wcsnicmp(name,L"WindowsForms10.RichEdit",23);
        if(!native||!IsWindowUnicode(field)||(GetWindowLongPtrW(field,GWL_STYLE)&(ES_PASSWORD|ES_READONLY)))return false;
        DWORD_PTR password=0,ignored=0;
        DWORD end=0;
        return send(EM_GETPASSWORDCHAR,0,0,password)&&password==0&&send(WM_GETTEXTLENGTH,0,0,length)&&
               send(EM_GETSEL,reinterpret_cast<WPARAM>(&pos),reinterpret_cast<LPARAM>(&end),ignored)&&
               pos==end&&pos<=length;
    }
    bool eligible() {return snapshot()&&current();}
    bool sameSelection() const {
        DWORD owner=0;
        Origin probe;
        probe.field=field;
        return GetWindowThreadProcessId(field,&owner)==thread&&owner==pid&&
               GetAncestor(field,GA_ROOT)==root&&IsWindowEnabled(field)&&IsWindowVisible(field)&&
               probe.snapshot()&&pos==probe.pos&&length==probe.length;
    }
    bool route(int code) const {
        auto sink=endpoint(thread);
        if(!sink)return false;
        if(current())PostMessageW(sink,quickShortcut,reinterpret_cast<WPARAM>(field),code);
        return true;
    }
};

inline bool manage(const fs::path &image){
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    Handle handoff(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr));
    Handle source;
    if(!handoff||!DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&source.h,
                                  SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,0))return false;
    Mapping view;view.open(handoff.h);view.p->version=protocol;
    view.p->write({{"clipboard",true},{"query",""},{"source",reinterpret_cast<uintptr_t>(source.h)}});
    return !routeManager(true)&&forwardManager(image,handoff.h,source.h);
}

// Register the replacement on the owning thread while the old chord is
// still held. Only the same installed manager may request a preference write.
struct AssistantKey {
    Binding binding{0x8000};
    Handle conflict{CreateEventW(nullptr,TRUE,FALSE,zapset::assistantConflict)};
    HWND receiver=nullptr;
    static LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM w,LPARAM l){
        if(msg==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        if(msg!=zapset::assignAssistant)return DefWindowProcW(h,msg,w,l);
        auto self=reinterpret_cast<AssistantKey*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        try{
            Handle manager;
            auto sender=reinterpret_cast<HWND>(w);
            if(!self||!GetPropW(sender,zaplib::instance::ready)||!zaplib::instance::peer(sender,manager,0)||
               !zapset::validChord(static_cast<int>(l)))return 0;
            auto prefs=zapset::load();
            if(prefs.contains("error")||prefs.at("marks")==l||prefs.at("clip")==l||zapjournal::readPolicy().key==l)return 2;
            if(!self->binding.update(static_cast<int>(l),zapset::writeAssistantKey))return 2;
            if(self->conflict)ResetEvent(self->conflict.h);
            return 1;
        }catch(...){return 0;}
    }
    AssistantKey(){
        WNDCLASSW c{};c.hInstance=GetModuleHandleW(nullptr);c.lpfnWndProc=proc;c.lpszClassName=zapset::assistantWorker;
        if(RegisterClassW(&c))receiver=CreateWindowExW(0,c.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,c.hInstance,this);
    }
    ~AssistantKey(){if(receiver)DestroyWindow(receiver);}
    void refresh(const zapset::Settings &prefs,int history){
        auto key=zapset::assistantKey();
        bool allowed=key&&key!=prefs.marks&&key!=prefs.clip&&key!=history;
        bool ok=binding.update(allowed?key:0);
        if(conflict){if(allowed&&ok)ResetEvent(conflict.h);else SetEvent(conflict.h);}
    }
    void open(const fs::path &image){
        if(!zaplib::history::availableDesktop())return;
        auto front=GetForegroundWindow();
        if(!front||GetPropW(front,L"ZapIME.RecordShortcut"))return;
        GUITHREADINFO info{sizeof(info)};
        if(!GetGUIThreadInfo(0,&info)||info.hwndMenuOwner||info.hwndCapture)return;
        auto field=info.hwndFocus;
        if(field&&GetPropW(field,L"ZapIME.RecordShortcut")){
            PostMessageW(field,zapset::recordedAssistant,binding.code(),0);
            return;
        }
        // Reopen the same conversation without capturing a new selection.
        if(auto current=FindWindowW(zapassistant::windowClass,nullptr)){
            Handle owner;
            if(zaplib::instance::peer(current,owner,0)){
                AllowSetForegroundWindow(GetProcessId(owner.h));
                SetForegroundWindow(current);
                PostMessageW(current,zapassistant::wake,0,0);return;
            }
        }
        DWORD_PTR stamp=0;
        if(field&&GetAncestor(field,GA_ROOT)==front){
            auto sink=endpoint(GetWindowThreadProcessId(field,nullptr));
            if(sink&&!SendMessageTimeoutW(sink,zapassistant::capture,reinterpret_cast<WPARAM>(field),0,
                           SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,350,&stamp))stamp=0;
        }
        // No selected text, query, credentials or document title in argv.
        auto cmd=L"\""+image.wstring()+L"\" --assistant "+std::to_wstring(reinterpret_cast<uintptr_t>(front))+
            L" "+std::to_wstring(reinterpret_cast<uintptr_t>(field))+L" "+std::to_wstring(stamp);
        STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION process{};
        if(CreateProcessW(image.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                image.parent_path().c_str(),&si,&process)){
            AllowSetForegroundWindow(process.dwProcessId);
            CloseHandle(process.hThread);CloseHandle(process.hProcess);
        }
    }
};

inline int run(){
    wchar_t buf[32768]{};
    auto size=GetModuleFileNameW(nullptr,buf,32768);
    if(!size||size>=32768)return 2;
    const fs::path image(buf),dir=image.parent_path();
    const auto name=L"Local\\ZapIME.Quick."+dir.filename().wstring()+L".stop";
    Handle stop(CreateEventW(nullptr,TRUE,FALSE,name.c_str()));
    if(!stop)return 3;
    if(GetLastError()==ERROR_ALREADY_EXISTS)return 0;
    Handle conflict(CreateEventW(nullptr,TRUE,FALSE,zapset::shortcutConflict));
    Origin origin;
    Json result;
    zapui::QuickClipboard popup([&](Json op){ result=std::move(op); });
    popup.guardOrigin([&]{return popup.ownsFocus()&&origin.sameSelection()&&popup.ownsFocus();});
    // The isolated installer gate observes only phase numbers, never HWNDs,
    // caret positions, queries or clipboard contents.
    wchar_t runId[32]{},fixture[32]{},runner[32]{};
    auto n=GetEnvironmentVariableW(L"GITHUB_RUN_ID",runId,32);
    const bool probe=n&&n<32&&wcsspn(runId,L"0123456789")==n&&
        GetEnvironmentVariableW(L"ZAPIME_EMPTY_ZH_FIXTURE",fixture,32)==n&&!wcscmp(fixture,runId)&&
        GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT",runner,32)==13&&!wcscmp(runner,L"github-hosted");
    auto trace=[&](uintptr_t phase){if(probe)popup.probeStage(phase);};
    auto restore=[&]{
        // SetForegroundWindow is asynchronous across input queues. Allow
        // activation to finish, without targeting another field or writing twice.
        const auto until=GetTickCount64()+250;
        do {
            if(!origin.root||!IsWindow(origin.root))return false;
            auto foreground=GetForegroundWindow();
            if(foreground&&foreground!=origin.root&&!popup.ownsFocus())return false;
            if(foreground==origin.root){
                DWORD_PTR sync=0;
                if(!origin.send(WM_NULL,0,0,sync))return false;
                if(origin.current())return true;
                GUITHREADINFO info{sizeof(info)};
                if(GetGUIThreadInfo(0,&info)&&info.hwndFocus&&info.hwndFocus!=origin.root&&
                   info.hwndFocus!=origin.field)return false;
            }
            if(WaitForSingleObject(stop.h,8)!=WAIT_TIMEOUT)return false;
        }while(GetTickCount64()<until);
        return false;
    };
    auto done=[&]{
        if(result.is_null())return;
        const auto event=std::exchange(result,Json{});
        const auto kind=event.value("kind","");
        if(kind=="manageClip"){manage(image);return;}
        if(kind!="paste"&&kind!="changed"){trace(2);return;}
        trace(3);
        if(!restore()){trace(4);return;}
        auto fail=[&](const wchar_t *message){popup.message(origin.field,origin.anchor,message);};
        if(kind=="changed"){fail(L"原插入点已变化，未粘贴");trace(5);return;}
        Origin nowField;
        if(!nowField.identify()||origin.field!=nowField.field||origin.thread!=nowField.thread||
           origin.pid!=nowField.pid||!EqualRect(&origin.bounds,&nowField.bounds)){trace(6);return;}
        if(!origin.sameSelection()){fail(L"原插入点已变化，未粘贴");trace(7);return;}
        if(!EqualRect(&origin.anchor,&nowField.anchor)){fail(L"原光标已移动，未粘贴");trace(8);return;}
        trace(9);
        const auto text=zaplib::wide(event.at("text").get<std::string>());
        const auto expires=event.at("expires").get<uint64_t>();
        FILETIME ft{};GetSystemTimeAsFileTime(&ft);
        const uint64_t now=(((uint64_t(ft.dwHighDateTime)<<32)|ft.dwLowDateTime)-116444736000000000ULL)/10000;
        if(text.empty()||text.find(L'\0')!=text.npos||(expires&&expires<=now)){fail(L"记录已失效，未粘贴");return;}
        if(!zaplib::history::availableDesktop()||!origin.sameSelection()||!origin.current()){trace(10);return;}
        DWORD_PTR value=0;
        if(!origin.send(EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(text.c_str()),value)||
           !origin.send(WM_GETTEXTLENGTH,0,0,value)||value!=origin.length+text.size())
        {
            fail(L"请核对原文，不会自动重发");
            trace(11);
        } else trace(12);
    };
    Handle changed(CreateEventW(nullptr,FALSE,FALSE,routeChanged));
    if(!changed)return 4;
    FocusChanges hooks(changed.h);
    Binding binding,recover(0x4000);
    AssistantKey assistant;
    Handle recoveryConflict(CreateEventW(nullptr,TRUE,FALSE,zapjournal::conflictName));
    ULONGLONG cleanAt=0;
    int desired=0;
    auto bind=[&]{
        if(binding.update(desired)){
            if(conflict&&binding.code())ResetEvent(conflict.h);
        }else if(conflict)SetEvent(conflict.h);
    };
    ULONGLONG reload=0;
    auto refresh=[&]{
        if(!sameName(activeManagerDir(dir.parent_path()),dir))return false;
        auto value=zapset::load();
        if(value.contains("error"))return true;
        auto prefs=value.get<zapset::Settings>();
        popup.configure(prefs.theme);
        desired=prefs.clip;
        bind();
        try{
            auto p=zapjournal::readPolicy();
            int key=p.history?p.key:0;
            bool ok=recover.update(key);
            assistant.refresh(prefs,p.key);
            if(recoveryConflict){
                if(ok)ResetEvent(recoveryConflict.h);else SetEvent(recoveryConflict.h);
            }
            if(GetTickCount64()>=cleanAt){
                cleanAt=GetTickCount64()+60000;
                zapjournal::expire();
            }
        }catch(...){recover.update(0);}
        return true;
    };
    auto invoke=[&]{
        if(popup.activeList()){popup.close();return;}
        popup.close();
        origin={};
        if(!zaplib::history::availableDesktop()||!origin.identify()||legacyForeground()||origin.route(binding.code()))return;
        if(!origin.eligible()) {
            popup.message(origin.field,origin.anchor,L"此处无法安全粘贴");
            return;
        }
        auto root=zaplib::root();
        popup.open(origin.field,origin.anchor,{{"resources",(dir/L"EngineResources").u8string()},
                    {"data",(root/L"data").u8string()},{"cache",(root/L"cache").u8string()},{"private",true}},true);
        trace(1);
    };
    for(;;){
        auto now=GetTickCount64();
        if(now>=reload){
            if(!refresh())break;
            reload=now+1000;
        }
        HANDLE events[]={stop.h,changed.h};
        auto left=reload>now?static_cast<DWORD>(reload-now):0;
        auto wait=MsgWaitForMultipleObjectsEx(2,events,hooks.watching()?left:std::min<DWORD>(left,60),
                                              QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(wait==WAIT_OBJECT_0||wait==WAIT_FAILED)break;
        if(wait==WAIT_OBJECT_0+1||wait==WAIT_TIMEOUT)bind();
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            if(msg.message==WM_QUIT)return 0;
            if(msg.message==WM_HOTKEY){
                auto capture=GetForegroundWindow();
                if(capture&&GetPropW(capture,L"ZapIME.RecordShortcut")&&
                   (binding.accepts(msg)||recover.accepts(msg)||assistant.binding.accepts(msg))){
                    int code=binding.accepts(msg)?binding.code():recover.accepts(msg)?recover.code():assistant.binding.code();
                    PostMessageW(capture,zapset::recordedAssistant,code,0);
                    continue;
                }
                if(binding.accepts(msg))invoke();
                else if(assistant.binding.accepts(msg))assistant.open(image);
                else if(recover.accepts(msg)){
                    // Only TSF can confirm the current input scope. A native
                    // window class alone cannot disprove a private field.
                    Origin editor;
                    if(zaplib::history::availableDesktop()&&editor.identify()&&!editor.route(recover.code()))
                        popup.message(editor.field,editor.anchor,L"请切回闪电，或从输入历史复制");
                }
            }else DispatchMessageW(&msg);
            done();
        }
    }
    return 0;
}
} // namespace zapquick
