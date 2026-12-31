// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "FluentHost.h"
#include "ManagerInstance.h"
#include "ManagerRoute.h"
#include "ClipboardHistory.h"
#include "Settings.h"
#include "AssistantBridge.h"
#include "QuickRouting.h"
#include <utility>
#include <dwmapi.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#pragma comment(lib,"dwmapi.lib")
#pragma comment(lib,"oleaut32.lib")

// A short-lived, single-instance WinUI island in its own verified host.
// Neither the resident hotkey worker nor a TSF client loads the model vault.
namespace zapassistant {
using zapipc::Handle;
using zapipc::Json;
constexpr UINT finish=WM_APP+212, resize=WM_APP+213;
inline HWND window=nullptr;
inline HWND origin=nullptr,field=nullptr;
inline HWND sink=nullptr;
inline DWORD pid=0,thread=0;
inline ULONG_PTR ticket=0;
inline bool transferring=false,invalid=false;
inline std::string target;
inline bool blocked=false,initialized=false,expanded=false;
inline int theme=0;
inline bool focused(){
    GUITHREADINFO gui{sizeof(gui)};
    return origin&&field&&GetForegroundWindow()==origin&&GetAncestor(field,GA_ROOT)==origin&&
        GetGUIThreadInfo(0,&gui)&&gui.hwndFocus==field&&!gui.hwndCapture&&!gui.hwndMenuOwner;
}
// The TSF store can lose the selection on blur without the renderer doing
// so. Keep an independent, text-free reference to that exact edit control
// and selection in the short-lived assistant. Never enumerate the page.
struct BrowserSelection {
    Microsoft::WRL::ComPtr<IUIAutomation> automation;
    Microsoft::WRL::ComPtr<IUIAutomationElement> editor;
    Microsoft::WRL::ComPtr<IUIAutomationTextRange> original;
    // Select-all in a rich editor can end on the enclosing element. Walk
    // back and forward on a clone so Select targets the last character's
    // trailing edge. No text retrieval, document scan or live selection edit.
    static bool characterEnd(IUIAutomationTextRange *range,IUIAutomationTextRange **out){
        using Microsoft::WRL::ComPtr;
        constexpr auto start=TextPatternRangeEndpoint_Start,end=TextPatternRangeEndpoint_End;
        ComPtr<IUIAutomationTextRange> edge;
        int moved=0,order=0;
        if(range->Clone(&edge)!=S_OK||!edge||
           edge->MoveEndpointByUnit(end,TextUnit_Character,-1,&moved)!=S_OK||moved!=-1||
           edge->MoveEndpointByUnit(end,TextUnit_Character,1,&moved)!=S_OK||moved!=1||
           edge->CompareEndpoints(end,range,end,&order)!=S_OK||order>0||
           edge->MoveEndpointByRange(start,edge.Get(),end)!=S_OK)return false;
        *out=edge.Detach();
        return true;
    }
    bool selected(IUIAutomationTextRange *expected,IUIAutomationTextRange *edge=nullptr){
        using Microsoft::WRL::ComPtr;
        ComPtr<IUIAutomationElement> item;
        ComPtr<IUIAutomationTextPattern> pattern;
        ComPtr<IUIAutomationTextRangeArray> selections;
        ComPtr<IUIAutomationTextRange> current;
        BOOL flag=FALSE;
        CONTROLTYPEID type=0;
        int owner=0,n=0,order=0;
        if(!focused()||automation->GetFocusedElement(&item)!=S_OK||!item||
           item->get_CurrentProcessId(&owner)!=S_OK||static_cast<DWORD>(owner)!=pid||
           item->get_CurrentControlType(&type)!=S_OK||type!=UIA_EditControlTypeId||
           item->get_CurrentIsPassword(&flag)!=S_OK||flag||
           item->get_CurrentIsEnabled(&flag)!=S_OK||!flag||
           item->get_CurrentHasKeyboardFocus(&flag)!=S_OK||!flag||
           (editor&&(automation->CompareElements(item.Get(),editor.Get(),&flag)!=S_OK||!flag))||
           item->GetCurrentPatternAs(UIA_TextPatternId,IID_PPV_ARGS(&pattern))!=S_OK||!pattern||
           pattern->GetSelection(&selections)!=S_OK||!selections||
           selections->get_Length(&n)!=S_OK||n!=1||selections->GetElement(0,&current)!=S_OK||!current)return false;
        if(expected){
            if(current->Compare(expected,&flag)!=S_OK)return false;
            if(flag)return focused();
            // Only the post-Select caret may have an equivalent representation.
            // The original non-empty selection always requires exact equality.
            if(!edge||current->CompareEndpoints(TextPatternRangeEndpoint_Start,current.Get(),
                    TextPatternRangeEndpoint_End,&order)!=S_OK||order!=0)return false;
            if(current->Compare(edge,&flag)!=S_OK)return false;
            if(flag)return focused();
            ComPtr<IUIAutomationTextRange> normalized;
            return characterEnd(current.Get(),&normalized)&&normalized->Compare(edge,&flag)==S_OK&&flag&&focused();
        }
        if(current->CompareEndpoints(TextPatternRangeEndpoint_Start,current.Get(),
                                     TextPatternRangeEndpoint_End,&order)!=S_OK||order>=0||
           current->Clone(&original)!=S_OK||!original||!focused())return false;
        editor=item;
        return true;
    }
    bool bind(){
        if(FAILED(CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&automation)))||!automation)return false;
        // A first accessibility request can precede Chromium's edit provider.
        const auto until=GetTickCount64()+300;
        do{
            if(selected(nullptr))return true;
            if(!focused())return false;
            Sleep(15);
        }while(GetTickCount64()<until);
        return false;
    }
    bool agrees(const Frame &frame){
        // Called only on explicit attachment, after the TSF privacy check.
        if(!selected(original.Get()))return false;
        BSTR sample=nullptr;
        auto hr=original->GetText(static_cast<int>(maxSelection+1),&sample);
        const bool same=hr==S_OK&&sample&&SysStringLen(sample)==frame.size&&
                        !wmemcmp(sample,frame.text,frame.size);
        if(sample){SecureZeroMemory(sample,SysStringByteLen(sample));SysFreeString(sample);}
        return same&&focused();
    }
    // After foreground activation a rich editor may still restore its
    // select-all range. An early UIA Select can succeed but have no effect.
    // Wait only on the assistant thread, before the one-shot TSF check.
    template<class Uninterrupted> bool settled(Uninterrupted uninterrupted){
        const auto until=GetTickCount64()+350;
        do{
            Sleep(35);
            if(!uninterrupted()||!selected(original.Get())||!uninterrupted())return false;
        }while(GetTickCount64()<until);
        return true;
    }
    bool collapse(){
        Microsoft::WRL::ComPtr<IUIAutomationTextRange> point,edge;
        if(!selected(original.Get())||original->Clone(&point)!=S_OK||!point||
           point->MoveEndpointByRange(TextPatternRangeEndpoint_Start,original.Get(),
                                      TextPatternRangeEndpoint_End)!=S_OK)return false;
        int order=0;
        if(characterEnd(original.Get(),&edge)&&
           (edge->CompareEndpoints(TextPatternRangeEndpoint_End,original.Get(),
                TextPatternRangeEndpoint_Start,&order)!=S_OK||order<=0))return false;
        auto targetPoint=edge?edge.Get():point.Get();
        if(!selected(original.Get())||targetPoint->Select()!=S_OK)return false;
        // Await renderer acknowledgement on the popup thread only. Never
        // repeat Select or SetText. The TSF write checks the fixed end too.
        const auto until=GetTickCount64()+350;
        do{
            if(!focused())return false;
            if(selected(point.Get(),edge.Get()))return true;
            if(!selected(original.Get()))return selected(point.Get(),edge.Get());
            Sleep(10);
        }while(GetTickCount64()<until);
        return false;
    }
};
inline BrowserSelection browser;
// The editor and the XAML island use different input queues. Foreground
// ownership alone can precede the editor's WM_SETFOCUS and TSF activation.
inline bool activateOrigin(){
    if(!SetForegroundWindow(origin))return false;
    const auto until=GetTickCount64()+300;
    do{
        HWND front=GetForegroundWindow();
        if(front&&front!=origin&&front!=window)return false;
        if(front==origin){
            DWORD_PTR reply=0;
            if(!SendMessageTimeoutW(origin,WM_NULL,0,0,SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,150,&reply))return false;
            if(focused())return true;
            GUITHREADINFO gui{sizeof(gui)};
            if(GetGUIThreadInfo(0,&gui)&&gui.hwndFocus&&gui.hwndFocus!=origin&&gui.hwndFocus!=field)return false;
        }
        Sleep(5);
    }while(GetTickCount64()<until);
    return false;
}
inline void transferStage(uintptr_t phase){
    if(field&&GetPropW(field,L"ZapIME.ActivationProbe"))
        SetPropW(window,L"ZapIME.AssistantPhase",reinterpret_cast<HANDLE>(phase));
}
inline void drop(){
    auto stamp=std::exchange(ticket,0);
    if(stamp>denied&&sink)PostMessageW(sink,release,0,static_cast<LPARAM>(stamp));
}
inline void inspect(){
    if(!focused()){drop();return;}
    blocked=ticket==denied||GetPropW(field,L"ZapIME.PrivateEdit")!=nullptr;
    wchar_t type[80]{};
    if(!GetClassNameW(field,type,80)){drop();return;}
    if(!_wcsicmp(type,L"Edit")||!_wcsnicmp(type,L"RichEdit",8)||!_wcsnicmp(type,L"WindowsForms10.EDIT.",20)){
        DWORD_PTR mask=0;
        if((GetWindowLongPtrW(field,GWL_STYLE)&ES_PASSWORD)||
           !SendMessageTimeoutW(field,EM_GETPASSWORDCHAR,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,150,&mask)||mask)
            blocked=true;
    }
    if(blocked||ticket<=denied){drop();return;}
    thread=GetWindowThreadProcessId(field,&pid);
    sink=zapquick::endpoint(thread);
    Handle app(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if(!sink||!app||((ticket&1)&&chromium(field)&&!browser.bind())){drop();return;}
    try{
        auto name=std::filesystem::path(zaplib::instance::image(app.h)).stem().wstring();
        if(name.empty()||name.size()>96){drop();return;}
        target=zaplib::utf8(name);
    }catch(...){drop();}
}
inline Json transact(bool reading,const wchar_t *value){
    transferStage(reading?10:20);
    if(blocked||invalid||!ticket||transferring||!sink||GetForegroundWindow()!=window||
       !zaplib::history::availableDesktop())return false;
    Shared shared;
    shared.memory.reset(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Frame),nullptr));
    if(!shared.map())return false;
    auto frame=shared.frame;
    if(!reading){
        size_t n=value?wcslen(value):0;
        if(!n||n>maxAnswer)return false;
        memcpy(frame->text,value,n*sizeof(WCHAR));
        frame->size=static_cast<ULONG>(n);
    }
    DWORD owner=0;
    if(GetWindowThreadProcessId(field,&owner)!=thread||owner!=pid||zapquick::endpoint(thread)!=sink||
       !IsWindowVisible(field)||!IsWindowEnabled(field)||GetAncestor(field,GA_ROOT)!=origin)return false;
    transferring=true;
    struct Guard{
        ~Guard(){
            RemovePropW(window,channelName);
            if(GetForegroundWindow()==origin)SetForegroundWindow(window);
            transferring=false;
        }
    } guard;
    transferStage(reading?11:21);
    LASTINPUTINFO input{sizeof(input)};
    if(browser.original&&!GetLastInputInfo(&input))return false;
    auto uninterrupted=[&]{
        LASTINPUTINFO current{sizeof(current)};
        return focused()&&!invalid&&ticket&&GetLastInputInfo(&current)&&current.dwTime==input.dwTime;
    };
    if(!activateOrigin())return false;
    if(!focused()||!SetPropW(window,channelName,shared.memory.h))return false;
    const bool web=browser.original!=nullptr;
    if(web){
        transferStage(30);
        if(!browser.selected(browser.original.Get())||!uninterrupted()){drop();return false;}
        if(!reading){
            if(!browser.settled(uninterrupted)){drop();return false;}
            transferStage(31);
            InterlockedExchange(&frame->state,webCheck);
            DWORD_PTR checked=0;
            auto done=SendMessageTimeoutW(sink,transfer,reinterpret_cast<WPARAM>(window),
                static_cast<LPARAM>(ticket),SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,900,&checked);
            LONG result=InterlockedExchange(&frame->state,idle);
            if(!done||!checked||result!=ok){drop();return false;}
            transferStage(32);
            if(!uninterrupted()||!browser.collapse()){drop();return false;}
        }
        if(!uninterrupted()){drop();return false;}
    }
    transferStage(reading?12:22);
    InterlockedExchange(&frame->state,web?(reading?webRead:webInsert):(reading?zapassistant::read:zapassistant::insert));
    DWORD_PTR reply=0;
    auto done=SendMessageTimeoutW(sink,transfer,reinterpret_cast<WPARAM>(window),static_cast<LPARAM>(ticket),
        SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,900,&reply);
    LONG result=InterlockedExchange(&frame->state,idle);
    transferStage((reading?100:200)+(done?0:20)+(reply?0:10)+result);
    if(!done||!reply){
        drop();return reading?Json(false):Json(nullptr);
    }
    if(!reading){
        drop();
        if(result==ok){origin=nullptr;return true;}
        return result==uncertain?Json(nullptr):Json(false);
    }
    if(result==tooLarge){drop();return 1;}
    if(result!=ok||!frame->size||frame->size>maxSelection||!focused()||
       (web&&!browser.agrees(*frame))){drop();return false;}
    auto content=zaplib::utf8(std::wstring(frame->text,frame->size));
    SecureZeroMemory(frame->text,sizeof(frame->text));
    return content;
}
inline void fit(bool first){
    RECT from{};GetWindowRect(first?origin:window,&from);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(first?origin:window,MONITOR_DEFAULTTONEAREST),&mi);
    auto work=mi.rcWork;
    auto dpi=GetDpiForWindow(window);
    auto px=[dpi](int value){return MulDiv(value,dpi,96);};
    int width=std::min<int>(work.right-work.left,px(664));
    int height=std::min<int>(work.bottom-work.top,px(expanded?590:452));
    auto x=first?work.right-width-px(48):from.left;
    auto y=first?work.top+(work.bottom-work.top-height)/2:from.top+(from.bottom-from.top-height)/2;
    SetWindowPos(window,nullptr,std::clamp<LONG>(x,work.left,work.right-width),
        std::clamp<LONG>(y,work.top,work.bottom-height),width,height,SWP_NOZORDER|SWP_NOACTIVATE);
}
inline void render(){
    RECT bounds{};GetClientRect(window,&bounds);
    if(!zaplib::fluent::publish(window,bounds.right,bounds.bottom,reinterpret_cast<const char*>(1)))
        PostMessageW(window,finish,0,0);
}
inline LRESULT CALLBACK proc(HWND h,UINT message,WPARAM w,LPARAM l){
    if(message==WM_DESTROY){PostQuitMessage(0);return 0;}
    if(!initialized)return DefWindowProcW(h,message,w,l);
    switch(message){
    case WM_CLOSE:zaplib::fluent::publish(h,-2,1,nullptr);return 0;
    case WM_SIZE:render();return 0;
    case WM_DPICHANGED:{
        auto pos=reinterpret_cast<RECT*>(l);
        SetWindowPos(h,nullptr,pos->left,pos->top,pos->right-pos->left,pos->bottom-pos->top,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_ACTIVATE:
        if(LOWORD(w)!=WA_INACTIVE)PostMessageW(h,wake,0,0);
        else if(!transferring&&ticket>denied&&GetAncestor(reinterpret_cast<HWND>(l),GA_ROOTOWNER)!=window){
            invalid=true;drop();
            zaplib::fluent::publish(h,-2,3,nullptr);
        }
        break;
    case wake:zaplib::fluent::publish(h,-2,2,nullptr);return 0;
    case resize:if(expanded!=(w!=0)){expanded=w!=0;fit(false);}return 0;
    case finish:{
        initialized=false;drop();
        bool restore=w&&!invalid&&origin&&IsWindow(origin)&&GetForegroundWindow()==window;
        zaplib::fluent::publish(nullptr,0,0,nullptr);
        if(restore)SetForegroundWindow(origin);
        DestroyWindow(h);return 0;
    }
    }
    return DefWindowProcW(h,message,w,l);
}
inline int loop(zaplib::fluent::Publish){
    WNDCLASSW c{};c.hInstance=GetModuleHandleW(nullptr);c.lpfnWndProc=proc;c.lpszClassName=windowClass;
    c.hIcon=LoadIconW(c.hInstance,MAKEINTRESOURCEW(101));c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&c))return 1;
    RECT start{};GetWindowRect(origin,&start);
    window=CreateWindowExW(WS_EX_CONTROLPARENT|WS_EX_TOOLWINDOW,windowClass,L"闪电助手",
        WS_POPUP|WS_CLIPCHILDREN,start.left,start.top,1,1,nullptr,nullptr,c.hInstance,nullptr);
    if(!window)return 1;
    // Also excludes assistant prompts from the input journal and learning.
    if(!SetPropW(window,zaplib::instance::ready,reinterpret_cast<HANDLE>(1)))return 1;
    int round=2;DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&round,sizeof(round));
    fit(true);render();initialized=true;
    ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);
    MSG msg{};BOOL ok;
    while((ok=GetMessageW(&msg,nullptr,0,0))>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return ok<0?1:0;
}
int run(HWND root,HWND editor,ULONG_PTR stamp){
    if(zapipc::routeManager(false)||!zaplib::history::availableDesktop())return 2;
    Handle gate(CreateMutexW(nullptr,FALSE,L"Local\\ZapIME.Assistant.Window.v1"));
    if(!gate)return 2;
    auto until=GetTickCount64()+5000;
    for(;;){
        auto state=WaitForSingleObject(gate.h,0);
        if(state==WAIT_OBJECT_0||state==WAIT_ABANDONED)break;
        if(state!=WAIT_TIMEOUT||GetTickCount64()>=until)return 2;
        HWND other=FindWindowW(windowClass,nullptr);
        Handle process;
        if(other&&zaplib::instance::peer(other,process,0)){
            AllowSetForegroundWindow(GetProcessId(process.h));
            SetForegroundWindow(other);PostMessageW(other,wake,0,0);
            return 0;
        }
        Sleep(30);
    }
    if(FAILED(OleInitialize(nullptr)))return 1;
    struct End{~End(){browser={};OleUninitialize();}} cleanup;
    origin=root;field=editor;ticket=stamp;
    if((root||editor)&&root!=GetForegroundWindow())return 2;
    auto prefs=zapset::load();
    if(!prefs.contains("error"))theme=prefs.value("theme",0);
    inspect();
    auto result=zaplib::fluent::launch(loop);
    drop();return result;
}
inline Json action(int id,const wchar_t *value){
    switch(id){
    case 0:return {{"theme",theme},{"key",zaplib::utf8(zapset::keyName(zapset::assistantKey()))},
                   {"blocked",blocked},{"target",target},{"selection",ticket>denied&&(ticket&1)!=0}};
    case 1:PostMessageW(window,finish,1,0);return true;
    case 2:PostMessageW(window,resize,value&&*value,0);return true;
    case 3:{
        auto image=zaplib::instance::image(GetCurrentProcess());
        auto cmd=L"\""+image+L"\" --models";
        STARTUPINFOW info{sizeof(info)};PROCESS_INFORMATION p{};
        if(!CreateProcessW(image.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
            std::filesystem::path(image).parent_path().c_str(),&info,&p))return false;
        AllowSetForegroundWindow(p.dwProcessId);CloseHandle(p.hThread);CloseHandle(p.hProcess);return true;
    }
    case 4:
        if(value&&!blocked&&zaplib::history::availableDesktop())return zaplib::history::copyAnswer(window,value);
        return false;
    case 5:return transact(true,nullptr);
    case 6:return transact(false,value);
    default:return false;
    }
}
}
extern "C" __declspec(dllexport) char* __cdecl ZapAssistant(int id,const wchar_t *value){
    try{
        auto bytes=zapassistant::action(id,value).dump();
        auto buf=static_cast<char*>(CoTaskMemAlloc(bytes.size()+1));
        if(buf)memcpy(buf,bytes.c_str(),bytes.size()+1);
        return buf;
    }catch(...){return nullptr;}
}
