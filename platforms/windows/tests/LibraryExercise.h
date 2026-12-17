// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../Library.h"
#include "../CandidateBar.h"
#include <tlhelp32.h>
#include <inputscope.h>
#include <iostream>
namespace exercise {
using zaplib::Json;
inline void expect(bool result,const char *stage){if(!result)throw std::runtime_error(stage);}
inline void isolate(){
    GUID id{};wchar_t text[40]{};
    expect(CoCreateGuid(&id)==S_OK&&StringFromGUID2(id,text,40)>0,"scope_id");
    std::wstring value;
    for(auto c:text)if(iswxdigit(c))value+=static_cast<wchar_t>(towlower(c));
    expect(value.size()==32&&SetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",value.c_str()),"scope_env");
}
inline uintptr_t prop(HWND h,const wchar_t *name){return h?reinterpret_cast<uintptr_t>(GetPropW(h,name)):0;}
inline HWND find(const wchar_t *type){
    HWND h=nullptr;
    while((h=FindWindowExW(nullptr,h,type,nullptr)))
        if(IsWindowVisible(h)&&prop(h,L"ZapIME.EditorPID")==GetCurrentProcessId())return h;
    return nullptr;
}
inline HWND manager(){
    for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,L"ZapIME.LibraryManager",nullptr));){
        DWORD pid=0;
        if(!GetWindowThreadProcessId(h,&pid)||!IsWindowVisible(h))continue;
        zapipc::Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
        PROCESSENTRY32W item{sizeof(item)};
        if(snap&&Process32FirstW(snap.h,&item))do{
            if(item.th32ProcessID==pid&&item.th32ParentProcessID==GetCurrentProcessId())return h;
        }while(Process32NextW(snap.h,&item));
    }
    return nullptr;
}
inline void send(HWND h,UINT msg,WPARAM w=0,LPARAM l=0){
    DWORD_PTR out=0;
    expect(h&&SendMessageTimeoutW(h,msg,w,l,SMTO_ABORTIFHUNG,1500,&out),"window_message");
}
inline void mouse(HWND h,int x,int y,bool right=false){
    expect(h&&prop(h,L"ZapIME.EditorPID")==GetCurrentProcessId(),"popup_owner");
    RECT rect{};GetClientRect(h,&rect);auto dpi=GetDpiForWindow(h);int pad=zapui::px(16,dpi);
    LPARAM pos=MAKELPARAM((x<0?rect.right-pad:pad)+zapui::px(x,dpi),pad+zapui::px(y,dpi));
    send(h,right?WM_RBUTTONDOWN:WM_LBUTTONDOWN,right?MK_RBUTTON:MK_LBUTTON,pos);
    send(h,right?WM_RBUTTONUP:WM_LBUTTONUP,0,pos);
}
inline Json db(Json op){
    auto r=zaplib::request(op);expect(!r.contains("error"),"isolated_database");return r;
}
template<class Key,class Pump,class Body,class Candidate,class Save>
void run(HWND edit,Key key,Pump pump,Body body,Candidate candidate,Save testSave){
    expect(zaplib::root().parent_path().filename()==L"isolated","scope_required");
    auto wait=[&](auto fn,const char *stage){
        auto end=GetTickCount64()+3000;
        while(!fn()){
            if(GetTickCount64()>=end){
                for(HWND h=nullptr;(h=FindWindowExW(HWND_MESSAGE,h,L"STATIC",nullptr));){
                    DWORD pid=0;
                    if(GetWindowThreadProcessId(h,&pid)==GetCurrentThreadId()&&pid==GetCurrentProcessId())
                        std::cout<<"library_probe stage="<<prop(h,L"ZapIME.Stage")<<" fault="<<prop(h,L"ZapIME.ServiceFailure")<<"\n";
                }
                std::cout<<"library_probe candidate="<<(candidate()!=nullptr)<<" quick="<<(find(L"ZapIME.QuickClipboard")!=nullptr)<<"\n";
                throw std::runtime_error(stage);
            }
            pump(25);
        }
    };
    auto type=[&](std::string s){for(char ch:s)key(static_cast<WORD>(ch));};
    auto first=[&](const wchar_t *term){
        wchar_t title[512]{};auto h=candidate();if(h)GetWindowTextW(h,title,512);
        return std::wstring(title).find(std::wstring(L"1 ")+term+L"  ")==0;
    };
    auto words=[](const char *code){return db({{"op","lookup"},{"code",code}}).at("rows");};
    auto list=[](const char *kind){return db({{"op","list"},{"kind",kind}}).at("rows");};
    std::wstring prefix=body();
    db({{"op","add"},{"kind","word"},{"text","闪电验收"},{"code","csy"}});
    db({{"op","add"},{"kind","clip"},{"text","其他文本"}});
    db({{"op","add"},{"kind","clip"},{"text","你好，会议室见。"}});
    type("CSY");wait([&]{return first(L"闪电验收");},"manual_first");
    key(VK_SPACE);prefix+=L"闪电验收";expect(body()==prefix,"manual_commit");
    type("NIHAO");key('1');prefix+=L"你好";expect(body()==prefix,"learn_commit");
    wait([&]{auto r=words("nihao");return !r.empty()&&r[0].at("learned")==true;},"confirmed_learning");
    auto stamp=db({{"op","lookup"},{"code","nihao"}})["version"];
    const auto scope=reinterpret_cast<HRESULT(WINAPI*)(HWND,InputScope)>(
        GetProcAddress(GetModuleHandleW(L"msctf.dll"),"SetInputScope"));
    expect(scope&&scope(edit,IS_PRIVATE)==S_OK,"private_scope");pump(100);
    type("CSY");expect(!first(L"闪电验收"),"private_candidate");key(VK_ESCAPE);
    type("NIHAO");key('1');expect(scope(edit,IS_DEFAULT)==S_OK,"restore_scope");pump(100);prefix+=L"你好";
    expect(body()==prefix&&db({{"op","lookup"},{"code","nihao"}})["version"]==stamp,"private_learning");
    std::cout<<"PASS W4 exact personal candidate, confirmed learning and private exclusion\n";
    auto menu=[](){return find(L"ZapIME.CandidateMenu");};
    auto right=[&]{
        mouse(candidate(),32,23,true);
        wait([&]{return prop(menu(),L"ZapIME.MenuMode")==1;},"candidate_context_menu");
        pump(80);expect(body()==prefix+L"nihao","right_click_commit");
    };
    type("NIHAO");right();key(VK_ESCAPE);
    expect(!menu()&&first(L"你好")&&body()==prefix+L"nihao","escape_only_menu");
    right();mouse(menu(),48,55);
    wait([&]{return prop(menu(),L"ZapIME.MenuMode")==2&&words("nihao").at(0).at("pinned")==true;},"pin_candidate");
    mouse(menu(),-39,22);
    wait([&]{return words("nihao").at(0).at("pinned")==false;},"undo_candidate");
    key(VK_ESCAPE);expect(body()==prefix&&!candidate(),"cancel_after_undo");
    std::cout<<"PASS W4 candidate right click, Escape, pin and undo\n";
    auto quick=[](){return find(L"ZapIME.QuickClipboard");};
    auto ready=[&]{return prop(quick(),L"ZapIME.ClipboardReady")!=0;};
    auto open=[&]{
        expect(GetFocus()==edit&&GetForegroundWindow()==GetAncestor(edit,GA_ROOT),"chord_focus");
        INPUT keys[6]{};WORD vk[]={VK_LCONTROL,VK_LSHIFT,VK_OEM_1,VK_OEM_1,VK_LSHIFT,VK_LCONTROL};
        for(int i=0;i<6;++i){
            keys[i].type=INPUT_KEYBOARD;keys[i].ki.wVk=vk[i];
            keys[i].ki.wScan=static_cast<WORD>(MapVirtualKeyW(vk[i],MAPVK_VK_TO_VSC));
            if(i>=3)keys[i].ki.dwFlags=KEYEVENTF_KEYUP;
        }
        expect(SendInput(6,keys,sizeof(INPUT))==6,"shortcut_input");
        wait(ready,"open_quick");expect(GetFocus()==edit&&prop(quick(),L"ZapIME.ClipboardRows")==3,"quick_two_rows");
    };
    open();type("NIHAO");
    wait([&]{return ready()&&prop(quick(),L"ZapIME.ClipboardComposing");},"search_composition");
    key(VK_SPACE);
    wait([&]{return ready()&&prop(quick(),L"ZapIME.ClipboardSearchLength")==2&&prop(quick(),L"ZapIME.ClipboardRows")==2;},"chinese_filter");
    expect(body()==prefix,"search_leaked");key(VK_RETURN);prefix+=L"你好，会议室见。";
    wait([&]{return !quick()&&body()==prefix;},"paste_once");
    open();auto old=list("clip").at(0);
    db({{"op","edit"},{"id",old.at("id")},{"rev",old.at("rev")},{"text","版本已改变"}});
    key(VK_RETURN);
    wait([&]{return ready()&&!prop(quick(),L"ZapIME.ClipboardSelected");},"stale_reselect");
    expect(body()==prefix,"stale_paste");key(VK_ESCAPE);wait([&]{return !quick();},"close_quick");
    open();SendMessageW(edit,EM_SETSEL,0,0);
    wait([&]{return !quick();},"caret_changed");expect(body()==prefix,"caret_paste");
    SendMessageW(edit,EM_SETSEL,static_cast<WPARAM>(-1),-1);pump(100);
    std::cout<<"PASS W5 independent Chinese search, single paste, stale record and caret change\n";
    open();mouse(quick(),-88,26);
    HWND m=nullptr;wait([&]{m=manager();return m!=nullptr;},"launch_manager");
    struct Close {HWND m;~Close(){if(manager()==m)PostMessageW(m,WM_CLOSE,0,0);}} close{m};
    auto rows=[&](int n){return prop(m,L"ZapIME.LibraryRows")==static_cast<uintptr_t>(n+1);};
    auto button=[&](HWND panel,int id){
        auto item=GetDlgItem(panel,id);
        wait([&]{return IsWindowVisible(item)&&IsWindowEnabled(item);},"button_ready");
        send(item,BM_CLICK);pump(100);
    };
    auto dialog=[&]{
        HWND d=nullptr;
        wait([&]{d=FindWindowW(L"ZapIME.LibraryDialog",nullptr);return d&&GetWindow(d,GW_OWNER)==m&&IsWindowVisible(d);},"dialog_owner");
        return d;
    };
    wait([&]{return rows(2)&&prop(m,L"ZapIME.LibraryPage")==2;},"clip_page");
    if(testSave()){
        button(m,103);
        wait([&]{return rows(3)&&list("clip").size()==3;},"explicit_save");
        std::cout<<"PASS W5 explicit clipboard save in hosted fixture\n";
    }
    button(m,1000);wait([&]{return list("clip").at(0).at("pinned")==true;},"pin_clip");
    button(m,1001);wait([&]{return list("favorite").size()==1;},"favorite_copy");
    button(m,108);button(dialog(),203);
    wait([&]{return rows(0)&&list("clip").empty()&&list("favorite").size()==1;},"clear_clip");
    button(m,101);wait([&]{return prop(m,L"ZapIME.LibraryPage")==1&&prop(m,L"ZapIME.LibraryRows");},"word_page");
    button(m,103);auto d=dialog();
    send(GetDlgItem(d,201),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"合成词条"));
    send(GetDlgItem(d,202),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"he cheng ci tiao"));
    button(d,203);
    wait([&]{return !IsWindow(d)&&words("hechengcitiao").size()==1;},"create_word");
    expect(body()==prefix,"manager_leaked");
    PostMessageW(m,WM_CLOSE,0,0);wait([&]{return !IsWindow(m);},"manager_exit");
    std::cout<<"PASS W4 W5 manager add word, pin, favorite and clear temporary only\n";
}
}
