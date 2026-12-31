// SPDX-License-Identifier: GPL-3.0-only
// System-profile probe ONLY for disposable GitHub-hosted Windows runners.
#define NOMINMAX
#include <windows.h>
#include "../CandidateBar.h"
#include <richedit.h>
#include <fstream>
#include <msctf.h>
#include <ctffunc.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>
#include <algorithm>
#include <stdexcept>
#include "../Identity.h"
#include "../Session.h"
#include "../QuickRouting.h"
#include "../AssistantBridge.h"
#include "../TypingJournal.h"
#include "LibraryExercise.h"
#include "../ClipboardHistory.h"
using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;
using Registration=HRESULT(__stdcall *)();
static void require(bool value,const char *phase){if(!value)throw std::runtime_error(phase);}
static void result(const char *phase,HRESULT hr){std::cout<<"profile_probe "<<phase<<" hr=0x"<<std::hex<<static_cast<unsigned long>(hr)<<std::dec<<"\n";}
static std::string guidText(REFGUID guid){wchar_t text[40]{};int length=StringFromGUID2(guid,text,40);std::string out;for(int i=0;i<length-1;++i)out.push_back(static_cast<char>(text[i]));return length>0?out:"unavailable";}
static void checked(const char *phase,HRESULT hr){result(phase,hr);require(hr==S_OK,phase);}
static std::wstring env(const wchar_t *key){wchar_t value[256]{};DWORD n=GetEnvironmentVariableW(key,value,256);return n>0&&n<256?std::wstring(value,n):L"";}
static bool digits(const std::wstring &s){return !s.empty()&&s.find_first_not_of(L"0123456789")==std::wstring::npos;}
static bool absentKey(const std::wstring &key){HKEY h=nullptr;LSTATUS e=RegOpenKeyExW(HKEY_CURRENT_USER,key.c_str(),0,KEY_READ,&h);if(h)RegCloseKey(h);return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND;}
static HRESULT keyboardCategory(ITfCategoryMgr *categories,bool &present){
    present=false;ComPtr<IEnumGUID> items;HRESULT hr=categories->EnumItemsInCategory(GUID_TFCAT_TIP_KEYBOARD,&items);if(hr!=S_OK||!items)return hr==S_OK?E_UNEXPECTED:hr;
    for(int page=0;page<256;++page){GUID values[16]{};ULONG count=0;hr=items->Next(16,values,&count);if(FAILED(hr))return hr;if(count>16)return E_UNEXPECTED;
        for(ULONG i=0;i<count;++i)if(values[i]==ZapClsid){present=true;return S_OK;}
        if(hr==S_FALSE)return S_OK;if(count==0)return E_UNEXPECTED;
    }
    return E_FAIL;
}
// Read only this product's fixed GUID keys; never enumerate users or dump values.
static bool absentAt(HKEY root,const std::wstring &key){HKEY h=nullptr;LSTATUS status=RegOpenKeyExW(root,key.c_str(),0,KEY_READ,&h);if(h)RegCloseKey(h);return status==ERROR_FILE_NOT_FOUND||status==ERROR_PATH_NOT_FOUND;}
static void registryPresence(const char *phase,HKEY root,const std::wstring &key){
    HKEY h=nullptr;LSTATUS status=RegOpenKeyExW(root,key.c_str(),0,KEY_READ,&h);if(h)RegCloseKey(h);
    std::cout<<"profile_probe registry "<<phase<<" status="<<status<<" present="<<(status==ERROR_SUCCESS?1:0)<<"\n";
}
static void environmentSummary(){
    HANDLE token=nullptr;TOKEN_ELEVATION elevation{};DWORD bytes=0,tokenStatus=ERROR_SUCCESS;BOOL tokenKnown=FALSE;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){
        tokenKnown=GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&bytes);
        if(!tokenKnown)tokenStatus=GetLastError();CloseHandle(token);
    }else tokenStatus=GetLastError();
    DWORD enableLua=2,luaBytes=sizeof(enableLua);
    LSTATUS luaStatus=RegGetValueW(HKEY_LOCAL_MACHINE,L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",L"EnableLUA",RRF_RT_REG_DWORD,nullptr,&enableLua,&luaBytes);
    std::cout<<"profile_probe com_security token_known="<<(tokenKnown?1:0)<<" token_status="<<tokenStatus
             <<" elevated="<<(tokenKnown?elevation.TokenIsElevated:2)<<" enable_lua_status="<<luaStatus
             <<" enable_lua="<<(luaStatus==ERROR_SUCCESS?enableLua:2)<<"\n";

    DWORD session=0;BOOL known=ProcessIdToSessionId(GetCurrentProcessId(),&session);
    USEROBJECTFLAGS flags{};bytes=0;BOOL station=GetUserObjectInformationW(GetProcessWindowStation(),UOI_FLAGS,&flags,sizeof(flags),&bytes);
    std::cout<<"profile_probe environment session_known="<<(known?1:0)<<" session="<<session
             <<" visible_station="<<(station&&(flags.dwFlags&WSF_VISIBLE)?1:0)
             <<" remote_session="<<GetSystemMetrics(SM_REMOTESESSION)<<"\n";
}
struct OwnedFocusWindow {
    HWND focusWindow=nullptr,focusEdit=nullptr,priorForeground=nullptr;
    bool windowClassRegistered=false;
    static constexpr const wchar_t *focusClass=L"ZapIMEIsolatedProfileProbe";
    static LRESULT CALLBACK frame(HWND h,UINT msg,WPARAM w,LPARAM l){
        if(msg==WM_SETFOCUS){
            auto field=static_cast<HWND>(GetPropW(h,L"ZapIME.Test.RestoreFocus"));
            if(field&&IsChild(h,field)){SetFocus(field);return 0;}
        }
        return DefWindowProcW(h,msg,w,l);
    }
    void createFocusWindow(bool rich=false){
        priorForeground=GetForegroundWindow();
        WNDCLASSW windowClass{};windowClass.lpfnWndProc=frame;windowClass.hInstance=GetModuleHandleW(nullptr);windowClass.lpszClassName=focusClass;
        require(RegisterClassW(&windowClass)!=0,"register_owned_focus_class");windowClassRegistered=true;
        focusWindow=CreateWindowExW(0,focusClass,L"ZapIME isolated profile probe",WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,600,260,nullptr,nullptr,windowClass.hInstance,nullptr);
        require(focusWindow!=nullptr,"create_owned_focus_window");
        focusEdit=CreateWindowExW(WS_EX_CLIENTEDGE,rich?MSFTEDIT_CLASS:L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,20,30,540,100,focusWindow,nullptr,windowClass.hInstance,nullptr);
        require(focusEdit!=nullptr,"create_owned_focus_editor");
        if(rich){
            SendMessageW(focusEdit,EM_SETEDITSTYLE,SES_USECTF,SES_USECTF);
            require((SendMessageW(focusEdit,EM_GETEDITSTYLE,0,0)&SES_USECTF)!=0,"rich_edit_tsf_style");
        }
        ShowWindow(focusWindow,SW_SHOWNORMAL);SetForegroundWindow(focusWindow);SetFocus(focusEdit);
        ULONGLONG deadline=GetTickCount64()+2000;
        while(GetTickCount64()<deadline&&(GetForegroundWindow()!=focusWindow||GetFocus()!=focusEdit)){
            MSG message{};for(int count=0;count<64&&PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++count){require(message.message!=WM_QUIT,"owned_focus_window_quit");TranslateMessage(&message);DispatchMessageW(&message);}
            MsgWaitForMultipleObjectsEx(0,nullptr,20,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }
        require(GetForegroundWindow()==focusWindow&&GetFocus()==focusEdit,"owned_window_keyboard_focus_required");
        std::cout<<"profile_probe owned_window_keyboard_focus=PASS rich_edit="<<rich<<"\n";
    }
    bool closeFocusWindow() noexcept {
        bool ok=true;
        if(focusWindow){ok=DestroyWindow(focusWindow)!=FALSE&&ok;focusWindow=nullptr;focusEdit=nullptr;}
        if(windowClassRegistered){ok=UnregisterClassW(focusClass,GetModuleHandleW(nullptr))!=FALSE&&ok;windowClassRegistered=false;}
        if(priorForeground&&IsWindow(priorForeground)){
            if(GetForegroundWindow()!=priorForeground)SetForegroundWindow(priorForeground);
            ok=GetForegroundWindow()==priorForeground&&ok;
        }
        priorForeground=nullptr;return ok;
    }
    ~OwnedFocusWindow(){closeFocusWindow();}
};
// Independent-process runtime setup. It never registers profiles, loads a
// new HKL, edits the user language list, or explicitly activates ZapIME.
// Microsoft default input profile for zh-CN.
static constexpr CLSID PinyinClsid={0x81d4e9c9,0x1d3b,0x41bc,{0x9e,0x6c,0x4b,0x40,0xbf,0x79,0xe3,0x5e}};
static constexpr GUID PinyinProfile={0xfa550b04,0x5ad7,0x411f,{0xa5,0xac,0xca,0x03,0x8e,0xc5,0x15,0xd7}};
static void comparison(const char *phase,ITfInputProcessorProfiles *languages) {
    ComPtr<ITfInputProcessorProfileMgr> mgr;
    if(languages->QueryInterface(IID_PPV_ARGS(&mgr))!=S_OK){result("comparison_manager",E_NOINTERFACE);return;}
    LANGID current=0,*list=nullptr;ULONG count=0;
    HRESULT cur=languages->GetCurrentLanguage(&current),ls=languages->GetLanguageList(&list,&count);
    std::cout<<"profile_probe comparison="<<phase<<" shell="<<(GetShellWindow()!=nullptr)
             <<" layout=0x"<<std::hex<<reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(0))
             <<" current_hr="<<cur<<" current="<<current<<" list_hr="<<ls<<" ids=";
    if(ls==S_OK&&list&&count<=256)for(ULONG i=0;i<count;i++)std::cout<<list[i]<<",";
    std::cout<<std::dec<<"\n";CoTaskMemFree(list);
    TF_INPUTPROCESSORPROFILE active{},pinyin{},zap{};BOOL enabled=FALSE;
    HRESULT a=mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&active);
    HRESULT p=mgr->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,PinyinClsid,PinyinProfile,nullptr,&pinyin);
    HRESULT z=mgr->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,&zap);
    HRESULT e=languages->IsEnabledLanguageProfile(PinyinClsid,ZapLanguage,PinyinProfile,&enabled);
    std::cout<<"profile_probe control="<<phase<<std::hex<<" active_hr="<<a<<" type="<<active.dwProfileType
             <<" lang="<<active.langid<<" active_id="<<guidText(active.guidProfile)
             <<" pinyin_hr="<<p<<" flags="<<pinyin.dwFlags<<" legacy_hr="<<e<<" enabled="<<enabled
             <<" zap_hr="<<z<<" flags="<<zap.dwFlags<<std::dec<<"\n";
}
struct QueryRuntime {
    OwnedFocusWindow focus;
    ComPtr<ITfThreadMgr> threads;
    ComPtr<ITfInputProcessorProfiles> languages;
    HKL beforeLayout=nullptr;
    LANGID beforeLanguage=0;
    bool active=false,languageAttempted=false,finished=false;
    HRESULT begin(){
        beforeLayout=GetKeyboardLayout(0);if(!beforeLayout)return E_FAIL;
        HRESULT hr=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&languages));result("child_runtime_languages",hr);if(hr!=S_OK)return hr;
        comparison("initial",languages.Get());
        try{focus.createFocusWindow();std::cout<<"profile_probe child_runtime_focus=PASS\n";}
        catch(const std::exception &error){std::cerr<<"profile_probe child_runtime_focus_failed="<<error.what()<<"\n";return E_FAIL;}
        hr=CoCreateInstance(CLSID_TF_ThreadMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&threads));result("child_runtime_thread_manager",hr);if(hr!=S_OK)return hr;
        TfClientId client=TF_CLIENTID_NULL;hr=threads->Activate(&client);result("child_runtime_thread_activate",hr);active=SUCCEEDED(hr);if(hr!=S_OK)return hr;
        hr=languages->GetCurrentLanguage(&beforeLanguage);result("child_runtime_original_language",hr);if(hr!=S_OK)return hr;
        comparison("focused",languages.Get());
        int count=GetKeyboardLayoutList(0,nullptr);if(count<=0||count>256)return E_FAIL;
        std::vector<HKL> layouts(static_cast<size_t>(count));if(GetKeyboardLayoutList(count,layouts.data())!=count)return E_FAIL;
        HKL chinese=nullptr;for(HKL layout:layouts)if(LOWORD(reinterpret_cast<ULONG_PTR>(layout))==ZapLanguage){chinese=layout;break;}
        if(!chinese||!ActivateKeyboardLayout(chinese,0)||LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(0)))!=ZapLanguage)return E_FAIL;
        comparison("layout",languages.Get());
        languageAttempted=true;hr=languages->ChangeCurrentLanguage(ZapLanguage);result("child_runtime_change_language",hr);
        comparison("changed",languages.Get());if(hr!=S_OK)return hr;
        LANGID current=0;hr=languages->GetCurrentLanguage(&current);result("child_runtime_query_language",hr);
        return hr==S_OK&&current==ZapLanguage?S_OK:E_FAIL;
    }
    bool finish() noexcept {
        if(finished)return true;finished=true;bool ok=true;
        if(languageAttempted&&languages){
            LANGID current=0;HRESULT query=languages->GetCurrentLanguage(&current);result("child_runtime_language_before_restore",query);
            if(query==S_OK&&current==beforeLanguage){
                std::cout<<"profile_probe child_runtime_language_already_original=PASS\n";
            }else{
                HRESULT hr=languages->ChangeCurrentLanguage(beforeLanguage);result("child_runtime_restore_language",hr);
                current=0;query=languages->GetCurrentLanguage(&current);result("child_runtime_language_after_restore",query);
                ok=hr==S_OK&&query==S_OK&&current==beforeLanguage&&ok;
            }
        }
        if(beforeLayout){ok=ActivateKeyboardLayout(beforeLayout,0)!=nullptr&&GetKeyboardLayout(0)==beforeLayout&&ok;beforeLayout=nullptr;}
        if(active&&threads){HRESULT hr=threads->Deactivate();result("child_runtime_thread_deactivate",hr);ok=hr==S_OK&&ok;active=false;}
        languages.Reset();threads.Reset();ok=focus.closeFocusWindow()&&ok;std::cout<<"profile_probe child_runtime_cleanup="<<(ok?"PASS":"FAIL")<<"\n";return ok;
    }
    ~QueryRuntime(){finish();}
};
static void pumpFor(DWORD duration);
static int queryOnly(bool prepareRuntime,bool control=false){

    // --query-only retains the original read-only baseline. --query-runtime
    // initializes transient TSF/language state in this fresh process and restores
    // it. Windows may load a default service; no profile registration or explicit
    // ZapIME activation occurs here, and the parent owns temporary data cleanup.
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);result("child_com_init",init);if(FAILED(init))return 1;
    int code=1;
    {
        QueryRuntime runtime;bool runtimeReady=!prepareRuntime||runtime.begin()==S_OK;
        std::cout<<"profile_probe child_mode_prepared="<<(prepareRuntime?1:0)<<" runtime_ready="<<(runtimeReady?1:0)<<"\n";
        {
        ComPtr<ITfInputProcessorProfileMgr> profiles;ComPtr<ITfCategoryMgr> categories;
        HRESULT p=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&profiles));result("child_profiles",p);
        HRESULT c=CoCreateInstance(CLSID_TF_CategoryMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&categories));result("child_categories",c);
        const std::wstring id=ZapClsidText;
        registryPresence("child_hkcu_com",HKEY_CURRENT_USER,L"Software\\Classes\\CLSID\\"+id);
        registryPresence("child_hklm_com",HKEY_LOCAL_MACHINE,L"Software\\Classes\\CLSID\\"+id);
        registryPresence("child_hkcu_tip",HKEY_CURRENT_USER,L"Software\\Microsoft\\CTF\\TIP\\"+id);
        registryPresence("child_hklm_tip",HKEY_LOCAL_MACHINE,L"Software\\Microsoft\\CTF\\TIP\\"+id);
        // Check only our exact language/profile keys, without exposing string values.
        const std::wstring languageProfile=L"Software\\Microsoft\\CTF\\TIP\\"+id+L"\\LanguageProfile\\0x00000804\\"+std::wstring(L"{042DCDBD-B1DC-4A0D-931C-567221A172E8}");
        registryPresence("child_hkcu_language_profile",HKEY_CURRENT_USER,languageProfile);
        registryPresence("child_hklm_language_profile",HKEY_LOCAL_MACHINE,languageProfile);
        registryPresence("child_merged_com",HKEY_CLASSES_ROOT,L"CLSID\\"+id);
        ComPtr<ITfInputProcessorProfiles> legacy;
        HRESULT legacyHr=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&legacy));result("child_legacy_profiles",legacyHr);
        if(legacyHr==S_OK){
            LANGID currentLanguage=0;result("child_current_language",legacy->GetCurrentLanguage(&currentLanguage));
            std::cout<<"profile_probe child_current_language_id=0x"<<std::hex<<currentLanguage<<std::dec<<"\n";
            BSTR description=nullptr;HRESULT descriptionHr=legacy->GetLanguageProfileDescription(ZapClsid,ZapLanguage,ZapProfile,&description);
            result("child_legacy_description",descriptionHr);std::cout<<"profile_probe child_description_nonempty="<<(description&&SysStringLen(description)>0?1:0)<<"\n";SysFreeString(description);
            BOOL enabled=FALSE;HRESULT enabledHr=legacy->IsEnabledLanguageProfile(ZapClsid,ZapLanguage,ZapProfile,&enabled);
            result("child_legacy_enabled",enabledHr);std::cout<<"profile_probe child_legacy_enabled_value="<<(enabled?1:0)<<"\n";
            LANGID *languages=nullptr;ULONG count=0;HRESULT languagesHr=legacy->GetLanguageList(&languages,&count);
            result("child_language_list",languagesHr);bool available=false;
            if(languagesHr==S_OK&&languages&&count<=256)for(ULONG i=0;i<count;++i)available=available||languages[i]==ZapLanguage;
            std::cout<<"profile_probe child_language_count="<<count<<" bounded="<<(count<=256?1:0)<<" target_language_present="<<(available?1:0)<<"\n";CoTaskMemFree(languages);
        }
        bool member=false;HRESULT category=E_FAIL,profile=E_FAIL;TF_INPUTPROCESSORPROFILE value{};
        if(p==S_OK)profile=profiles->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,&value);
        result("child_query_registered",profile);
        if(profile==S_OK)std::cout<<"profile_probe child_identity type="<<value.dwProfileType<<" lang=0x"<<std::hex<<value.langid<<" flags=0x"<<value.dwFlags<<std::dec
                                <<" clsid="<<guidText(value.clsid)<<" profile="<<guidText(value.guidProfile)<<" category="<<guidText(value.catid)<<"\n";
        if(c==S_OK)category=keyboardCategory(categories.Get(),member);
        result("child_keyboard_category",category);std::cout<<"profile_probe child_keyboard_member="<<(member?1:0)<<"\n";
        if(control&&p==S_OK&&runtime.active&&runtime.languages){
            TF_INPUTPROCESSORPROFILE original{},selected{};
            HRESULT saved=profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&original);result("control_save",saved);
            if(saved==S_OK){
                HRESULT activate=profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,PinyinClsid,PinyinProfile,nullptr,TF_IPPMF_FORPROCESS);
                result("control_pinyin_activate",activate);
                pumpFor(500);
                comparison("pinyin",runtime.languages.Get());
                HRESULT read=profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&selected);
                bool matched=activate==S_OK&&read==S_OK&&selected.clsid==PinyinClsid&&selected.guidProfile==PinyinProfile
                    &&selected.langid==ZapLanguage&&(selected.dwFlags&TF_IPP_FLAG_ACTIVE);
                std::cout<<"profile_probe control_pinyin_selected="<<matched<<"\n";
                HRESULT restore=profiles->ActivateProfile(original.dwProfileType,original.langid,original.clsid,original.guidProfile,original.hkl,TF_IPPMF_FORPROCESS);
                result("control_restore",restore);
                TF_INPUTPROCESSORPROFILE restored{};
                if(restore==S_OK&&profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&restored)==S_OK
                   &&restored.langid==original.langid&&restored.dwProfileType==original.dwProfileType
                   &&restored.clsid==original.clsid&&restored.guidProfile==original.guidProfile&&restored.hkl==original.hkl&&matched)code=0;
            }
        }else if(!control&&runtimeReady&&profile==S_OK&&value.dwProfileType==TF_PROFILETYPE_INPUTPROCESSOR&&value.langid==ZapLanguage&&value.clsid==ZapClsid&&value.guidProfile==ZapProfile
           &&(value.dwFlags&TF_IPP_FLAG_ENABLED)!=0&&category==S_OK&&member)code=0;
        }
        if(!runtime.finish())code=1;
    }
    CoUninitialize();std::cout<<"profile_probe child_query_result="<<(code==0?"PASS":"FAIL")<<"\n";return code;
}
// Separate application process: Windows loads the registered TIP. Never call
// its key sink directly or write expected strings to the editor.
static void pumpFor(DWORD duration){
    ULONGLONG end=GetTickCount64()+duration;
    do{
        MSG msg{};
        for(int n=0;n<64&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++n){
            require(msg.message!=WM_QUIT,"editor_quit");
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjectsEx(0,nullptr,10,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    }while(GetTickCount64()<end);
}
static bool activeZap(const TF_INPUTPROCESSORPROFILE &p){
    return p.dwProfileType==TF_PROFILETYPE_INPUTPROCESSOR&&p.clsid==ZapClsid&&p.guidProfile==ZapProfile
        &&p.langid==ZapLanguage&&(p.dwFlags&TF_IPP_FLAG_ACTIVE);
}
struct CandidateSearch { DWORD editor; HWND found; };
static BOOL CALLBACK findCandidate(HWND window,LPARAM param){
    auto &search=*reinterpret_cast<CandidateSearch*>(param);
    wchar_t name[96]{};
    if(IsWindowVisible(window)&&GetClassNameW(window,name,96)&&wcsncmp(name,L"ZapIME.Candidates.",18)==0&&
       reinterpret_cast<uintptr_t>(GetPropW(window,L"ZapIME.EditorPID"))==search.editor){
        search.found=window;return FALSE;
    }
    return TRUE;
}
static HWND editorPopup(DWORD pid){
    CandidateSearch search{pid,nullptr};
    EnumWindows(findCandidate,reinterpret_cast<LPARAM>(&search));return search.found;
}
static HWND popup(){return editorPopup(GetCurrentProcessId());}
static std::wstring popupText(){
    wchar_t label[1024]{};if(auto h=popup())GetWindowTextW(h,label,1024);return label;
}
static bool candidateVisible(){return popupText().find(L"1 你好  ")==0;}
// Sampling after a key misses a hide followed by a show in the same edit.
// Observe only the candidate service PID / thread, including transient hides.
struct VisibilityTrace {
    DWORD editor;
    HWND window;
    HWINEVENTHOOK hook=nullptr;
    unsigned hides=0;
    inline static thread_local VisibilityTrace *active=nullptr;
    static void CALLBACK event(HWINEVENTHOOK,DWORD,HWND h,LONG object,LONG,DWORD,DWORD){
        if(active&&active->window==h&&object==OBJID_WINDOW)++active->hides;
    }
    explicit VisibilityTrace(DWORD owner=GetCurrentProcessId()):editor(owner),window(editorPopup(editor)){
        DWORD pid=0;auto tid=GetWindowThreadProcessId(window,&pid);
        require(tid&&pid&&pid!=GetCurrentProcessId()&&!active,"own_service_window");
        hook=SetWinEventHook(EVENT_OBJECT_HIDE,EVENT_OBJECT_HIDE,nullptr,event,pid,tid,WINEVENT_OUTOFCONTEXT);
        require(hook!=nullptr,"observe_candidate");
        active=this;
    }
    ~VisibilityTrace(){active=nullptr;UnhookWinEvent(hook);}
    void check() const{
        require(window&&editorPopup(editor)==window&&hides==0&&GetWindowTextLengthW(window)>0,"candidate_interrupted");
    }
};
static void driveAssistant(HWND root,HWND field,HWND sink,bool browser);
#include "BrowserExercise.h"
static void verifyGeometry(){
    using namespace zapui;
    require(px(18,144)==27&&px(14,144)==21&&px(46,144)==69,"dpi_metrics");
    auto r=place({3790,2080,3820,2100},{0,0,3840,2120},780,69,8);
    require(r.right==3840&&r.bottom==2072&&r.top==2003,"edge_above_left");
    auto left=place({-1900,100,-1840,130},{-1920,0,0,1080},680,46,5);
    require(left.left==-1900&&left.top==135,"negative_monitor");
    auto narrow=paginate({66,66,66,66,66,66},450,144);
    require(narrow.size()>1&&narrow[0].items.size()<5,"narrow_window");
    size_t seen=0;for(const auto &p:narrow){require(p.first==seen&&p.width<=450,"page_bounds");seen+=p.items.size();}
    require(seen==6,"no_dropped_candidates");
    auto wide=paginate(std::vector<int>(10,36),1920,144,9,58);
    require(wide.size()==2&&wide.front().items.size()==9&&wide.back().first==9,"nine_horizontal");
    auto vertical=paginateVertical(std::vector<int>(10,36),400,150,144,9,40);
    require(vertical.size()==5&&vertical.front().items.size()==2&&vertical.back().first==8&&
            vertical.front().items.back().bottom<=150,"vertical_work_area");
    require(colors(false).accent==RGB(35,102,203)&&colors(true).accent==RGB(153,191,255),"theme_palette");
    std::cout<<"PASS candidate DPI 144, edge placement, narrow pages and palettes\n";
}
// This fixture is reachable only after the hosted runner and temporary
// language checks in main. Never read the original clipboard.
static bool seedClipboard(HWND edit){
    const wchar_t sample[]=L"隔离环境合成文本";
    require(OpenClipboard(edit)!=FALSE,"fixture_open");
    struct Close{~Close(){CloseClipboard();}} close;
    require(EmptyClipboard()!=FALSE,"fixture_clear");
    auto data=GlobalAlloc(GMEM_MOVEABLE,sizeof(sample));
    auto ptr=data?GlobalLock(data):nullptr;
    require(ptr!=nullptr,"fixture_memory");
    memcpy(ptr,sample,sizeof(sample));GlobalUnlock(data);
    require(SetClipboardData(CF_UNICODETEXT,data)!=nullptr,"fixture_text");
    return true;
}
static void historyTest(HWND edit){
    namespace history=zaplib::history;
    require(zaplib::root().parent_path().filename()==L"isolated","history_scope");
    auto list=[](){return exercise::db({{"op","list"},{"kind","clip"}});};
    auto wait=[](auto condition,const char *why){
        auto end=GetTickCount64()+3000;
        while(!condition()){
            require(GetTickCount64()<end,why);
            Sleep(25);
        }
    };
    std::cout<<"history_probe step=initial_empty\n";
    require(!history::status().at("enabled").get<bool>()&&list()["rows"].empty(),"history_default");
    history::Monitor monitor;
    seedClipboard(edit);
    require(history::enable(true).at("enabled").get<bool>(),"history_consent");
    struct Stop{~Stop(){history::enable(false);}} stop;
    std::cout<<"history_probe step=wait_for_listener\n";
    wait([]{return history::status().value("active",false);},"history_listener");
    Sleep(100);
    require(list()["rows"].empty(),"history_no_backfill");
    seedClipboard(edit);
    std::cout<<"history_probe step=wait_for_row\n";
    wait([&]{return list()["rows"].size()==1;},"history_receive");
    auto previous=list();
    require(previous["rows"][0].value("local",false),"history_local");
    require(history::copy(edit,L"合成再次复制").value("copied",false),"history_own_copy");
    Sleep(150);
    require(previous["version"]==list()["version"],"history_no_echo");
    require(!history::enable(false).at("enabled").get<bool>(),"history_disable");
    seedClipboard(edit);
    Sleep(150);
    require(previous["version"]==list()["version"],"history_stopped");
    exercise::db({{"op","history_clear"},{"version",previous["version"]}});
    require(list()["rows"].empty(),"history_cleanup");
    std::cout<<"PASS hosted clipboard opt-in, no backfill, local capture, no echo and opt-out\n";
}
static void assistantTest(const OwnedFocusWindow &window){
    auto field=window.focusEdit,root=window.focusWindow;
    auto sink=zapquick::endpoint(GetCurrentThreadId());
    require(sink&&SetPropW(root,L"ZapIME.Test.RestoreFocus",field),"assistant_endpoint");
    require(SetPropW(field,L"ZapIME.PrivateEdit",reinterpret_cast<HANDLE>(1))!=FALSE,"assistant_private");
    auto denied=SendMessageW(sink,zapassistant::capture,reinterpret_cast<WPARAM>(field),0);
    RemovePropW(field,L"ZapIME.PrivateEdit");
    require(denied==zapassistant::denied,"assistant_deny_private");
    require(SetWindowTextW(field,L"ASOURCEZ")!=FALSE,"assistant_fixture_text");
    pumpFor(80);
    driveAssistant(root,field,sink,false);
    DWORD start=0,end=0;
    SendMessageW(field,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
    wchar_t actual[128]{};
    GetWindowTextW(field,actual,128);
    require(!wcscmp(actual,L"AhereSOURCEafterZ")&&start==5&&end==5,"assistant_body_and_caret");
    RemovePropW(root,L"ZapIME.Test.RestoreFocus");
    std::cout<<"PASS W13.2 RichEdit private exclusion, selected span, moved target, append once and caret insert\n";
}
static void driveAssistant(HWND root,HWND field,HWND sink,bool browser){
    wchar_t exe[MAX_PATH]{};
    DWORD length=GetModuleFileNameW(nullptr,exe,MAX_PATH);
    require(length&&length<MAX_PATH,"assistant_probe_path");
    auto script=fs::path(exe).parent_path().parent_path().parent_path().parent_path()/L"scripts/windows_model_smoke.ps1";
    require(fs::is_regular_file(script),"assistant_test_driver");
    auto num=[](HWND h){return std::to_wstring(reinterpret_cast<uintptr_t>(h));};
    std::wstring cmd=L"pwsh.exe -NoLogo -NoProfile -NonInteractive -File \""+script.wstring()+
        L"\" -Editor "+num(field)+L" -Frame "+num(root)+L" -Sink "+num(sink)+
        L" -CaptureMessage "+std::to_wstring(zapassistant::capture)+L" -Owner "+std::to_wstring(GetCurrentProcessId());
    if(browser)cmd+=L" -Browser";
    STARTUPINFOW info{sizeof(info)};
    info.dwFlags=STARTF_USESTDHANDLES;
    info.hStdInput=GetStdHandle(STD_INPUT_HANDLE);info.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
    info.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    require(CreateProcessW(nullptr,cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&info,&process)!=FALSE,
            "assistant_test_launch");
    CloseHandle(process.hThread);
    zapipc::Handle child(process.hProcess);
    AllowSetForegroundWindow(process.dwProcessId);
    auto until=GetTickCount64()+38000;
    while(WaitForSingleObject(child.h,0)==WAIT_TIMEOUT&&GetTickCount64()<until)pumpFor(15);
    DWORD code=1;
    require(GetExitCodeProcess(child.h,&code)&&code==0,"assistant_ui_driver");
    pumpFor(100);
}
static int editorTest(bool personal,bool assistant){
    exercise::isolate();
    HRESULT init=OleInitialize(nullptr);if(FAILED(init))return 1;
    HMODULE lib=LoadLibraryExW(L"msftedit.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    OwnedFocusWindow window;ComPtr<ITfThreadMgr> threads;ComPtr<ITfInputProcessorProfileMgr> profiles;
    TF_INPUTPROCESSORPROFILE previous{};HKL layout=GetKeyboardLayout(0);
    bool active=false,restore=false,passed=false,clean=true;
    try{
        require(lib&&layout,"editor_dependencies");
        if(!personal&&!assistant){
            // Seed before activation so fixture setup cannot contend with the
            // new service's asynchronous learning transaction after selection.
            require(zaplib::root().parent_path().filename()==L"isolated","quick_scope");
            auto saved=exercise::db({{"op","history_add"},{"text","切换回归"}});
            require(!saved.value("duplicate",false)&&!saved.at("id").get<std::string>().empty(),
                    "quick_history_seed");
        }
        verifyGeometry();
        checked("editor_threads",CoCreateInstance(CLSID_TF_ThreadMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&threads)));
        TfClientId client=TF_CLIENTID_NULL;checked("editor_thread_activate",threads->Activate(&client));active=true;
        window.createFocusWindow(true);pumpFor(150);
        checked("editor_profiles",CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&profiles)));
        checked("editor_save",profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&previous));restore=true;
        // A preceding foreground manager can leave ZapIME selected on this
        // disposable desktop. Save the original first, then explicitly establish
        // and verify a different process-local source before testing activation.
        auto starting=previous;
        if(activeZap(starting)){
            checked("editor_builtin",profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,
                    PinyinClsid,PinyinProfile,nullptr,TF_IPPMF_FORPROCESS));
            pumpFor(200);
            checked("read_builtin",profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&starting));
            require(starting.clsid==PinyinClsid&&starting.guidProfile==PinyinProfile,"editor_builtin_active");
        }
        require(!activeZap(starting),"editor_distinct_starting_profile");
        std::cout<<"profile_probe editor_start="<<guidText(starting.guidProfile)<<"\n";
        require(SetPropW(window.focusEdit,L"ZapIME.ActivationProbe",reinterpret_cast<HANDLE>(1))!=FALSE,"probe_marker");
        checked("editor_switch",profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,TF_IPPMF_FORPROCESS));
        pumpFor(300);
        auto verifyFocus=[&]{
            TF_INPUTPROCESSORPROFILE current{};
            require(profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&current)==S_OK&&activeZap(current),"editor_active_zapime");
            require(GetForegroundWindow()==window.focusWindow&&GetFocus()==window.focusEdit,"editor_lost_focus");
        };
        auto sendKey=[&](WORD vk,DWORD settle){
            verifyFocus();
            INPUT pair[2]{};
            for(auto &k:pair){k.type=INPUT_KEYBOARD;k.ki.wVk=vk;k.ki.wScan=static_cast<WORD>(MapVirtualKeyW(vk,MAPVK_VK_TO_VSC));}
            pair[1].ki.dwFlags=KEYEVENTF_KEYUP;
            require(SendInput(2,pair,sizeof(INPUT))==2,"editor_system_keys");
            pumpFor(settle);verifyFocus();
        };
        auto key=[&](WORD vk){sendKey(vk,100);};
        auto body=[&]{
            wchar_t text[256]{};GetWindowTextW(window.focusEdit,text,256);return std::wstring(text);
        };
        verifyFocus();require(body().empty(),"editor_initially_empty");
        std::cout<<"profile_probe editor_active="<<guidText(ZapProfile)<<"\n";
        auto probeStage=[](const wchar_t *keyName){
            uintptr_t value=0;
            for(HWND sink=nullptr;(sink=FindWindowExW(HWND_MESSAGE,sink,L"STATIC",nullptr))!=nullptr;){
                DWORD pid=0;
                if(GetWindowThreadProcessId(sink,&pid)==GetCurrentThreadId()&&pid==GetCurrentProcessId())
                    value=std::max(value,reinterpret_cast<uintptr_t>(GetPropW(sink,keyName)));
            }
            return value;
        };
        std::cout<<"profile_probe loaded="<<(GetModuleHandleW(L"ZapIMETsf.dll")!=nullptr)
                 <<" stage="<<probeStage(L"ZapIME.Stage")
                 <<" launch="<<exercise::prop(window.focusEdit,L"ZapIME.ActivationProbe")<<"\n";
        if(assistant){
            assistantTest(window);verifyFocus();
        }else if(personal){
            historyTest(window.focusEdit);
            exercise::run(window.focusEdit,key,pumpFor,body,popup,[&]{return seedClipboard(window.focusEdit);});
        }else{
        std::optional<VisibilityTrace> continuity;
        for(char k:std::string("NIHAO")){
            auto begin=GetTickCount64();
            key(static_cast<WORD>(k));
            DWORD worker=0;GetWindowThreadProcessId(popup(),&worker);
            auto fault=probeStage(L"ZapIME.ServiceFailure");
            std::cout<<"profile_probe composition_step length="<<body().size()<<" visible="<<(popup()!=nullptr)
                     <<" drawn="<<exercise::prop(popup(),L"ZapIME.CandidateGeneration")
                     <<" elapsed="<<(GetTickCount64()-begin)<<" stage="<<probeStage(L"ZapIME.Stage")<<" worker="<<worker<<" fault="<<fault<<"\n";
            if(!continuity)continuity.emplace();
            else continuity->check();
        }
        pumpFor(250);
        continuity->check();
        continuity.reset();
        std::cout<<"PASS uninterrupted candidate window from first initial through full spelling\n";
        std::cout<<"profile_probe editor_preedit_length="<<body().size()<<" drawn="<<exercise::prop(popup(),L"ZapIME.CandidateGeneration")<<" candidate="<<candidateVisible()<<"\n";
        require(!body().empty()&&body()!=L"你好"&&candidateVisible(),"editor_composition_and_candidate");
        key('1');pumpFor(150);require(body()==L"你好"&&!candidateVisible(),"editor_selected_text");
        SetFocus(window.focusWindow);pumpFor(100);
        require(GetFocus()!=window.focusEdit&&body()==L"你好","editor_committed_after_blur");
        std::cout<<"PASS independent RichEdit TSF composition, candidate 1 and committed text after blur\n";
        SetFocus(window.focusEdit);pumpFor(100);verifyFocus();
        SendMessageW(window.focusEdit,EM_SETSEL,2,2);
        auto shifted=[&](WORD shift,std::initializer_list<WORD> letters){
            verifyFocus();
            std::vector<INPUT> events;
            auto add=[&](WORD vk,DWORD flags){
                INPUT k{};k.type=INPUT_KEYBOARD;k.ki.wVk=vk;
                k.ki.wScan=static_cast<WORD>(MapVirtualKeyW(vk,MAPVK_VK_TO_VSC));k.ki.dwFlags=flags;
                events.push_back(k);
            };
            add(shift,0);
            for(WORD vk:letters){add(vk,0);add(vk,KEYEVENTF_KEYUP);}
            add(shift,KEYEVENTF_KEYUP);
            auto count=static_cast<UINT>(events.size());
            require(SendInput(count,events.data(),sizeof(INPUT))==count,"editor_shift_chord");
            pumpFor(250);verifyFocus();
        };
        shifted(VK_LSHIFT,{'U','I'});
        require(body()==L"你好UI"&&!candidateVisible(),"held_shift_UI");
        auto chinese=[&](const std::wstring &prefix){
            for(char k:std::string("NIHAO"))key(static_cast<WORD>(k));
            require(candidateVisible(),"chinese_after_shift");key(VK_SPACE);
            require(body()==prefix+L"你好"&&!candidateVisible(),"chinese_commit_after_shift");
        };
        chinese(L"你好UI");
        std::cout<<"PASS held Shift UI and unchanged Chinese mode\n";
        key(VK_LSHIFT);
        require(popupText()==L"英","english_hint");
        key('A');
        std::cout<<"profile_probe editor_hint_after_a="<<(popupText()==L"英")<<" popup="<<(popup()!=nullptr)<<"\n";
        require(!popup(),"hint_dismissed");key('B');
        std::cout<<"profile_probe editor_after_shift_letters="<<(body()==L"你好UI你好ab")<<"\n";
        key(VK_SPACE);
        std::cout<<"profile_probe editor_after_shift_length="<<body().size()<<"\n";
        require(body()==L"你好UI你好ab ","left_shift_english");
        key(VK_RSHIFT);require(popupText()==L"中","chinese_hint");
        pumpFor(950);require(!popup(),"hint_timeout");
        std::cout<<"PASS candidate mode hints, immediate dismissal and timeout\n";
        chinese(L"你好UI你好ab ");
        std::cout<<"PASS left and right bare Shift switch English and Chinese\n";
        key('N');key('I');shifted(VK_RSHIFT,{'U','I'});
        require(body()==L"你好UI你好ab 你好niUI","mixed_preedit_shift");
        key('H');key('I');key(VK_LSHIFT);key('X');key(VK_SPACE);
        require(body()==L"你好UI你好ab 你好niUIhix ","bare_shift_preserves_preedit");
        shifted(VK_LSHIFT,{VK_SPACE});
        shifted(VK_LSHIFT,{'1'});chinese(L"你好UI你好ab 你好niUIhix ！");
        std::cout<<"PASS mixed preedit, Shift+Space and shifted punctuation\n";
        auto prior=body();key('N');key('I');key(VK_ESCAPE);
        require(body()==prior,"escape_cancel");
        key('U');key('I');key(VK_RETURN);require(body()==prior+L"ui","return_raw");
        key('N');key(VK_BACK);require(body()==prior+L"ui","backspace_empty");
        require(!(GetKeyState(VK_CAPITAL)&1),"unexpected_caps_state");
        key(VK_CAPITAL);key('U');key('I');key(VK_CAPITAL);
        require(body()==prior+L"uiUI"&&!(GetKeyState(VK_CAPITAL)&1),"caps_lock_direct");
        chinese(prior+L"uiUI");
        std::cout<<"PASS Escape, Enter raw, Backspace and Caps Lock passthrough\n";
        prior=body();shifted(VK_LSHIFT,{VK_LEFT});
        DWORD start=0,end=0;
        SendMessageW(window.focusEdit,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
        require(end==prior.size()&&start+1==end,"shift_left_selection");
        key(VK_RIGHT);chinese(prior);
        shifted(VK_CONTROL,{'A'});
        SendMessageW(window.focusEdit,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
        wchar_t selected[256]{};
        require(GetWindowTextLengthW(window.focusEdit)<250,"bounded_selection");
        SendMessageW(window.focusEdit,EM_GETSELTEXT,0,reinterpret_cast<LPARAM>(selected));
        std::wstring selectedText(selected);
        std::cout<<"profile_probe editor_ctrl_a start="<<start<<" end="<<end<<" body="<<body().size()
                 <<" selected="<<selectedText.size()<<" trailing_cr="<<(!selectedText.empty()&&selectedText.back()==L'\r')<<"\n";
        // RichEdit may include its terminal paragraph mark in a Select All.
        require(start==0&&end>=body().size()&&end<=body().size()+1&&
                (selectedText==body()||selectedText==body()+L"\r"),"ctrl_a_selection");
        prior=body();key(VK_LSHIFT);key(VK_RSHIFT);
        require(body()==prior,"shift_preserves_selection");
        shifted(VK_LSHIFT,{'U','I'});require(body()==L"UI","replace_entire_selection");
        std::cout<<"PASS Shift+Left, Ctrl+A and no selection overwrite\n";
        // Keep the editor deadline and per-key focus checks. Only wait a full
        // frame-settling interval at the end of each synthetic spelling.
        auto typeCode=[&](const std::string &code){
            for(size_t i=0;i<code.size();++i)
                sendKey(static_cast<WORD>(code[i]),i+1==code.size()?100:30);
        };
        auto compose=[&]{
            typeCode("NIHAO");
            require(candidateVisible(),"candidate_initial");
        };
        auto cursor=[&]{
            DWORD low=0,high=0;
            SendMessageW(window.focusEdit,EM_GETSEL,reinterpret_cast<WPARAM>(&low),reinterpret_cast<LPARAM>(&high));
            require(low==high,"collapsed_caret");return low;
        };
        key(VK_OEM_MINUS);key(VK_OEM_PLUS);shifted(VK_LSHIFT,{VK_OEM_PLUS});
        require(body()==L"UI-=+","idle_operators");
        key(VK_OEM_COMMA);key(VK_OEM_PERIOD);shifted(VK_LSHIFT,{VK_OEM_2,'1'});
        require(body()==L"UI-=+，。？！","chinese_marks_idle");
        prior=body();key('3');key(VK_OEM_PERIOD);key('1');key('4');
        require(body()==prior+L"3.14","decimal_dot");
        prior=body();shifted(VK_CONTROL,{VK_OEM_PERIOD});key(VK_OEM_COMMA);
        shifted(VK_CONTROL,{VK_OEM_PERIOD});key(VK_OEM_COMMA);
        require(body()==prior+L",，","toggle_mark_shortcut");
        prior=body();key(VK_LSHIFT);key(VK_OEM_COMMA);shifted(VK_LSHIFT,{'1'});key(VK_LSHIFT);
        require(body()==prior+L",!","english_marks");
        prior=body();compose();key(VK_OEM_COMMA);
        require(body()==prior+L"你好，"&&!popup(),"candidate_plus_mark");
        prior=body();compose();key(VK_SPACE);key(VK_DECIMAL);key(VK_OEM_PERIOD);
        require(body()==prior+L"你好.。","keypad_dot_and_main_period");
        prior=body();compose();key(VK_DECIMAL);
        require(body()==prior+L"你好."&&!popup(),"keypad_dot_after_preedit");
        std::cout<<"PASS W1 Chinese and English marks, decimal, operators and punctuation toggle\n";
        std::cout<<"PASS keypad decimal after Chinese and during preedit, main period unchanged\n";
        prior=body();typeCode("YOU");key('4');
        require(body()==prior+L"\U0001F449"&&!popup(),"you_point_right");
        typeCode("YOU");key('5');
        require(body()==prior+L"\U0001F449\u2192"&&!popup(),"you_arrow_right");
        std::cout<<"PASS you right-pointing hand and arrow selected by number\n";
        prior=body();typeCode("NIHSO");key(VK_HOME);require(cursor()==prior.size(),"caret_home");
        key(VK_END);key(VK_LEFT);key(VK_LEFT);require(cursor()==prior.size()+3,"move_to_typo");
        key(VK_DELETE);key('A');
        require(body()==prior+L"nihao"&&cursor()==prior.size()+4,"retain_tail_on_edit");
        key(VK_RIGHT);require(candidateVisible(),"refresh_after_caret");key(VK_SPACE);
        require(body()==prior+L"你好"&&!popup(),"commit_corrected_once");
        prior=body();typeCode("NIHSO");key(VK_LEFT);key(VK_BACK);key('A');key(VK_END);key(VK_RETURN);
        require(body()==prior+L"nihao","middle_backspace_raw");
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        require(body()==L"UI","restore_fixture_after_edit");
        std::cout<<"PASS W2 move, delete, edit and preserve the trailing syllable\n";
        typeCode("NIHSO");
        POINTL pos{};
        SendMessageW(window.focusEdit,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&pos),5);
        RECT area{};GetClientRect(window.focusEdit,&area);
        require(PtInRect(&area,{pos.x+1,pos.y+3}),"click_in_own_edit");
        auto xy=MAKELPARAM(pos.x+1,pos.y+3);
        SendMessageW(window.focusEdit,WM_LBUTTONDOWN,MK_LBUTTON,xy);
        SendMessageW(window.focusEdit,WM_LBUTTONUP,0,xy);
        pumpFor(100);verifyFocus();
        std::cout<<"profile_probe clicked_caret offset="<<cursor()<<" active="<<(popup()!=nullptr)
                 <<" stage="<<probeStage(L"ZapIME.Stage")<<" unchanged="<<(body()==L"UInihso")<<"\n";
        require(cursor()==5&&candidateVisible()&&body()==L"UInihso","click_preserves_preedit");
        key(VK_DELETE);key('A');key(VK_END);
        require(body()==L"UInihao"&&popup(),"clicked_caret_correction");
        key(VK_SPACE);require(body()==L"UI你好"&&!popup(),"clicked_caret_commit");
        typeCode("NIHSO");
        SendMessageW(window.focusEdit,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&pos),1);
        xy=MAKELPARAM(pos.x+1,pos.y+3);
        SendMessageW(window.focusEdit,WM_LBUTTONDOWN,MK_LBUTTON,xy);
        SendMessageW(window.focusEdit,WM_LBUTTONUP,0,xy);
        pumpFor(100);verifyFocus();
        require(cursor()==1&&body()==L"UI你好nihso"&&!popup(),"outside_click_stays_in_app");
        std::cout<<"PASS W2 RichEdit click inside preedit and correct middle syllable\n";
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        key('N');key('I');
        {
            VisibilityTrace trace;
            for(WORD k:{WORD('H'),WORD('A'),WORD('O'),WORD(VK_BACK),WORD('O')}){
                key(k);trace.check();
            }
            require(candidateVisible(),"candidate_refreshed");
            key(VK_ESCAPE);
            require(trace.hides>0&&!popup()&&body()==L"UI","candidate_trace_detects_cancel");
        }
        std::cout<<"PASS continuous candidate updates without hiding, including backspace and explicit dismissal\n";
        compose();auto first=popupText();
        require(first.find(L"5 ")!=std::wstring::npos&&first.find(L"6 ")==std::wstring::npos,"five_only");
        key(VK_PRIOR);require(popupText()==first,"no_wrap");
        key(VK_NEXT);auto second=popupText();
        require(second!=first&&second.find(L"1 ")==0&&body().find(L"UI")==0,"next_page");
        key(VK_PRIOR);require(popupText()==first,"previous_page");
        key(VK_OEM_MINUS);require(popupText()==first,"minus_first_page");
        key(VK_OEM_PLUS);require(popupText()==second,"equals_forward");
        key(VK_OEM_MINUS);require(popupText()==first,"minus_back");
        shifted(VK_LSHIFT,{VK_OEM_PLUS});require(popupText()==second,"plus_forward");
        key(VK_SUBTRACT);require(popupText()==first,"numpad_subtract");
        key(VK_ADD);require(popupText()==second,"numpad_add");
        key(VK_OEM_MINUS);require(popupText()==first&&body()==L"UInihao","paging_preserves_code");
        key(VK_DOWN);require(popupText().find(first+L"\n")==0,"keyboard_expand");
        key(VK_UP);require(popupText()==first,"keyboard_collapse");
        key(VK_DOWN);key(VK_DOWN);key(VK_SPACE);
        require(body()==L"UI你好吗"&&!popup(),"space_uses_highlight");
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});compose();
        std::cout<<"PASS W1 symbol paging, keypad and keyboard candidate navigation\n";
        auto mouse=[&](int x,UINT msg,int y=23){
            HWND h=popup();require(h!=nullptr,"popup_mouse_target");
            RECT r{};GetClientRect(h,&r);auto d=GetDpiForWindow(h);
            int margin=zapui::px(16,d),height=r.bottom-2*margin;
            bool expanded=popupText().find(L'\n')!=std::wstring::npos;
            require(expanded?(height==zapui::px(50,d)+zapui::px(40,d)||
                              height==zapui::px(50,d)+2*zapui::px(40,d)):
                             height==zapui::px(46,d),"popup_height");
            int at=x<0?r.right-margin+zapui::px(x,d):margin+zapui::px(x,d);
            SendMessageW(h,msg,msg==WM_LBUTTONDOWN?MK_LBUTTON:0,MAKELPARAM(at,margin+zapui::px(y,d)));
            pumpFor(50);verifyFocus();
        };
        auto click=[&](int x){mouse(x,WM_LBUTTONDOWN);mouse(x,WM_LBUTTONUP);};
        auto expand=[&]{
            click(-50);
            auto text=popupText();
            auto endWord=second.find(L"  ",2);
            require(endWord!=std::wstring::npos&&text.find(first+L"\n"+second.substr(2,endWord-2))==0,
                    "expanded_preserves_first_and_shows_more");
            return text;
        };
        auto unfolded=expand();
        RECT surface{};auto windowBar=popup();
        require(GetWindowRect(windowBar,&surface)&&
                SendMessageW(windowBar,WM_NCHITTEST,0,MAKELPARAM(surface.left+1,surface.top+1))==HTTRANSPARENT,
                "transparent_shadow");
        click(-50);require(popupText()==unfolded,"already_expanded");
        click(-78);require(popupText()==first,"collapse_keeps_page");
        click(-78);require(popupText()==first,"already_collapsed");
        auto expandedTurn=[&](WORD vk,uintptr_t expected,const std::wstring &line,const char *check){
            auto oldPage=exercise::prop(popup(),L"ZapIME.CandidatePage");
            key(vk);
            const auto deadline=GetTickCount64()+80;
            while(popup()&&exercise::prop(popup(),L"ZapIME.CandidatePage")==oldPage&&GetTickCount64()<deadline)
                pumpFor(10);
            verifyFocus();
            const auto actual=exercise::prop(popup(),L"ZapIME.CandidatePage");
            std::cout<<"profile_probe expanded_turn from="<<oldPage<<" to="<<actual
                     <<" expected="<<expected<<" matched="<<(popupText().find(line)==0)<<"\n";
            require(actual==expected&&popupText().find(line)==0&&body()==L"UInihao",check);
        };
        expand();expandedTurn(VK_NEXT,2,second,"expanded_keyboard_next");
        expandedTurn(VK_PRIOR,1,first,"expanded_keyboard_previous");
        if(popupText()!=first)click(-78);
        mouse(32,WM_LBUTTONDOWN);key(VK_BACK);key('O');mouse(32,WM_LBUTTONUP);
        require(popupText()==first&&candidateVisible(),"stale_click_after_refresh");
        mouse(32,WM_LBUTTONDOWN);key(VK_NEXT);mouse(32,WM_LBUTTONUP);
        require(popupText()==second,"stale_click_after_page");
        auto selectionState=[&](const char *which){
            const auto current=body();
            std::cout<<"profile_probe "<<which<<" length="<<current.size()<<" popup="<<(popup()!=nullptr)
                     <<" suffix="<<(current==L"UI你hao")<<" final="<<(current==L"UI你好")
                     <<" correct_rest="<<(popupText().find(L"1 好  ")==0)<<"\n";
        };
        auto commitPage=[&](WORD vk){
            auto stop=second.find(L"  ",2);require(stop!=std::wstring::npos&&stop>2,"page_label");
            auto prefix=L"UI"+second.substr(2,stop-2);
            key(vk);
            selectionState("page_prefix");
            require(body().find(prefix)==0,"page_selected_prefix");
            // A single-character candidate can leave a second syllable.
            if(popup())key(VK_SPACE);
            selectionState("page_final");
            require(body().find(prefix)==0&&!popup(),"page_committed");
            return body();
        };
        auto selectedPage=commitPage(VK_SPACE);
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();key(VK_DOWN);
        for(int i=0;i<5;++i)key(VK_DOWN);
        auto numberedSecond=popupText();
        auto split=numberedSecond.find(L"\n1 ");
        require(split!=std::wstring::npos&&numberedSecond.find(L"1 ")==split+1&&
                numberedSecond.substr(split+1).find(second.substr(0,second.find(L"  ",2)))==0,
                "expanded_number_moves_off_first_row");
        key(VK_UP);require(popupText().find(first+L"\n")==0,"expanded_numbers_return");
        key(VK_DOWN);require(popupText()==numberedSecond,"expanded_numbers_repeat");
        require(commitPage('1')==selectedPage,"expanded_active_digit_matches_page");
        std::cout<<"PASS expanded digits follow keyboard row and commit matching candidate"<<std::endl;
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();expand();
        mouse(32,WM_LBUTTONDOWN,67);mouse(32,WM_LBUTTONUP,67);
        selectionState("mouse_prefix");
        require(body().find(L"UI"+second.substr(2,second.find(L"  ",2)-2))==0,"expanded_first_extra_prefix");
        if(popup())key(VK_SPACE);
        selectionState("mouse_final");
        require(body()==selectedPage&&!popup(),"expanded_click_matches_next_page");
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();expand();key('2');require(body()==L"UI你好吗"&&!popup(),"expanded_digit_first_row");
        std::cout<<"PASS candidate expand and collapse, extra row selection and first row digits\n";
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();key(VK_NEXT);require(commitPage('1')==selectedPage,"page_digit_matches_space");
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();key('2');auto keyboard=body();require(keyboard==L"UI你好吗","second_candidate");
        shifted(VK_CONTROL,{'A'});shifted(VK_LSHIFT,{'U','I'});
        compose();mouse(32,WM_LBUTTONDOWN);mouse(111,WM_MOUSEMOVE);mouse(111,WM_LBUTTONUP);
        require(candidateVisible(),"drag_cancel");
        click(111);require(body()==keyboard&&!popup(),"mouse_second_same_commit");
        compose();key('6');require(body()==keyboard+L"nihao6"&&!popup(),"unlisted_digit_preserves_raw");
        auto sentence=[&]{
            typeCode("NIJINTHENKAIX");
            auto label=popupText();
            require(label.find(L"1 你今天很开心  ")==0,"mixed_sentence_first");
            return label;
        };
        prior=body();sentence();key(VK_SPACE);
        require(body()==prior+L"你今天很开心"&&!popup(),"mixed_sentence_selected");
        for(auto finish:{VK_SPACE,VK_ESCAPE}){
            prior=body();auto label=sentence();
            auto split=label.find(L" 你今天  ");
            require(split!=std::wstring::npos&&split>0&&label[split-1]>=L'2'&&label[split-1]<=L'5',"partial_choice");
            key(static_cast<WORD>(label[split-1]));
            // The edit is synchronous. Its candidate frame is published on the
            // separate popup thread. Never replay selection or accept the old frame.
            auto remainder=prior+L"你今天henkaix";
            auto firstFrame=popupText();
            auto deadline=GetTickCount64()+80;
            while(body()==remainder&&popupText()==label&&GetTickCount64()<deadline)pumpFor(10);
            verifyFocus();
            auto currentFrame=popupText();
            std::cout<<"profile_probe partial_finish="<<finish<<" body_match="<<(body()==remainder)
                     <<" old_frame="<<(firstFrame==label)<<" visible="<<(popup()!=nullptr)
                     <<" label_match="<<(currentFrame.find(L"1 很开心  ")==0)<<"\n";
            require(body()==remainder,"partial_editor_remainder");
            require(currentFrame.find(L"1 很开心  ")==0,"partial_shows_remainder");
            key(static_cast<WORD>(finish));
            require(body()==prior+(finish==VK_SPACE?L"你今天很开心":L"你今天")&&!popup(),"partial_commit_or_cancel");
        }
        std::cout<<"PASS W2 W3 sentence selection and continuation or cancellation in RichEdit\n";
        // Upgrade while this application, RichEdit HWND and TSF image stay alive.
        auto editWindow=window.focusEdit;
        HMODULE bridge=nullptr;
        require(GetModuleHandleExW(0,L"ZapIMETsf.dll",&bridge)!=0,"retain_loaded_bridge");
        struct Pin {HMODULE h;~Pin(){FreeLibrary(h);}} pin{bridge};
        wchar_t file[32768]{};
        require(GetModuleFileNameW(bridge,file,32768)!=0,"bridge_path");
        auto root=fs::path(file).parent_path();
        auto pointer=root/L"current.txt";
        std::ifstream in(pointer,std::ios::binary);
        std::string mainBuild,baseBuild;
        std::getline(in,mainBuild);std::getline(in,baseBuild);in.close();
        require(mainBuild.size()==64&&baseBuild.size()==64&&mainBuild!=baseBuild,"distinct_builds");
        zapipc::recordRecovery(root,{mainBuild,baseBuild},"-");
        zapipc::recordRecovery(root,{mainBuild,baseBuild},baseBuild);
        require(zapipc::recovery(root).empty()&&zapipc::releases(root)==std::vector<std::string>{mainBuild,baseBuild},
                "transient_host_failure_is_not_a_failed_update");
        auto publish=[&](const std::string &primary,const std::string &fallback){
            auto temp=root/L"probe-next.txt";
            std::ofstream out(temp,std::ios::binary);
            out<<primary<<"\n"<<fallback;out.close();
            require(out.good()&&MoveFileExW(temp.c_str(),pointer.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),
                    "publish_test_build");
        };
        auto servicePid=[&](const std::string &hash){
            DWORD pid=0;
            require(GetWindowThreadProcessId(popup(),&pid)&&pid!=GetCurrentProcessId(),"separate_candidate_process");
            HANDLE worker=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            wchar_t image[32768]{};DWORD length=32768;
            BOOL ok=worker&&QueryFullProcessImageNameW(worker,0,image,&length);
            if(worker)CloseHandle(worker);
            require(ok&&fs::equivalent(image,root/("ZapIMEHost-"+hash+".exe")),"actual_host_image");
            require(GetModuleHandleW(L"ZapIMETsf.dll")==bridge&&GetFocus()==editWindow,"unchanged_editor_and_bridge");
            std::cout<<"profile_probe hot_update editor_pid="<<GetCurrentProcessId()<<" hwnd="<<editWindow
                     <<" bridge="<<bridge<<" service_pid="<<pid<<" service_sha256="<<hash<<"\n";
            return pid;
        };
        auto switchBack=[&]{
            checked("switch_out",profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,
                    PinyinClsid,PinyinProfile,nullptr,TF_IPPMF_FORPROCESS));
            pumpFor(150);
            TF_INPUTPROCESSORPROFILE control{};
            require(profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&control)==S_OK&&
                    control.clsid==PinyinClsid&&control.guidProfile==PinyinProfile&&!popup(),"active_builtin");
            checked("switch_in",profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,
                    ZapClsid,ZapProfile,nullptr,TF_IPPMF_FORPROCESS));
            pumpFor(200);verifyFocus();
        };
        auto exercise=[&](const std::string &hash){
            auto before=body();
            key('N');key('I');VisibilityTrace trace;
            key('H');key('A');key('O');trace.check();
            require(candidateVisible(),"upgrade_composition");
            DWORD pid=servicePid(hash);
            key('2');require(body()==before+L"你好吗"&&!popup(),"upgrade_commit");
            return pid;
        };
        try{
            publish(baseBuild,mainBuild);switchBack();
            DWORD original=exercise(baseBuild);
            HANDLE old=OpenProcess(SYNCHRONIZE,FALSE,original);
            require(old!=nullptr,"old_service_active");
            publish(mainBuild,baseBuild);
            key('N');key('I');
            DWORD stillRunning=0;
            require(GetWindowThreadProcessId(popup(),&stillRunning)&&stillRunning==original,"no_swap_on_key");
            key(VK_ESCAPE);
            require(zaplib::root().parent_path().filename()==L"isolated","journal_scope");
            auto opts=zapjournal::readPolicy();opts.history=opts.stats=true;
            auto enabled=zapjournal::request({{"op","configure"},{"rev",opts.rev},{"policy",opts}});
            require(!enabled.contains("error"),"journal_consent");
            switchBack();
            DWORD current=exercise(mainBuild);
            auto exited=WaitForSingleObject(old,1500);CloseHandle(old);
            require(original!=current&&exited==WAIT_OBJECT_0,"old_service_retired");
            // Keep the actual TSF DLL, process and RichEdit HWND. Removing only
            // our thread's forwarding property reproduces a pre-QuickEndpoint
            // protocol-4 sink without a second registration or a test DLL.
            {
                constexpr int chord=0x300+VK_OEM_1;
                zapquick::Binding binding;
                HWND sink=zapquick::endpoint(GetCurrentThreadId());
                require(sink&&binding.update(chord)&&binding.code()==chord,"quick_modern_bound");
                MSG queued{};
                queued.message=WM_HOTKEY;
                queued.wParam=1;
                queued.lParam=MAKELPARAM(MOD_CONTROL|MOD_SHIFT,VK_OEM_1);
                require(binding.accepts(queued),"quick_fresh_registration");
                HANDLE advertised=RemovePropW(sink,zapipc::quickEndpoint);
                require(advertised!=nullptr,"quick_hide_forwarding");
                struct RestoreEndpoint {
                    HWND sink; HANDLE advertised;
                    ~RestoreEndpoint(){if(advertised)SetPropW(sink,zapipc::quickEndpoint,advertised);}
                } restoreEndpoint{sink,advertised};
                require(zapquick::legacyForeground()&&!binding.accepts(queued)&&
                        binding.update(chord)&&!binding.code(),"quick_yield_to_active_legacy");
                require(zaplib::root().parent_path().filename()==L"isolated","quick_scope");
                auto before=body();
                auto sequence=GetClipboardSequenceNumber();
                verifyFocus();
                exercise::combo(editWindow,VK_OEM_1,true);
                auto clipboard=[](){return exercise::find(L"ZapIME.QuickClipboard");};
                auto until=GetTickCount64()+3000;
                while(!exercise::prop(clipboard(),L"ZapIME.ClipboardPreview")&&GetTickCount64()<until)pumpFor(20);
                DWORD quickHost=0;
                require(clipboard()&&GetWindowThreadProcessId(clipboard(),&quickHost)&&quickHost==current&&
                        exercise::prop(clipboard(),L"ZapIME.ClipboardReady")&&
                        exercise::prop(clipboard(),L"ZapIME.ClipboardPreview")&&body()==before,"quick_legacy_preview_new_host");
                key(VK_RETURN);
                until=GetTickCount64()+2000;
                while(clipboard()&&GetTickCount64()<until)pumpFor(20);
                pumpFor(100);
                require(!clipboard()&&body()==before+L"切换回归"&&sequence==GetClipboardSequenceNumber()&&
                        GetModuleHandleW(L"ZapIMETsf.dll")==bridge&&GetFocus()==editWindow,"quick_legacy_insert_once");
                require(SetPropW(sink,zapipc::quickEndpoint,advertised)!=FALSE,"quick_restore_forwarding");
                restoreEndpoint.advertised=nullptr;
                require(binding.update(chord)&&binding.code()==chord&&!binding.accepts(queued),"quick_rebind_drop_old_event");
                std::cout<<"PASS active protocol-4 legacy shortcut, same editor, new host preview and single TSF insert, global rebind\n";
            }
            {
                auto until=GetTickCount64()+3500;
                auto list=[](){return zapjournal::request({{"op","list"}});};
                while(list().value("total",0)==0&&GetTickCount64()<until)pumpFor(40);
                auto stored=list();
                require(stored.value("total",0)==1&&stored["rows"][0]["parts"].size()==1&&
                        stored["rows"][0]["parts"][0]["text"]=="你好吗","journal_real_tsf_commit");
                auto days=zapjournal::request({{"op","stats"}}).at("days");
                require(days.size()==1&&days[0][1]==3,"journal_real_counts");
                auto before=body();auto seq=GetClipboardSequenceNumber();
                auto sink=zapquick::endpoint(GetCurrentThreadId());
                zapquick::Binding clip,recover(0x4000);
                require(sink&&clip.update(0x300+VK_OEM_1)&&recover.update(opts.key)&&
                        !recover.update(clip.code())&&recover.code()==opts.key,"journal_conflict");
                require(PostMessageW(sink,zapipc::quickShortcut,reinterpret_cast<WPARAM>(editWindow),opts.key)!=FALSE,
                        "journal_route");
                auto panel=[](){return exercise::find(L"ZapIME.QuickClipboard");};
                until=GetTickCount64()+3000;
                while(!exercise::prop(panel(),L"ZapIME.RecoveryReady")&&GetTickCount64()<until)pumpFor(30);
                require(exercise::prop(panel(),L"ZapIME.RecoveryReady")&&!exercise::prop(panel(),L"ZapIME.RecoveryMarked")&&
                        body()==before,"journal_unchecked");
                key(VK_SPACE);pumpFor(100);
                require(exercise::prop(panel(),L"ZapIME.RecoveryMarked")==1,"journal_choose");
                key(VK_RETURN);until=GetTickCount64()+2500;
                while(panel()&&GetTickCount64()<until)pumpFor(30);
                pumpFor(150);
                require(!panel()&&body()==before+L"你好吗"&&seq==GetClipboardSequenceNumber()&&
                    zapjournal::request({{"op","stats"}}).at("days")==days&&
                    list().at("rows")==stored.at("rows"),"journal_insert_once_no_echo");
                require(recover.update(0)&&recover.code()==0&&clip.code()==0x300+VK_OEM_1,"journal_unbind");
                opts=zapjournal::readPolicy();opts.history=opts.stats=false;
                require(!zapjournal::request({{"op","configure"},{"rev",opts.rev},{"policy",opts}}).contains("error"),
                        "journal_disable");
                std::cout<<"PASS W11 W12 confirmed RichEdit commit, recovery and aggregate isolation\n";
            }
            // Represent the update helper's published record for this intentionally
            // missing service. The C# gate verifies the signed download separately.
            auto metadata=root/L"update.json";
            require(!fs::exists(metadata),"empty_update_fixture");
            std::ofstream state(metadata,std::ios::binary);
            state<<zapipc::Json{{"status","ready"},{"signedHash",std::string(64,'0')}}.dump();
            state.close();require(state.good(),"write_update_fixture");
            publish(std::string(64,'0'),mainBuild);switchBack();exercise(mainBuild);
            require(zapipc::releases(root)==std::vector<std::string>{mainBuild}&&
                    zapipc::recovery(root)==std::string(64,'0')+"\n"+mainBuild,"rollback_persisted");
            require(fs::remove(root/L"recovery.txt"),"clear_fixture_recovery");
            require(fs::remove(metadata),"clear_fixture_metadata");
            fs::remove(root/L"update.lock");
            std::cout<<"PASS W7 deferred switch and verified persistent rollback\n";
            publish(mainBuild,baseBuild);
        }catch(...){publish(mainBuild,baseBuild);throw;}
        std::cout<<"PASS same editor and TSF image, service replacement and invalid release fallback\n";
        compose();SetFocus(window.focusWindow);pumpFor(200);require(!popup(),"popup_blur");
        std::cout<<"PASS candidate keyboard and mouse pages, stale clicks, selection and blur\n";
        }
        passed=true;
    }catch(const std::exception &e){std::cerr<<"FAIL editor "<<e.what()<<"\n";}
    if(restore){
        HRESULT hr=profiles->ActivateProfile(previous.dwProfileType,previous.langid,previous.clsid,previous.guidProfile,previous.hkl,TF_IPPMF_FORPROCESS);
        result("editor_restore",hr);TF_INPUTPROCESSORPROFILE now{};
        clean=hr==S_OK&&profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&now)==S_OK&&now.dwProfileType==previous.dwProfileType
            &&now.langid==previous.langid&&now.clsid==previous.clsid&&now.guidProfile==previous.guidProfile&&now.hkl==previous.hkl;
    }
    clean=window.closeFocusWindow()&&clean;
    if(active)clean=threads->Deactivate()==S_OK&&clean;
    if(layout&&GetKeyboardLayout(0)!=layout)clean=ActivateKeyboardLayout(layout,0)&&GetKeyboardLayout(0)==layout&&clean;
    profiles.Reset();threads.Reset();if(lib)FreeLibrary(lib);OleUninitialize();
    std::cout<<"profile_probe editor_cleanup="<<(clean?"PASS":"FAIL")<<"\n";return passed&&clean?0:1;
}
static bool queryFreshProcess(const wchar_t *mode=L"--query-runtime"){
    wchar_t executable[MAX_PATH]{};DWORD length=GetModuleFileNameW(nullptr,executable,MAX_PATH);require(length>0&&length<MAX_PATH,"child_executable_path");
    std::wstring command=L"\""+std::wstring(executable)+L"\" "+mode;
    STARTUPINFOW start{};start.cb=sizeof(start);start.dwFlags=STARTF_USESTDHANDLES;
    start.hStdInput=GetStdHandle(STD_INPUT_HANDLE);start.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);start.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};std::cout.flush();std::cerr.flush();
    BOOL created=CreateProcessW(executable,command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&start,&child);
    std::cout<<"profile_probe child_started="<<(created?1:0)<<" error="<<(created?0:GetLastError())<<"\n";if(!created)return false;
    CloseHandle(child.hThread);DWORD exitCode=1;bool finished=false,quit=false;
    ULONGLONG deadline=GetTickCount64()+((!wcscmp(mode,L"--editor")||!wcscmp(mode,L"--personal-editor")||
        !wcscmp(mode,L"--assistant-editor")||!wcscmp(mode,L"--browser"))?45000:15000);
    while(GetTickCount64()<deadline){
        ULONGLONG now=GetTickCount64();if(now>=deadline)break;
        DWORD remaining=static_cast<DWORD>(deadline-now);if(remaining>250)remaining=250;
        DWORD waited=MsgWaitForMultipleObjectsEx(1,&child.hProcess,remaining,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(waited==WAIT_OBJECT_0){finished=GetExitCodeProcess(child.hProcess,&exitCode)!=FALSE;break;}
        if(waited==WAIT_FAILED)break;
        // The parent owns a window. Dispatch its bounded message batches while
        // the independent child requests ordinary foreground/focus transitions.
        MSG message{};for(int count=0;count<64&&PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++count){
            if(message.message==WM_QUIT){quit=true;break;}TranslateMessage(&message);DispatchMessageW(&message);
        }
        if(quit)break;
    }
    // Only the parent owns registration. A child timeout fails the gate and
    // never bypasses the parent's mandatory rollback.
    if(!finished){TerminateProcess(child.hProcess,1);WaitForSingleObject(child.hProcess,2000);}
    CloseHandle(child.hProcess);std::cout<<"profile_probe child_finished="<<(finished?1:0)<<" exit="<<exitCode<<"\n";return finished&&exitCode==0;
}
// Enable only the two named profiles in the disposable user's empty zh-CN
// fixture. Never set a default, clear other TIPs, or use FORSESSION.
static bool enableFixtureTip(bool zap,bool enable) noexcept {
    HMODULE lib=LoadLibraryExW(L"input.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return false;
    using Install=BOOL(WINAPI *)(LPCWSTR,DWORD);
    auto install=reinterpret_cast<Install>(GetProcAddress(lib,"InstallLayoutOrTip"));
    const wchar_t *tip=zap?
        L"0x0804:{D72EF286-C9D0-4AAE-B13A-18E84F59B765}{042DCDBD-B1DC-4A0D-931C-567221A172E8}":
        L"0x0804:{81D4E9C9-1D3B-41BC-9E6C-4B40BF79E35E}{FA550B04-5AD7-411F-A5AC-CA038EC515D7}";
    bool ok=install&&install(tip,enable?0:1);
    FreeLibrary(lib);
    std::cout<<"profile_probe fixture_tip="<<(zap?"zap":"pinyin")<<" enable="<<enable<<" ok="<<ok<<"\n";
    return ok;
}
struct Probe {
    bool pinyinTip=false,zapTip=false;
    bool com=false,owned=false,threadActive=false,activationAttempted=false,loadedLayout=false,haveBefore=false,ownsData=false;
    OwnedFocusWindow focus;
    HMODULE dll=nullptr;
    HKL beforeLayout=nullptr,chineseLayout=nullptr;
    Registration unregisterProfile=nullptr;
    ComPtr<ITfInputProcessorProfileMgr> profiles;
    ComPtr<ITfCategoryMgr> categories;
    ComPtr<ITfThreadMgr> threads;
    TF_INPUTPROCESSORPROFILE before{};
    fs::path data;
    const std::wstring key=std::wstring(L"Software\\Classes\\CLSID\\")+ZapClsidText;
    HRESULT reopenManagers() noexcept {
        profiles.Reset();categories.Reset();CoFreeUnusedLibrariesEx(0,0);
        HRESULT hr=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&profiles));if(hr!=S_OK)return hr;
        return CoCreateInstance(CLSID_TF_CategoryMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&categories));
    }
    bool cleanup() noexcept {
        bool ok=true;
        if(activationAttempted&&profiles){HRESULT hr=profiles->DeactivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,TF_IPPMF_FORPROCESS);result("deactivate",hr);ok=SUCCEEDED(hr)&&ok;activationAttempted=false;}
        if(beforeLayout){ok=ActivateKeyboardLayout(beforeLayout,0)!=nullptr&&ok;beforeLayout=nullptr;}
        if(haveBefore&&profiles){HRESULT hr=profiles->ActivateProfile(before.dwProfileType,before.langid,before.clsid,before.guidProfile,before.hkl,TF_IPPMF_FORPROCESS);result("restore_previous",hr);ok=hr==S_OK&&ok;haveBefore=false;}
        if(threadActive&&threads){HRESULT hr=threads->Deactivate();result("thread_deactivate",hr);ok=hr==S_OK&&ok;threadActive=false;}
        threads.Reset();
        if(zapTip)ok=enableFixtureTip(true,false)&&ok;
        if(pinyinTip)ok=enableFixtureTip(false,false)&&ok;
        if(owned&&unregisterProfile){
            HRESULT hr=unregisterProfile();result("unregister",hr);ok=hr==S_OK&&ok;
            profiles.Reset();categories.Reset();CoFreeUnusedLibrariesEx(0,0);
            try{pumpFor(2000);ok=queryFreshProcess(L"--removed")&&ok;}catch(...){ok=false;}
            owned=false;
        }
        profiles.Reset();categories.Reset();
        bool focusRestored=focus.closeFocusWindow();std::cout<<"profile_probe owned_window_cleanup="<<(focusRestored?"PASS":"FAIL")<<"\n";ok=focusRestored&&ok;
        if(dll){FreeLibrary(dll);dll=nullptr;}
        if(com){CoFreeUnusedLibrariesEx(0,0);CoUninitialize();com=false;}
        if(loadedLayout&&chineseLayout){ok=UnloadKeyboardLayout(chineseLayout)!=FALSE&&ok;loadedLayout=false;}
        if(ownsData){std::error_code error;fs::remove_all(data,error);ok=!error&&ok;ownsData=false;}
        std::cout<<"profile_probe cleanup="<<(ok?"PASS":"FAIL")<<"\n";
        return ok;
    }
};
int main(int argc,char **argv){
    Probe probe;int code=1;
    try{
        // This executable is not part of local ctest/build_windows execution.
        require(env(L"GITHUB_ACTIONS")==L"true"&&env(L"RUNNER_ENVIRONMENT")==L"github-hosted"&&digits(env(L"GITHUB_RUN_ID"))&&digits(env(L"GITHUB_RUN_ATTEMPT")),"dedicated_github_hosted_runner_required");
        bool browser=argc==2&&std::string(argv[1])=="--browser";
        bool verify=browser||(argc==2&&std::string(argv[1])=="--verify");
        bool removed=argc==2&&std::string(argv[1])=="--removed";
        bool personal=argc==2&&std::string(argv[1])=="--personal-editor";
        bool assistant=argc==2&&std::string(argv[1])=="--assistant-editor";
        bool editor=personal||assistant||(argc==2&&std::string(argv[1])=="--editor");
        require(argc==1||verify||removed||editor||(argc==2&&(std::string(argv[1])=="--query-only"||std::string(argv[1])=="--query-runtime"||std::string(argv[1])=="--control")),"invalid_probe_arguments");
        environmentSummary();
        if(argc==2&&!verify&&!removed&&!editor&&std::string(argv[1])!="--control")return queryOnly(std::string(argv[1])!="--query-only");
        require(env(L"ZAPIME_EMPTY_ZH_FIXTURE")==env(L"GITHUB_RUN_ID"),"dedicated_empty_zh_fixture_required");
        if(browser)exercise::isolate();
        if(argc==2&&std::string(argv[1])=="--control")return queryOnly(true,true);
        if(editor)return editorTest(personal,assistant);
        HRESULT comHr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);probe.com=SUCCEEDED(comHr);checked("com_init",comHr);
        checked("profiles",CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&probe.profiles)));
        ComPtr<ITfInputProcessorProfiles> parentLanguages;
        checked("parent_languages",probe.profiles.As(&parentLanguages));comparison("parent",parentLanguages.Get());parentLanguages.Reset();
        checked("category_manager",CoCreateInstance(CLSID_TF_CategoryMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&probe.categories)));
        bool categoryPresent=false;
        wchar_t module[MAX_PATH]{};DWORD length=GetModuleFileNameW(nullptr,module,MAX_PATH);require(length>0&&length<MAX_PATH,"executable_path");
        fs::path path=fs::path(module).parent_path()/L"ZapIMETsf.dll";
        if(removed){
            TF_INPUTPROCESSORPROFILE gone{};
            HRESULT hr=probe.profiles->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,&gone);
            result("query_after_unregister",hr);
            checked("query_category_after_unregister",keyboardCategory(probe.categories.Get(),categoryPresent));
            std::cout<<"profile_probe removed category="<<categoryPresent<<" com_absent="<<absentKey(probe.key)<<"\n";
            require(hr!=S_OK&&!categoryPresent&&absentKey(probe.key),"verify_removed");
            return probe.cleanup()?0:1;
        }
        if(!verify){
            checked("category_before",keyboardCategory(probe.categories.Get(),categoryPresent));require(!categoryPresent,"refuse_existing_zapime_category");
            TF_INPUTPROCESSORPROFILE existing{};HRESULT existingHr=probe.profiles->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,&existing);
            require(existingHr!=S_OK&&absentKey(probe.key)&&absentAt(HKEY_LOCAL_MACHINE,probe.key)
                    &&absentAt(HKEY_CURRENT_USER,std::wstring(L"Software\\Microsoft\\CTF\\TIP\\")+ZapClsidText)
                    &&absentAt(HKEY_LOCAL_MACHINE,std::wstring(L"Software\\Microsoft\\CTF\\TIP\\")+ZapClsidText),"refuse_existing_zapime_registration");
            PWSTR appData=nullptr;checked("local_appdata",SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&appData));probe.data=fs::path(appData)/L"ZapIME";CoTaskMemFree(appData);
            require(!fs::exists(probe.data),"refuse_existing_zapime_data");
            probe.ownsData=true; // Reserved only after proving absence on this disposable runner.
            probe.pinyinTip=true;require(enableFixtureTip(false,true),"enable_pinyin_fixture");
            pumpFor(700);
            probe.dll=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);require(probe.dll!=nullptr,"load_exact_sibling_dll");
            auto install=reinterpret_cast<Registration>(GetProcAddress(probe.dll,"DllRegisterServer"));probe.unregisterProfile=reinterpret_cast<Registration>(GetProcAddress(probe.dll,"DllUnregisterServer"));require(install&&probe.unregisterProfile,"registration_exports");
            // Windows 8+ LoadKeyboardLayout requires a window with keyboard focus.
            // Prepare the real runtime locale before querying the new profile.
            probe.beforeLayout=GetKeyboardLayout(0);require(probe.beforeLayout!=nullptr,"initial_thread_layout");
            probe.focus.createFocusWindow();
            checked("thread_manager",CoCreateInstance(CLSID_TF_ThreadMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&probe.threads)));TfClientId client=TF_CLIENTID_NULL;checked("thread_activate",probe.threads->Activate(&client));probe.threadActive=true;
            HRESULT beforeHr=probe.profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&probe.before);result("query_previous",beforeHr);probe.haveBefore=beforeHr==S_OK;
            int count=GetKeyboardLayoutList(0,nullptr);require(count>0&&count<=256,"keyboard_layout_count");std::vector<HKL> layouts(static_cast<size_t>(count));require(GetKeyboardLayoutList(count,layouts.data())==count,"keyboard_layout_snapshot");
            for(HKL layout:layouts)if(LOWORD(reinterpret_cast<ULONG_PTR>(layout))==ZapLanguage){probe.chineseLayout=layout;break;}
            if(!probe.chineseLayout){probe.chineseLayout=LoadKeyboardLayoutW(L"00000804",KLF_NOTELLSHELL);probe.loadedLayout=probe.chineseLayout!=nullptr&&std::find(layouts.begin(),layouts.end(),probe.chineseLayout)==layouts.end();}
            require(probe.chineseLayout!=nullptr&&LOWORD(reinterpret_cast<ULONG_PTR>(probe.chineseLayout))==ZapLanguage,"chinese_layout_available");
            require(ActivateKeyboardLayout(probe.chineseLayout,0)!=nullptr&&LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(0)))==ZapLanguage,"thread_language_matches");
            std::cout<<"profile_probe chinese_runtime_layout_ready=PASS newly_loaded="<<(probe.loadedLayout?1:0)<<"\n";
            std::cout<<"profile_probe stage=before_registration\n";
            bool controlRestored=queryFreshProcess(L"--control");
            std::cout<<"profile_probe stage=after_control restored="<<controlRestored<<"\n";
            // Own cleanup before calling an installer that can partially fail.
            probe.owned=true;checked("register",install());
            probe.zapTip=true;require(enableFixtureTip(true,true),"enable_zap_fixture");
            pumpFor(700);
            bool childVisible=queryFreshProcess();
            require(childVisible,"fresh_process_profile_and_category_visible");
            require(controlRestored,"control_selected_and_restored");
            require(queryFreshProcess(L"--verify"),"fresh_process_activation");
            // Exercise the packaged pointer before the upgrade fixture mutates it.
            const bool libraryPassed=queryFreshProcess(L"--personal-editor");
            const bool assistantPassed=queryFreshProcess(L"--assistant-editor");
            const bool typingPassed=queryFreshProcess(L"--editor");
            const bool browserPassed=queryFreshProcess(L"--browser");
            require(typingPassed,"independent_editor_typing");
            require(libraryPassed,"independent_personal_library");
            require(assistantPassed,"independent_assistant_editor");
            require(browserPassed,"independent_browser_typing");
        }else{
            probe.beforeLayout=GetKeyboardLayout(0);require(probe.beforeLayout!=nullptr,"verify_layout");
            probe.focus.createFocusWindow();
            checked("verify_threads",CoCreateInstance(CLSID_TF_ThreadMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&probe.threads)));
            TfClientId id=TF_CLIENTID_NULL;checked("verify_thread_activate",probe.threads->Activate(&id));probe.threadActive=true;
            checked("verify_previous",probe.profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&probe.before));probe.haveBefore=true;
            // Diagnose actual system COM resolution before a later profile-query
            // failure can hide it. Still require this result at the original gate.
            ComPtr<ITfTextInputProcessorEx> systemProcessor;
            HRESULT systemComHr=CoCreateInstance(ZapClsid,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&systemProcessor));
            result("registered_com_resolution",systemComHr);systemProcessor.Reset();
            // Registration ran through different COM instances inside the DLL.
            // Query with fresh managers after releasing prior enumerator caches.
            checked("fresh_managers_after_register",probe.reopenManagers());
            TF_INPUTPROCESSORPROFILE registered{};HRESULT registeredHr=probe.profiles->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,&registered);result("query_registered",registeredHr);
            require(registeredHr==S_OK,"query_registered");
            std::cout<<"profile_probe queried type="<<registered.dwProfileType<<" lang=0x"<<std::hex<<registered.langid<<" flags=0x"<<registered.dwFlags<<std::dec<<" clsid="<<guidText(registered.clsid)<<" profile="<<guidText(registered.guidProfile)<<" category="<<guidText(registered.catid)<<"\n";
            require(registered.dwProfileType==TF_PROFILETYPE_INPUTPROCESSOR&&registered.langid==ZapLanguage&&registered.clsid==ZapClsid&&registered.guidProfile==ZapProfile,"registered_identity");
            // This runner returns GUID_NULL in GetProfile.catid. Verify actual
            // registration through the category manager rather than assume that
            // optional-looking returned field describes its current membership.
            checked("enumerate_keyboard_category",keyboardCategory(probe.categories.Get(),categoryPresent));require(categoryPresent,"registered_keyboard_category_membership");
            require((registered.dwFlags&TF_IPP_FLAG_ENABLED)!=0,"registered_enabled");
            wchar_t registeredPath[MAX_PATH]{};DWORD pathBytes=sizeof(registeredPath);
            require(RegGetValueW(HKEY_CURRENT_USER,(probe.key+L"\\InprocServer32").c_str(),nullptr,RRF_RT_REG_SZ,nullptr,registeredPath,&pathBytes)==ERROR_SUCCESS&&fs::equivalent(fs::path(registeredPath),path),"registered_com_path_is_exact_dll");
            checked("registered_com_object",systemComHr);
            std::cout<<"profile_probe registered_identity_category_enabled=PASS\n";
            // No FORSESSION / default-profile update / deferred activation flag.
            probe.activationAttempted=true;checked("activate_for_process",probe.profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,ZapLanguage,ZapClsid,ZapProfile,nullptr,TF_IPPMF_FORPROCESS));
            pumpFor(500);
            TF_INPUTPROCESSORPROFILE active{};checked("query_active",probe.profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&active));
            require(active.dwProfileType==TF_PROFILETYPE_INPUTPROCESSOR&&active.clsid==ZapClsid&&active.guidProfile==ZapProfile&&active.langid==ZapLanguage&&(active.dwFlags&TF_IPP_FLAG_ACTIVE)!=0,"active_profile_is_zapime");
            std::cout<<"PASS process-local TSF profile registration and activation; NOT application typing\n";
            if(browser){
                browserExercise(false);
                browserExercise(true);
            }
        }
        code=0;
    }catch(const std::exception &e){std::cerr<<"FAIL profile_probe "<<e.what()<<"\n";}
    if(!probe.cleanup())code=1;
    return code;
}
