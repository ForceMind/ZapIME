// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../Library.h"
#include "../Settings.h"
#include "../CandidateBar.h"
#include "../AccountPage.h"
#include <tlhelp32.h>
#include <inputscope.h>
#include <richole.h>
#include <tom.h>
#include <iostream>
namespace exercise {
using zaplib::Json;
inline void expect(bool result,const char *stage){if(!result)throw std::runtime_error(stage);}
// Use RichEdit's own paste operation without taking ownership of the clipboard.
inline void pasteFixture(HWND edit,const std::wstring &text){
    using Microsoft::WRL::ComPtr;
    ComPtr<IRichEditOle> ole;
    ComPtr<ITextDocument> doc;
    ComPtr<ITextSelection> sel;
    expect(SendMessageW(edit,EM_GETOLEINTERFACE,0,reinterpret_cast<LPARAM>(ole.GetAddressOf()))&&
           ole&&ole.As(&doc)==S_OK&&doc->GetSelection(&sel)==S_OK&&sel,"paste_selection");
    ComPtr<IDataObject> data;
    expect(SHCreateDataObject(nullptr,0,nullptr,nullptr,IID_PPV_ARGS(&data))==S_OK&&data,"paste_object");
    FORMATETC format{CF_UNICODETEXT,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM medium{};medium.tymed=TYMED_HGLOBAL;
    auto bytes=(text.size()+1)*sizeof(wchar_t);
    medium.hGlobal=GlobalAlloc(GMEM_MOVEABLE,bytes);
    auto buffer=GlobalLock(medium.hGlobal);
    if(!buffer){GlobalFree(medium.hGlobal);throw std::runtime_error("paste_allocate");}
    memcpy(buffer,text.c_str(),bytes);GlobalUnlock(medium.hGlobal);
    if(data->SetData(&format,&medium,TRUE)!=S_OK){
        ReleaseStgMedium(&medium);throw std::runtime_error("paste_data");
    }
    VARIANT value{};value.vt=VT_UNKNOWN;value.punkVal=data.Get();
    expect(sel->Paste(&value,CF_UNICODETEXT)==S_OK,"paste_text");
}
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
    auto r=zaplib::request(op);
    if(r.contains("error"))std::cerr<<"library_probe failed op="<<op.at("op")<<" code="<<r.at("error")<<"\n";
    expect(!r.contains("error"),"isolated_database");return r;
}
inline zapset::Settings preferences(){
    auto result=zapset::load();expect(!result.contains("error"),"settings_read");
    return result.get<zapset::Settings>();
}
inline zapset::Settings writePreferences(zapset::Settings draft){
    auto stored=zapset::save(draft);
    ++draft.revision;
    expect(stored==Json(draft)&&zapset::load()==stored,"settings_readback");
    return draft;
}
inline void combo(HWND focus,WORD vk,bool shift){
    GUITHREADINFO info{sizeof(info)};
    expect(focus&&GetGUIThreadInfo(0,&info)&&info.hwndFocus==focus&&
           GetForegroundWindow()==GetAncestor(focus,GA_ROOT),"shortcut_target");
    for(int mod:{VK_LWIN,VK_RWIN,VK_SHIFT,VK_CONTROL,VK_MENU})
        expect(GetAsyncKeyState(mod)>=0,"shortcut_modifier");
    INPUT keys[6]{};UINT n=0;
    auto sendKey=[&](WORD k,bool up){
        auto &entry=keys[n++];entry.type=INPUT_KEYBOARD;entry.ki.wVk=k;
        entry.ki.wScan=static_cast<WORD>(MapVirtualKeyW(k,MAPVK_VK_TO_VSC));
        if(up)entry.ki.dwFlags=KEYEVENTF_KEYUP;
    };
    sendKey(VK_LCONTROL,false);
    if(shift)sendKey(VK_LSHIFT,false);
    sendKey(vk,false);sendKey(vk,true);
    if(shift)sendKey(VK_LSHIFT,true);
    sendKey(VK_LCONTROL,true);
    expect(SendInput(n,keys,sizeof(INPUT))==n,"shortcut_send");
}
inline void accountViews(){
    using namespace zapaccountui;
    View view;
    view.read({{"status","unconfigured"}});
    expect(view.page==Page::login&&!view.signedIn(),"account_unconfigured_view");
    view.read({{"status","signedOut"}});expect(!view.any(),"account_initial_selection_empty");
    view.selection[0]=true;view.selection[2]=true;
    view.read({{"status","signedOut"}});expect(!view.selection[1],"account_poll_keeps_scope_draft");
    expect(view.login(false)==Json{{"op","login"},{"only",false},{"words",true},{"phrases",false},{"favorites",true}},"account_selected_scopes");
    expect(view.login(true)==Json{{"op","login"},{"only",true},{"words",false},{"phrases",false},{"favorites",false}},"account_only_login");
    view.read({{"status","waiting"}});expect(view.page==Page::waiting,"account_waiting_view");
    auto snapshot=Json{{"status","local"},{"account","SYNTHETIC_ACCOUNT"},{"words",false},{"phrases",false},{"favorites",false}};
    view.read(snapshot);
    expect(view.page==Page::home&&view.signedIn()&&!view.any()&&view.changeScope(1).at("phrases")==true,"account_local_scopes");
    snapshot["status"]="syncing";snapshot["words"]=true;snapshot["done"]=4;snapshot["total"]=9;
    view.read(snapshot);expect(view.page==Page::home&&view.any()&&view.state()=="syncing","account_progress_view");
    view.page=Page::devices;snapshot["status"]="synced";
    snapshot["devices"]=Json::array({{{"id","self"},{"self",true}},{{"id","other"},{"revoked",true}}});
    view.read(snapshot);expect(view.page==Page::devices&&view.devices().size()==2,"account_devices_view");
    snapshot["status"]="conflict";
    snapshot["conflict"]={{"id","synthetic_conflict"},{"version","v1"},{"kind",3},{"local","a"},{"remote","b"}};
    view.read(snapshot);
    expect(view.page==Page::conflict&&view.resolution().at("choice")=="both"&&view.resolution().at("version")=="v1","account_keep_both_default");
    view.back();view.read(snapshot);expect(view.page==Page::home,"account_conflict_defer");
    view.review();view.choice="local";snapshot["conflict"]["version"]="v2";
    view.read(snapshot);expect(view.resolution().at("choice")=="both"&&view.resolution().at("version")=="v2","account_conflict_version_change");
    snapshot["conflict"]["version"]="v3";snapshot["conflict"]["remoteDeleted"]=true;
    view.read(snapshot);expect(!view.keepBoth()&&view.resolution().is_null(),"account_remote_delete_choice");
    view.choice="remote";expect(view.resolution().at("choice")=="remote","account_explicit_delete_choice");
    snapshot["status"]="recovery";snapshot["conflict"]=nullptr;
    view.read(snapshot);expect(view.page==Page::recovery,"account_recovery_view");
    view.back();view.read(snapshot);expect(view.page==Page::home,"account_recovery_later");
    view.review();expect(view.page==Page::recovery,"account_recovery_return");
    snapshot["status"]="offline";view.read(snapshot);expect(view.page==Page::home&&view.state()=="offline","account_offline_view");
    view.read({{"status","error"},{"message","fixture"}});
    expect(view.signedIn()&&view.enabled(0)&&view.page==Page::home,"account_ipc_failure_preserves_snapshot");
    snapshot["status"]="expired";view.read(snapshot);expect(view.page==Page::login&&!view.signedIn(),"account_expired_view");
    View native;
    native.read({{"status","unconfigured"},{"configured",false},{"candidateState","idle"}});
    expect(native.page==Page::server&&!native.signedIn()&&!native.detected(),"s7_enter_server");
    native.configure();
    auto detected=Json{{"status","unconfigured"},{"configured",false},{"candidateState","detected"},
        {"candidateServer","https://a.example.test"},{"registrationOpen",true}};
    native.read(detected);
    expect(native.page==Page::server&&native.detected(),"s7_detection_success");
    native.page=Page::nativeLogin;
    native.read({{"status","unconfigured"},{"configured",false},{"candidateState","error"},
        {"candidateServer","https://a.example.test"},{"candidateError","fixture"}});
    expect(native.page==Page::nativeLogin&&!native.signedIn(),"s7_login_failure_keeps_page");
    native.snapshot["candidateState"]="signingIn";
    auto a=Json{{"status","local"},{"configured",true},{"activeNative",true},
        {"server","https://a.example.test"},{"account","SYNTHETIC_ACCOUNT"},{"candidateState","idle"},
        {"firstConsent",true},{"words",false},{"phrases",false},{"favorites",false},{"clipboard",false}};
    native.read(a);
    expect(native.page==Page::consent&&native.signedIn()&&!native.anySelected(),"s7_first_consent_default_off");
    HWND row=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"BUTTON",L"scope",WS_POPUP|WS_VISIBLE|BS_OWNERDRAW,
                             -30000,-30000,160,40,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    expect(row!=nullptr,"consent_row_fixture");
    unsigned mask=0;
    for(size_t i:{0,1,2,3,0,1,2,3}){
        ValidateRect(row,nullptr);
        native.toggleSelection(i,row);
        expect(GetUpdateRect(row,nullptr,FALSE)!=FALSE,"consent_row_repaint");
        mask^=1u<<i;
        native.read(a); // passive status refresh before the user confirms
        auto request=native.consent();
        expect(native.page==Page::consent&&native.anySelected()==(mask!=0),"consent_submit_enabled");
        for(size_t j=0;j<native.selection.size();++j){
            const bool checked=(mask&(1u<<j))!=0;
            expect(native.selection[j]==checked&&request.at(scopes[j])==checked,"consent_display_request");
        }
    }
    DestroyWindow(row);
    native.toggleAll();
    native.page=Page::devices;native.read(a);
    expect(native.firstSync()&&native.page==Page::devices&&native.selectionCount()==4,"consent_devices_draft");
    native.page=Page::consent;
    for(auto key:scopes)expect(native.consent().at(key)==true,"all_scopes_selected");
    native.toggleAll();
    expect(!native.anySelected()&&native.selectionCount()==0,"all_scopes_cleared");
    auto enrolled=native;
    auto updated=a;updated["firstConsent"]=false;
    enrolled.read(updated);
    expect(enrolled.page==Page::home,"no_obsolete_consent");
    native.selection[3]=true;
    expect(native.consent().at("clipboard")==true&&native.consent().at("words")==false,"s7_explicit_clipboard_scope");
    native.firstConsentDismissed=true;native.page=Page::home;
    native.configure();native.page=Page::switchPending;
    auto candidate=a;candidate["candidateState"]="detected";candidate["candidateServer"]="https://b.example.test";candidate["candidatePending"]=2;
    native.read(candidate);
    expect(native.page==Page::switchPending&&native.pending()==2&&native.server()=="https://a.example.test","s7_pending_stays_in_old_account");
    native.page=Page::nativeLogin;
    candidate["candidateState"]="error";native.read(candidate);
    expect(native.page==Page::nativeLogin&&native.server()=="https://a.example.test"&&native.signedIn(),"s7_failed_switch_retains_old_account");
    native.cancelServer();native.read(a);
    expect(native.page==Page::home&&native.server()=="https://a.example.test","s7_cancel_switch");
    native.configure();native.page=Page::nativeLogin;native.snapshot["candidateState"]="signingIn";
    auto b=a;b["server"]="https://b.example.test";
    native.read(b);
    expect(native.page==Page::consent&&native.server()=="https://b.example.test"&&!native.anySelected(),"s7_same_uuid_other_origin_new_consent");
    std::cout<<"PASS W8/S7 synthetic account state views, scoped consent, server switching and versioned conflict choices\n";
}
template<class Wait,class Pump,class Button,class Confirm>
void settingsPages(HWND m,Wait wait,Pump pump,Button button,Confirm confirm){
    auto ready=[&]{return prop(m,L"ZapIME.SettingsReady")==1;};
    auto page=[&](int n){
        button(m,300+n);
        wait([&]{return prop(m,L"ZapIME.SettingsPage")==static_cast<uintptr_t>(n)&&ready();},"settings_navigation");
    };
    auto changed=[&](const char *field,int expected){
        std::cout<<"library_probe verify="<<field<<" match="<<(zapset::load().at(field)==expected)<<"\n";
        wait([&]{return ready()&&zapset::load().at(field)==expected;},"settings_option");
    };
    auto option=[&](int id){
        auto control=GetDlgItem(m,id);
        expect(control&&IsWindowVisible(control)&&IsWindowEnabled(control)&&
               PostMessageW(control,BM_CLICK,0,0),"open_option");
        HWND d=nullptr;
        wait([&]{
            for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,L"#32770",nullptr));){
                if(GetWindow(h,GW_OWNER)==m&&IsWindowVisible(h)){d=h;return true;}
            }
            return false;
        },"option_owner");
        pump(100);return d;
    };
    auto apply=[&](HWND d){
        button(d,IDOK);
        wait([&]{return !IsWindow(d)&&IsWindowEnabled(m)&&ready();},"option_saved");
    };
    page(1);
    button(m,325);wait([&]{return ready()&&!preferences().correction;},"correction_off");
    auto d=option(326);button(d,460);button(d,462);apply(d);changed("fuzzy",5);
    button(m,310);button(confirm(),203);
    wait([&]{return ready()&&preferences().correction&&preferences().fuzzy==0;},"general_reset");
    page(2);
    button(m,332);changed("theme",2);
    auto edit=GetDlgItem(m,334);
    auto size=[&](const wchar_t *text){
        send(edit,WM_SETTEXT,0,reinterpret_cast<LPARAM>(text));
        send(edit,WM_KEYDOWN,VK_RETURN);pump(100);
    };
    auto initial=preferences();size(L"99");expect(preferences().revision==initial.revision,"reject_size");
    size(L"25");changed("font",25);
    button(m,338);wait([&]{return ready()&&preferences().vertical;},"vertical_saved");
    button(m,335);changed("count",4);
    page(3);
    d=option(350);button(d,472);apply(d);changed("shift",2);
    d=option(352);auto record=GetDlgItem(d,480);
    wait([&]{return GetForegroundWindow()==d;},"recorder_foreground");
    combo(record,VK_OEM_PERIOD,false);pump(150);
    wchar_t hint[128]{};
    send(GetDlgItem(d,481),WM_GETTEXT,128,reinterpret_cast<LPARAM>(hint));
    expect(!IsWindowEnabled(GetDlgItem(d,IDOK))&&wcsstr(hint,L"切换中英文标点"),"reject_conflicting_key");
    combo(record,'J',true);pump(150);
    send(GetDlgItem(d,481),WM_GETTEXT,128,reinterpret_cast<LPARAM>(hint));
    expect(!IsWindowEnabled(GetDlgItem(d,IDOK))&&wcsstr(hint,L"闪电助手"),"reject_assistant_chord");
    combo(record,'U',true);pump(150);
    send(record,WM_GETTEXT,128,reinterpret_cast<LPARAM>(hint));
    expect(std::wstring(hint)==zapset::keyName(0x300+'U'),"new_chord_preview");
    apply(d);changed("clip",0x300+'U');
    button(m,310);button(confirm(),203);changed("clip",0x300+VK_OEM_1);
    expect(preferences().theme==2&&preferences().font==25&&preferences().shift==0,"page_only_reset");
    std::cout<<"PASS W6 manager general, fuzzy, appearance, conflict and page reset\n";
    page(4);button(m,360);wait([&]{return ready()&&!preferences().learning;},"learning_disabled");
    button(m,361);wait([&]{return prop(m,L"ZapIME.LibraryPage")==1&&prop(m,L"ZapIME.LibraryRows");},"privacy_words");
    page(4);button(m,362);wait([&]{return prop(m,L"ZapIME.LibraryPage")==2&&prop(m,L"ZapIME.LibraryRows");},"privacy_clips");
    page(5);button(m,310);wait(ready,"about_refresh");
    auto version=prop(m,L"ZapIME.VersionState");
    std::cout<<"settings_probe version_state="<<version<<"\n";
    expect(version==1,"about_current_session");
    page(6);
    wait([&]{return prop(m,L"ZapIME.UpdateReady")==1&&prop(m,L"ZapIME.UpdatePage")==1;},"update_loaded");
    auto status=prop(m,L"ZapIME.UpdateStatus");
    expect(status==19||status==2,"development_update_source");
    button(m,383);
    wait([&]{return prop(m,L"ZapIME.UpdatePage")==2;},"version_management");
    button(m,384);
    wait([&]{return prop(m,L"ZapIME.UpdatePage")==1;},"back_to_updates");
    std::cout<<"PASS W7 update and version management status="<<status<<"\n";
    page(1);
    auto outside=preferences();outside.chineseMarks=false;writePreferences(outside);
    button(m,325);
    wait([&]{return !ready()&&IsWindowVisible(GetDlgItem(m,311));},"other_window_conflict");
    expect(preferences().correction&&!preferences().chineseMarks,"no_stale_overwrite");
    button(m,311);wait(ready,"read_latest");
    std::cout<<"PASS W6 privacy management, active version and stale settings recovery\n";
    accountViews();
    button(m,307);
    wait([&]{return prop(m,L"ZapIME.AccountReady")==1&&prop(m,L"ZapIME.AccountPage")==8;},"account_page_loaded");
    expect(prop(m,L"ZapIME.AccountStatus")==2&&!IsWindowEnabled(GetDlgItem(m,410))&&IsWindowVisible(GetDlgItem(m,452)),"account_unconfigured_server_address");
    send(GetDlgItem(m,452),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"https://synthetic.example.test"));
    wchar_t entered[64]{};
    send(GetDlgItem(m,452),WM_GETTEXT,64,reinterpret_cast<LPARAM>(entered));
    expect(std::wstring(entered)==L"https://synthetic.example.test","account_server_address_entered");
    expect(IsWindowEnabled(GetDlgItem(m,456))&&!IsWindowEnabled(GetDlgItem(m,410)),"account_requires_detection_before_login");
    // S7's unconfigured page reloads through navigation. Cancel only appears during a switch.
    page(2);
    button(m,307);
    wait([&]{return prop(m,L"ZapIME.AccountReady")==1&&prop(m,L"ZapIME.AccountStatus")==2&&
        prop(m,L"ZapIME.AccountPage")==8&&IsWindowVisible(GetDlgItem(m,452))&&
        !IsWindowEnabled(GetDlgItem(m,410));},"account_status_reread");
    std::cout<<"PASS S7 native server address page and disabled login before detection\n";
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
    db({{"op","history_add"},{"text","其他文本"}});
    db({{"op","history_add"},{"text","你好，会议室见。"}});
    type("CSY");
    // TSF may defer activation until it receives actual input.
    bool connected=false;
    for(HWND sink=nullptr;(sink=FindWindowExW(HWND_MESSAGE,sink,L"STATIC",nullptr));){
        DWORD pid=0;
        if(GetWindowThreadProcessId(sink,&pid)==GetCurrentThreadId()&&pid==GetCurrentProcessId()&&
           prop(sink,L"ZapIME.Stage"))connected=true;
    }
    std::cout<<"library_probe manual preedit="<<(body()==prefix+L"csy")<<" visible="<<(candidate()!=nullptr)
             <<" stored="<<words("csy").size()<<" launch="<<prop(edit,L"ZapIME.ActivationProbe")<<"\n";
    expect(connected,"personal_sink_not_connected");
    wait([&]{return first(L"闪电验收");},"manual_first");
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
    // Only the isolated hosted RichEdit fixture reaches this point. Use the
    // editor's own preceding text, never pass a test context to the service.
    const auto originalLength=prefix.size();
    auto contextual=[&](const wchar_t* before,const wchar_t* expected,WORD select){
        SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(before));
        prefix+=before;
        pump(100);expect(body()==prefix,"context_fixture_insert");
        type("XIANLIU");
        wait([&]{return first(expected);},"contextual_first");
        expect(body()==prefix+L"xianliu","scoring_preserves_preedit");
        key(select);prefix+=expected;
        expect(body()==prefix&&!candidate(),"contextual_visible_selection");
    };
    contextual(L"。平台为什么",L"限流",VK_SPACE);
    contextual(L"。病理检查提示甲状腺",L"腺瘤",'1');
    wait([&]{return words("xianliu").size()==2;},"confirmed_ranked_rows");
    type("PINGTAIWEISHENMEXIANLIU");
    wait([&]{return first(L"平台为什么限流");},"whole_sentence_leader");
    expect(body()==prefix+L"pingtaiweishenmexianliu","whole_sentence_unbroken_preedit");
    key(VK_SPACE);prefix+=L"平台为什么限流";
    expect(body()==prefix&&!candidate(),"whole_sentence_commit");
    std::cout<<"PASS single unbroken spelling and ranked whole-sentence space commit\n";
    SendMessageW(edit,EM_SETSEL,originalLength,-1);
    SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L""));
    prefix.resize(originalLength);
    pump(100);expect(body()==prefix,"context_fixture_restore");
    std::cout<<"PASS local context changes homophone leader and RichEdit commit\n";
    {
        auto insert=std::wstring(L"。任务完成");
        auto version=db({{"op","lookup"},{"code","l"}}).at("version");
        pasteFixture(edit,insert);pump(120);
        expect(body()==prefix+insert&&!candidate()&&db({{"op","lookup"},{"code","l"}}).at("version")==version,
               "paste_no_learning");
        expect(GetFocus()==edit&&GetForegroundWindow()==GetAncestor(edit,GA_ROOT),"paste_foreground");
        INPUT batch[4]{};
        for(int i=0;i<4;++i){
            auto &v=batch[i];v.type=INPUT_KEYBOARD;v.ki.wVk=i<2?'L':VK_SPACE;
            v.ki.wScan=static_cast<WORD>(MapVirtualKeyW(v.ki.wVk,MAPVK_VK_TO_VSC));
            if(i%2)v.ki.dwFlags=KEYEVENTF_KEYUP;
        }
        expect(SendInput(4,batch,sizeof(INPUT))==4,"paste_batch");
        wait([&]{return body()==prefix+insert+L"了"&&!candidate();},"paste_prediction_commit");
        SendMessageW(edit,EM_SETSEL,originalLength,-1);
        SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L""));
        pump(100);expect(body()==prefix,"paste_restore");
        std::cout<<"PASS RichEdit paste prediction and immediate initial plus space\n";
    }
    {
        // Same editor, real selection acknowledgments. The shortened spelling
        // is absent from the base top 40 and must reuse the original record.
        for(int count=1;count<=3;++count){
            type(count==2?"SHOUJIBANBEN":"SHOUJIBANB");
            wait([&]{return first(L"手机版本");},"mixed_first");
            key(VK_SPACE);prefix+=L"手机版本";
            wait([&]{auto r=words("shoujibanben");
                return body()==prefix&&!candidate()&&r.size()==1&&r[0].at("text")=="手机版本"&&
                       r[0].at("strength")==count;},"confirmed_mixed_learning");
        }
        type("SJBB");
        wait([&]{return first(L"手机版本");},"learned_initials");
        key('1');prefix+=L"手机版本";
        wait([&]{auto r=words("shoujibanben");
            return body()==prefix&&!candidate()&&r.size()==1&&r[0].at("strength")==4;},"learned_initials_commit");
        expect(words("sjbb").empty()&&words("shoujibanb").empty(),"no_duplicate_learnt_alias");
        SendMessageW(edit,EM_SETSEL,originalLength,-1);
        SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L""));
        prefix.resize(originalLength);pump(100);expect(body()==prefix,"learned_fixture_restore");
        std::cout<<"PASS W9/W10 real selection, mixed and full spelling share one confirmed phrase and initials\n";
    }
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
    open();key(VK_DOWN);
    wait([&]{return prop(quick(),L"ZapIME.ClipboardSelected")==2&&prop(quick(),L"ZapIME.ClipboardPreview");},"second_preview");
    key(VK_TAB);
    wait([&]{return ready()&&prop(quick(),L"ZapIME.ClipboardRows")==1&&!prop(quick(),L"ZapIME.ClipboardPreview");},"switch_group");
    key(VK_ESCAPE);wait([&]{return !quick();},"dismiss_preview");
    expect(body()==prefix,"preview_wrote");
    open();type("NIHAO");
    wait([&]{return ready()&&prop(quick(),L"ZapIME.ClipboardComposing");},"search_composition");
    key(VK_SPACE);
    wait([&]{return ready()&&prop(quick(),L"ZapIME.ClipboardSearchLength")==2&&prop(quick(),L"ZapIME.ClipboardRows")==2;},"chinese_filter");
    expect(body()==prefix,"search_leaked");key(VK_RETURN);prefix+=L"你好，会议室见。";
    wait([&]{return !quick()&&body()==prefix;},"paste_once");
    open();
    wait([&]{return prop(quick(),L"ZapIME.ClipboardPreview")!=0;},"first_preview");
    const auto originalText=zaplib::wide(list("clip").at(0).at("text").get<std::string>());
    auto view=quick();
    mouse(view,70,120);
    expect(body()==prefix,"single_click_wrote");
    const auto scale=GetDpiForWindow(view);
    send(view,WM_LBUTTONDBLCLK,MK_LBUTTON,MAKELPARAM(zapui::px(86,scale),zapui::px(136,scale)));
    prefix+=originalText;
    wait([&]{return !quick()&&body()==prefix;},"double_click_once");
    open();auto old=list("clip").at(0);
    db({{"op","edit"},{"id",old.at("id")},{"rev",old.at("rev")},{"text","版本已改变"}});
    key(VK_RETURN);
    wait([&]{return ready()&&!prop(quick(),L"ZapIME.ClipboardSelected");},"stale_reselect");
    expect(body()==prefix,"stale_paste");key(VK_ESCAPE);wait([&]{return !quick();},"close_quick");
    open();SendMessageW(edit,EM_SETSEL,0,0);
    wait([&]{return !quick();},"caret_changed");expect(body()==prefix,"caret_paste");
    SendMessageW(edit,EM_SETSEL,static_cast<WPARAM>(-1),-1);pump(100);
    std::cout<<"PASS W5 independent Chinese search, single paste, stale record and caret change\n";
    // Change settings during a live composition. It must keep its existing
    // layout, but a learning opt-out must also cover this pending selection.
    auto original=preferences();
    auto before=db({{"op","lookup"},{"code","nihao"}})["version"];
    type("NIHAO");expect(first(L"你好"),"before_settings");
    auto draft=original;
    draft.theme=2;draft.font=24;draft.count=3;draft.vertical=true;
    draft.learning=false;draft.shift=2;draft.clip=0x300+'J';draft.marks=0x300+'K';
    draft=writePreferences(draft);
    expect(zapset::save(original).value("error","")=="stale","stale_snapshot");
    auto invalid=draft;invalid.clip=invalid.marks;
    expect(zapset::save(invalid).value("error","")=="invalid","duplicate_shortcut");
    pump(180);
    expect(!prop(candidate(),L"ZapIME.CandidateVertical")&&body()==prefix+L"nihao","freeze_composition");
    key('1');prefix+=L"你好";pump(140);
    expect(body()==prefix&&db({{"op","lookup"},{"code","nihao"}})["version"]==before,"pending_optout");
    key(VK_LSHIFT);type("NIHAO");
    wait([&]{return prop(candidate(),L"ZapIME.CandidateVertical")==1;},"vertical_candidate");
    auto pop=candidate();
    auto dpi=static_cast<UINT>(prop(pop,L"ZapIME.CandidateDPI"));
    expect(dpi&&prop(pop,L"ZapIME.CandidateDark")==1&&prop(pop,L"ZapIME.CandidatePageSize")==3&&
           prop(pop,L"ZapIME.CandidateFontPixels")==static_cast<uintptr_t>(zapui::px(22,dpi)),"theme_size_count");
    key(VK_DOWN);expect(prop(candidate(),L"ZapIME.CandidateHighlight")==2,"vertical_down");
    key(VK_NEXT);expect(prop(candidate(),L"ZapIME.CandidatePage")==2,"vertical_next");
    key(VK_PRIOR);key('2');prefix+=L"你好吗";
    expect(body()==prefix&&db({{"op","lookup"},{"code","nihao"}})["version"]==before,"vertical_commit");
    combo(edit,'K',true);pump(120);key(VK_OEM_COMMA);prefix+=L",";
    expect(body()==prefix,"rebound_marks");
    combo(edit,'J',true);wait(ready,"rebound_clip");key(VK_ESCAPE);
    wait([&]{return !quick();},"close_rebound");
    original.revision=draft.revision;
    writePreferences(original);pump(180);
    std::cout<<"PASS W6 live vertical paging, DPI, remapping and pending learning opt-out\n";
    open();mouse(quick(),-88,26);
    HWND m=nullptr;wait([&]{m=manager();return m!=nullptr;},"launch_manager");
    struct Close {HWND m;~Close(){if(manager()==m)PostMessageW(m,WM_CLOSE,0,0);}} close{m};
    DWORD managerPid=0;
    GetWindowThreadProcessId(m,&managerPid);
    zapipc::Handle managerProcess(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,managerPid));
    auto rows=[&](int n){return prop(m,L"ZapIME.LibraryRows")==static_cast<uintptr_t>(n+1);};
    auto button=[&](HWND panel,int id){
        std::cout<<"library_probe control="<<id<<"\n";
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
    button(m,108);
    auto clearDialog=dialog();
    button(clearDialog,203);
    try{
        wait([&]{return !IsWindow(clearDialog)&&rows(0)&&list("clip").empty()&&list("favorite").size()==1;},"clear_clip");
    }catch(...){
        DWORD exitCode=0;
        if(managerProcess&&GetExitCodeProcess(managerProcess.h,&exitCode))
            std::cout<<"library_probe manager_exit_code=0x"<<std::hex<<exitCode<<std::dec<<"\n";
        std::cout<<"library_probe clear_manager="<<IsWindow(m)<<" dialog="<<IsWindow(clearDialog)
                 <<" page="<<prop(m,L"ZapIME.LibraryPage")<<" rows_plus_one="<<prop(m,L"ZapIME.LibraryRows")
                 <<" clips="<<list("clip").size()<<" favorites="<<list("favorite").size()<<"\n";
        throw;
    }
    button(m,101);wait([&]{return prop(m,L"ZapIME.LibraryPage")==1&&prop(m,L"ZapIME.LibraryRows");},"word_page");
    button(m,103);auto d=dialog();
    send(GetDlgItem(d,201),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"合成词条"));
    send(GetDlgItem(d,202),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"he cheng ci tiao"));
    button(d,203);
    wait([&]{return !IsWindow(d)&&words("hechengcitiao").size()==1;},"create_word");
    expect(body()==prefix,"manager_leaked");
    settingsPages(m,wait,pump,button,dialog);
    button(m,308);wait([&]{return prop(m,L"ZapIME.LibraryPage")==4&&rows(0);},"snippet_page");
    button(m,103);d=dialog();
    send(GetDlgItem(d,201),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"合成快捷短语"));
    send(GetDlgItem(d,202),WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"wfixture"));
    button(d,203);
    wait([&]{auto snippets=list("snippet");return !IsWindow(d)&&snippets.size()==1&&snippets[0].value("code","")=="wfixture";},"create_snippet");
    expect(list("snippet")[0].at("text")=="合成快捷短语","snippet_saved_text");
    auto shortRows=words("wfixture");
    expect(shortRows.size()==1&&shortRows[0].at("kind")=="snippet"&&shortRows[0].at("text")=="合成快捷短语","snippet_lookup");
    std::cout<<"PASS W8 native short phrase add and database readback\n";
    expect(body()==prefix,"settings_leaked");
    PostMessageW(m,WM_CLOSE,0,0);wait([&]{return !IsWindow(m);},"manager_exit");
    std::cout<<"PASS W4 W5 manager add word, pin, favorite and clear temporary only\n";
}
}
