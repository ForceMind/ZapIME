// SPDX-License-Identifier: GPL-3.0-only
// 参考固定 MSIME TSF 的 COM 生命周期、同步编辑锁和失败回滚边界；保留原引擎。
#define NOMINMAX
#include <windows.h>
#include <msctf.h>
#include <ctffunc.h>
#include <shlobj.h>
#include <initguid.h>
#include <inputscope.h>
#include <chrono>
#include <commctrl.h>
#include <richedit.h>
#pragma comment(lib,"comctl32.lib")
#include <wrl/client.h>
#include <atomic>
#include <filesystem>
#include <new>
#include <string>
#include <nlohmann/json.hpp>
#include "Identity.h"
#include "Session.h"
#include "AssistantRange.h"
#include "Settings.h"
#include "InputReceipt.h"
#include "ChineseMarks.h"
#include "CandidateAnchor.h"
using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;
namespace fs = std::filesystem;

static HMODULE module;
static std::atomic<long> objects{0}, locks{0};

static std::wstring modulePath() {
    wchar_t path[32768]{};
    DWORD n = GetModuleFileNameW(module,path,32768);
    return n && n < 32768 ? std::wstring(path,n) : L"";
}
static auto wide=zapipc::widen;

class Service;
class Edit final : public ITfEditSession {
    long refs=1;
    Service *owner;
    ComPtr<ITfContext> context;
    Json operation;
public:
    Edit(Service *,ITfContext *,Json);
    ~Edit();
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER; *out=nullptr;
        if(iid==IID_IUnknown || iid==IID_ITfEditSession){*out=static_cast<ITfEditSession *>(this);AddRef();return S_OK;}return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override{auto n=--refs;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE DoEditSession(TfEditCookie cookie) override;
};

class Service final : public ITfTextInputProcessorEx, public ITfKeyEventSink,
                      public ITfThreadMgrEventSink, public ITfCompositionSink, public ITfTextEditSink, public ITfMouseSink {
    long refs=1;
    ComPtr<ITfThreadMgr> manager;
    ComPtr<ITfKeystrokeMgr> keys;
    ComPtr<ITfSource> source;
    ComPtr<ITfContext> activeContext;
    ComPtr<ITfComposition> composition;
    ComPtr<ITfMouseTracker> mouseTracker;
    DWORD mouseCookie=TF_INVALID_COOKIE;
    HWND mouseFocus=nullptr;
    static constexpr UINT caretMessage=WM_APP+89;
    TfClientId client=TF_CLIENTID_NULL;
    DWORD sourceCookie=TF_INVALID_COOKIE;
    bool english=false, ending=false,chineseMarks=true,defaultMarks=true;
    int shiftSide=0,markCombo=0x100+VK_OEM_PERIOD,clipCombo=0x300+VK_OEM_1;
    void syncRouting(bool activation=false){
        if(!session||(!activation&&(composition||composing()||quick)))return;
        const auto keysNow=session->keyboard();
        if(!keysNow)return;
        auto mark=static_cast<int>(keysNow&0x7ff);
        auto clip=static_cast<int>((keysNow>>11)&0x7ff);
        if(!zapset::validChord(mark)||!zapset::validChord(clip)||mark==clip)return;
        shiftSide=static_cast<int>((keysNow>>22)&3);
        markCombo=mark;clipCombo=clip;
        if(activation)english=(keysNow&(1LL<<24))!=0;
        const bool marks=(keysNow&(1LL<<25))!=0;
        if(activation||marks!=defaultMarks)chineseMarks=marks;
        defaultMarks=marks;
    }
    static bool recording(){
        auto h=GetFocus();return h&&GetPropW(h,L"ZapIME.RecordShortcut");
    }
    // Some editors omit standalone modifier events from the TSF key sink.
    // Observe only this TIP's UI thread. Never consume a host message.
    inline static thread_local Service *shiftOwner=nullptr;
    HHOOK shiftObserver=nullptr;
    HWND signalWindow=nullptr,shiftFocus=nullptr,pendingFocus=nullptr;
    static constexpr UINT tapMessage=WM_APP+87;
    static bool shiftKey(WPARAM key){return LOWORD(key)==VK_SHIFT||LOWORD(key)==VK_LSHIFT||LOWORD(key)==VK_RSHIFT;}
    static bool shortcut(){
        return GetKeyState(VK_CONTROL)<0||GetKeyState(VK_MENU)<0||
               GetKeyState(VK_LWIN)<0||GetKeyState(VK_RWIN)<0;
    }
    static LRESULT CALLBACK observeShift(int code,WPARAM key,LPARAM flags){
        Service *s=shiftOwner;
        if(code==HC_ACTION&&s){
            if(shiftKey(key))s->syncRouting();
            const bool right=key==VK_RSHIFT||((flags>>16)&0xff)==0x36;
            const bool wrongSide=!s->quick&&s->shiftSide&&s->shiftSide!=(right?2:1);
            if(!shiftKey(key)||shortcut()||wrongSide||recording()){
                s->shiftFocus=nullptr;
                if(!(flags&(1LL<<31))&&s->hint)PostMessageW(s->signalWindow,WM_APP+88,0,0);
            }else if(flags&(1LL<<31)){
                HWND origin=s->shiftFocus;s->shiftFocus=nullptr;
                if(origin&&origin==GetFocus()&&PostMessageW(s->signalWindow,tapMessage,0,0))
                    s->pendingFocus=origin;
            }else if(!(flags&(1LL<<30))){
                s->shiftFocus=(GetKeyState(VK_LSHIFT)<0&&GetKeyState(VK_RSHIFT)<0)?nullptr:GetFocus();
            }
        }
        return CallNextHookEx(nullptr,code,key,flags);
    }
    void finishTap(){
        HWND focus=pendingFocus;pendingFocus=nullptr;
        if(!focus||focus!=GetFocus()||!manager||recording())return;
        if(quick){forwardQuick(VK_SHIFT,"");return;}
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> context;
        if(manager->GetFocus(&doc)==S_OK&&doc&&doc->GetTop(&context)==S_OK&&editable(context.Get()))
            toggle(context.Get());
    }
    HWND richEdit=nullptr;
    RECT richBounds{};
    zapui::CandidateAnchor candidateAnchor;
    // RichEdit 5 can terminate the composition before dispatching a TSF
    // mouse notification. Only intercept a plain press inside the active
    // ASCII preedit in the focused control on this apartment.
    bool richPress(HWND h,LPARAM location){
        if(h!=richEdit||h!=GetFocus()||!composition||!composing()||shortcut()||!signalWindow)return false;
        auto code=view.at("code").get<std::string>();
        if(code!=view.at("preedit")||code.size()>256)return false;
        auto caret=view.value("caret",code.size());
        CHARRANGE sel{};SendMessageW(h,EM_EXGETSEL,0,reinterpret_cast<LPARAM>(&sel));
        if(sel.cpMin!=sel.cpMax||caret>code.size()||sel.cpMin<static_cast<LONG>(caret))return false;
        LONG start=sel.cpMin-static_cast<LONG>(caret);
        POINTL pt{static_cast<short>(LOWORD(location)),static_cast<short>(HIWORD(location))};
        traceStage(8);
        if(pt.y<richBounds.top||pt.y>=richBounds.bottom)return false;
        auto at=SendMessageW(h,EM_CHARFROMPOS,0,reinterpret_cast<LPARAM>(&pt));
        if(at<start||at-start>static_cast<LRESULT>(code.size()))return false;
        POINTL left{},right{};
        SendMessageW(h,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&left),at);
        if(pt.x<left.x&&at>start){
            right=left;--at;
            SendMessageW(h,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&left),at);
        }else{
            if(at-start==static_cast<LRESULT>(code.size()))return false;
            SendMessageW(h,EM_POSFROMCHAR,reinterpret_cast<WPARAM>(&right),at+1);
        }
        if(left.y!=right.y||pt.y<left.y||pt.x<left.x||pt.x>=right.x)return false;
        auto edge=at-start+(pt.x-left.x>=(right.x-left.x+1)/2?1:0);
        traceStage(9);
        return h==richEdit&&PostMessageW(signalWindow,caretMessage,static_cast<WPARAM>(edge),static_cast<LPARAM>(epoch));
    }
    static LRESULT CALLBACK richProc(HWND h,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR){
        auto s=shiftOwner;
        if(msg==WM_NCDESTROY){
            RemoveWindowSubclass(h,richProc,id);
            if(s&&reinterpret_cast<UINT_PTR>(s)==id&&s->richEdit==h)s->richEdit=nullptr;
        }else if(msg==WM_LBUTTONDOWN&&w==MK_LBUTTON&&s&&reinterpret_cast<UINT_PTR>(s)==id){
            s->AddRef();
            bool handled=false;
            try{handled=s->richPress(h,l);}catch(...){}
            s->Release();
            if(handled)return 0;
        }
        return DefSubclassProc(h,msg,w,l);
    }
    void stopMouse(){
        if(richEdit)RemoveWindowSubclass(richEdit,richProc,reinterpret_cast<UINT_PTR>(this));
        richEdit=nullptr;richBounds={};
        mouseFocus=nullptr;
        auto tracker=std::move(mouseTracker);
        auto cookie=mouseCookie;mouseCookie=TF_INVALID_COOKIE;
        if(tracker)tracker->UnadviseMouseSink(cookie);
    }
    void trackMouse(ITfContext *context,ITfRange *range){
        HWND focus=GetFocus();wchar_t name[64]{};
        if(focus&&GetWindowThreadProcessId(focus,nullptr)==GetCurrentThreadId()&&
           GetClassNameW(focus,name,64)&&_wcsicmp(name,MSFTEDIT_CLASS)==0&&
           SetWindowSubclass(focus,richProc,reinterpret_cast<UINT_PTR>(this),0)){
            richEdit=mouseFocus=focus;
            return;
        }
        ComPtr<ITfMouseTracker> tracker;
        DWORD token=TF_INVALID_COOKIE;
        if(context->QueryInterface(IID_PPV_ARGS(&tracker))==S_OK&&
           tracker->AdviseMouseSink(range,this,&token)==S_OK){
            mouseCookie=token;mouseTracker=std::move(tracker);mouseFocus=GetFocus();
        }
    }
    // RichEdit normally ends the composition on a click. Handle only a
    // left click on this exact range, after the host releases its TSF lock.
    void moveMouseCaret(WPARAM edge,LPARAM stamp){
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
        if((!mouseTracker&&!richEdit)||!composition||!mouseFocus||mouseFocus!=GetFocus()||
           static_cast<LPARAM>(epoch)!=stamp||!manager||manager->GetFocus(&doc)!=S_OK||!doc||
           doc->GetTop(&ctx)!=S_OK||ctx.Get()!=activeContext.Get()||!editable(ctx.Get()))return;
        traceStage(10);
        editNow(ctx.Get(),{{"op","caret"},{"position",edge},{"epoch",epoch},
                           {"editor",reinterpret_cast<uintptr_t>(mouseFocus)}});
    }
    static LRESULT CALLBACK signalProc(HWND hwnd,UINT message,WPARAM w,LPARAM l){
        auto s=shiftOwner;
        if(s&&s->signalWindow==hwnd&&(message==zapassistant::capture||message==zapassistant::transfer||
                                      message==zapassistant::release)){
            s->AddRef();LRESULT result=0;
            try{result=s->assistantMessage(message,w,l);}catch(...){s->assistant.reset();}
            s->Release();return result;
        }
        if(s&&s->signalWindow==hwnd&&(message==zapipc::quickShortcut||message==manageMessage||message==changedMessage||message==pasteMessage||message==tapMessage||message==caretMessage||message==zapipc::picked||message==WM_APP+88)){
            s->AddRef();
            try{
                if(message==zapipc::quickShortcut)s->globalQuick(reinterpret_cast<HWND>(w),static_cast<int>(l));
                else if(message==manageMessage){if(w==s->epoch&&!s->composition)s->openManager(false);}
                else if(message==changedMessage){if(w==s->epoch)s->closeQuick();}
                else if(message==pasteMessage)s->finishPaste(w);
                else if(message==tapMessage)s->finishTap();
                else if(message==zapipc::picked)s->takePick();
                else if(message==caretMessage)s->moveMouseCaret(w,l);
                else s->dismissHint();
            }catch(...){s->closeQuick();s->hide();}
            s->Release();return 0;
        }
        return DefWindowProcW(hwnd,message,w,l);
    }
#include "AssistantEdit.inc"
    void globalQuick(HWND editor,int code){
        if(!manager||!editor||editor!=GetFocus()||GetAncestor(editor,GA_ROOT)!=GetForegroundWindow())return;
        syncRouting();
        shiftFocus=pendingFocus=nullptr;
        const bool recover=session&&code&&code==zapjournal::shortcut(session->keyboard());
        if((code!=clipCombo&&!recover)||recording())return;
        if(quick){closeQuick();return;}
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
        if(secureMode||composition||composing()||!safeWindow(editor)||manager->GetFocus(&doc)!=S_OK||!doc||
           doc->GetTop(&ctx)!=S_OK||!ctx||!editable(ctx.Get(),true)||!ensureSession())return;
        if(ctx.Get()!=observedContext.Get())watchEditor(ctx.Get());
        if(activeContext.Get()!=ctx.Get()){cancelContext();activeContext=ctx;}
        dismissHint();menu=false;
        editNow(ctx.Get(),{{"op","quickOpen"},{"recovery",recover}},TF_ES_READ);
    }
    void startShiftObserver(){
        if(shiftOwner)return;
        signalWindow=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,nullptr);
        if(!signalWindow||!SetWindowLongPtrW(signalWindow,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(signalProc)))return;
        shiftObserver=SetWindowsHookExW(WH_KEYBOARD,observeShift,nullptr,GetCurrentThreadId());
        if(shiftObserver){shiftOwner=this;SetPropW(signalWindow,zapipc::quickEndpoint,reinterpret_cast<HANDLE>(1));}
    }
    void stopShiftObserver(){
        if(shiftOwner==this)shiftOwner=nullptr;
        if(shiftObserver){UnhookWindowsHookEx(shiftObserver);shiftObserver=nullptr;}
        if(signalWindow){DestroyWindow(signalWindow);signalWindow=nullptr;}
        shiftFocus=pendingFocus=nullptr;
    }
    std::unique_ptr<zapipc::Session> session;
    uint64_t epoch=0;
    bool hint=false;
    Json view=Json::object();
    bool ensureSession(){
        if(!signalWindow)return false;
        // Only a fresh activation (or a dead worker) selects a new service.
        if(session&&session->alive())return true;
        const auto root=fs::path(modulePath()).parent_path();
        auto choices=zapipc::releases(root);
        auto failure=zapipc::recovery(root);
        // A different application may still be able to start the trusted backup.
        // Never retry the quarantined primary automatically.
        for(const auto &hash:choices){
            if(hash==failure.substr(0,64))continue;
            try{
                auto fresh=std::make_unique<zapipc::Session>();
                if(!fresh->start(root,hash,signalWindow))continue;
                auto initial=fresh->call({{"action","engine"},{"operation",{{"op","view"}}}});
                if(!initial.contains("generation"))continue;
                if(hash!=choices.front())zapipc::recordRecovery(root,choices,hash);
                session=std::move(fresh);view=std::move(initial);
                ++epoch;hint=false;return true;
            }catch(...){}
        }
        zapipc::recordRecovery(root,choices,"-");
        return false;
    }
    Json call(const Json &input){
        try{
            if(session)return session->call(input);
        }catch(...){session.reset();++epoch;hint=false;throw;}
        throw std::runtime_error("inactive session");
    }
    Json engine(const Json &op){return call({{"action","engine"},{"operation",op},{"personal",personalComposition}});}
    void hide()noexcept{
        candidateAnchor.clear();
        hint=false;
        try{if(session)call({{"action","hide"}});}catch(...){}
    }
    void dismissHint(){
        if(hint){hint=false;call({{"action","dismiss"}});}
    }
    size_t candidate(size_t local){
        return call({{"action","index"},{"local",local}}).get<size_t>();
    }
    bool secureMode=false,quick=false,menu=false,personalComposition=false;
    bool recovery=false;
    zapjournal::Receipt receipt;
    uint64_t journalField=1;
    HWND journalOwner=nullptr;
    ComPtr<ITfRange> origin;
    ComPtr<ITfSource> observedEditor;
    ComPtr<ITfContext> observedContext;
    bool ownEdit=false;
    static constexpr UINT pasteMessage=WM_APP+92;
    HWND pasteEditor=nullptr;
    uint64_t pasteTicket=0;
    DWORD editorCookie=TF_INVALID_COOKIE;
    HWND quickEditor=nullptr;
    RECT quickAnchor{};
    std::string pendingTerm;
    static constexpr UINT manageMessage=WM_APP+90;
    static constexpr UINT changedMessage=WM_APP+91;
    bool clipChord(WPARAM k)const{return zapset::chord(k)==clipCombo;}
    static bool safeWindow(HWND h){
        if(!h||GetAncestor(h,GA_ROOT)!=GetForegroundWindow()||GetPropW(h,L"ZapIME.PrivateEdit"))return false;
        wchar_t name[96]{};
        if(!GetClassNameW(h,name,96))return false;
        if(!_wcsicmp(name,L"Edit")||!_wcsnicmp(name,L"RichEdit",8)){
            if(GetWindowLongPtrW(h,GWL_STYLE)&(ES_PASSWORD|ES_READONLY))return false;
        }
        return true;
    }
    bool canUseLibrary(TfEditCookie cookie,ITfContext *context,ITfRange *range,bool strict=false)const{
        if(secureMode||!safeWindow(GetFocus())||!range||
           GetPropW(GetAncestor(GetFocus(),GA_ROOT),L"ZapIME.Manager.Owner.v1"))return false;
        TF_STATUS status{};
        if(context->GetStatus(&status)!=S_OK||(status.dwDynamicFlags&TF_SD_READONLY))return false;
        ComPtr<ITfReadOnlyProperty> property;
        if(context->GetAppProperty(GUID_PROP_INPUTSCOPE,&property)!=S_OK||!property)return false;
        VARIANT value;VariantInit(&value);
        auto hr=property->GetValue(cookie,range,&value);
        struct Guard{VARIANT *v;~Guard(){VariantClear(v);}} guard{&value};
        if(SUCCEEDED(hr)&&value.vt==VT_EMPTY){
            if(!strict)return true;
            wchar_t type[96]{};
            return GetClassNameW(GetFocus(),type,96)>0&&
                (!_wcsicmp(type,L"Edit")||!_wcsnicmp(type,L"RichEdit",8))&&
                !SendMessageW(GetFocus(),EM_GETPASSWORDCHAR,0,0);
        }
        // Stock RichEdit 5 returns E_FAIL + VT_EMPTY for an unset scope.
        // Explicit scopes (including IS_PRIVATE) are VT_UNKNOWN objects.
        // Do not infer this legacy default for arbitrary TSF providers.
        if(hr==E_FAIL&&value.vt==VT_EMPTY){
            wchar_t name[64]{};
            return GetClassNameW(GetFocus(),name,64)>0&&!_wcsicmp(name,MSFTEDIT_CLASS)&&
                   (!strict||!SendMessageW(GetFocus(),EM_GETPASSWORDCHAR,0,0));
        }
        if(hr!=S_OK||value.vt!=VT_UNKNOWN||!value.punkVal)return false;
        ComPtr<ITfInputScope> scope;
        if(value.punkVal->QueryInterface(IID_PPV_ARGS(&scope))!=S_OK)return false;
        InputScope *items=nullptr;UINT count=0;
        hr=scope->GetInputScopes(&items,&count);
        std::unique_ptr<InputScope,decltype(&CoTaskMemFree)> list(items,&CoTaskMemFree);
        if(hr!=S_OK||!items||!count||count>128)return false;
        for(UINT i=0;i<count;++i){
            if(strict){
                // A future or opaque input scope must not opt the field into history.
                switch(items[i]){
                case IS_DEFAULT:case IS_TEXT:case IS_CHAT:case IS_CHAT_WITHOUT_EMOJI:
                case IS_CHINESE_HALFWIDTH:case IS_CHINESE_FULLWIDTH:case IS_NATIVE_SCRIPT:break;
                default:return false;
                }
            }
            switch(items[i]){
            case IS_PASSWORD:case IS_PRIVATE:case IS_NUMERIC_PASSWORD:case IS_NUMERIC_PIN:
            case IS_ALPHANUMERIC_PIN:case IS_ALPHANUMERIC_PIN_SET:return false;
            default:break;
            }
        }
        return true;
    }
    void detachQuick()noexcept{
        quick=false;recovery=false;quickEditor=nullptr;origin.Reset();
    }
    void unwatchEditor()noexcept{
        pasteEditor=nullptr;
        observedContext.Reset();
        auto sourcePtr=std::move(observedEditor);
        auto cookie=editorCookie;editorCookie=TF_INVALID_COOKIE;
        if(sourcePtr&&cookie!=TF_INVALID_COOKIE)sourcePtr->UnadviseSink(cookie);
    }
    bool watchEditor(ITfContext *context){
        if(context&&context==observedContext.Get())return true;
        unwatchEditor();
        if(!context||!manager||secureMode||!session)return false;
        ComPtr<ITfSource> src;
        DWORD cookie=TF_INVALID_COOKIE;
        if(context->QueryInterface(IID_PPV_ARGS(&src))!=S_OK||
           src->AdviseSink(IID_ITfTextEditSink,static_cast<ITfTextEditSink*>(this),&cookie)!=S_OK)return false;
        observedContext=context;observedEditor=std::move(src);editorCookie=cookie;
        return true;
    }
    void watchFocus(){
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
        if(manager&&manager->GetFocus(&doc)==S_OK&&doc&&doc->GetTop(&ctx)==S_OK)
            watchEditor(ctx.Get());
        else unwatchEditor();
    }
    bool canPredict(HWND editor)const{
        return !secureMode&&!quick&&!english&&!composition&&!composing()&&session&&
               (session->keyboard()&zapset::allowPrediction)&&editor&&editor==GetFocus()&&
               safeWindow(editor)&&!recording();
    }
    void queuePaste(HWND editor){
        if(signalWindow&&canPredict(editor)&&PostMessageW(signalWindow,pasteMessage,++pasteTicket,0))
            pasteEditor=editor;
    }
    void finishPaste(uint64_t ticket)noexcept{
        if(ticket!=pasteTicket||!pasteEditor)return;
        HWND editor=pasteEditor;pasteEditor=nullptr;
        try{
            ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
            if(!manager||!canPredict(editor)||manager->GetFocus(&doc)!=S_OK||!doc||
               doc->GetTop(&ctx)!=S_OK||!ctx||ctx.Get()!=observedContext.Get()||
               (activeContext&&activeContext.Get()!=ctx.Get())||!editable(ctx.Get(),true))return;
            activeContext=ctx;
            editNow(ctx.Get(),{{"op","predict"},{"editor",reinterpret_cast<uintptr_t>(editor)},
                               {"epoch",epoch}},TF_ES_READ);
        }catch(...){} // A missed forecast must not cancel an edit.
    }
    void closeQuick()noexcept{
        if(!quick&&!origin)return;
        detachQuick();++epoch;hide();
    }
    bool forwardQuick(WPARAM key,const std::string &ascii){
        if(!quick)return false;
        if(quickEditor!=GetFocus()||!safeWindow(quickEditor)){closeQuick();return false;}
        try{call({{"action","quickKey"},{"epoch",epoch},{"key",key},{"text",ascii}});}
        catch(...){closeQuick();}
        return true;
    }
    HRESULT quickEdit(TfEditCookie cookie,ITfContext *context,const Json &op){
        if(activeContext.Get()!=context||composition||composing()||!session)return E_ABORT;
        TF_SELECTION selected{};ULONG fetched=0;
        if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&fetched)!=S_OK||fetched!=1)return E_ABORT;
        ComPtr<ITfRange> range;range.Attach(selected.range);
        BOOL empty=FALSE;
        const bool restoring=op.at("op")=="quickOpen"?op.value("recovery",false):recovery;
        if(!range||range->IsEmpty(cookie,&empty)!=S_OK||!empty||!canUseLibrary(cookie,context,range.Get(),restoring))
            return E_ABORT;
        if(restoring&&(!(session->keyboard()&zapjournal::historyBit)||
           (op.contains("journalRev")&&op.at("journalRev")!=zapjournal::revision(session->keyboard()))))return E_ABORT;
        if(op.at("op")=="quickOpen"){
            traceStage(11);
            ComPtr<ITfContextView> cv;BOOL clipped=FALSE;RECT r{};
            HWND editor=GetFocus();
            if(context->GetActiveView(&cv)!=S_OK||!cv||
               cv->GetTextExt(cookie,range.Get(),&r,&clipped)!=S_OK||clipped||r.bottom<=r.top){
                GUITHREADINFO gui{sizeof(gui)};
                if(!GetGUIThreadInfo(0,&gui)||gui.hwndCaret!=editor||gui.rcCaret.bottom<=gui.rcCaret.top)return E_ABORT;
                r=gui.rcCaret;MapWindowPoints(editor,HWND_DESKTOP,reinterpret_cast<POINT*>(&r),2);
            }
            POINT a{r.left,r.top},b{r.right,r.bottom};
            LogicalToPhysicalPointForPerMonitorDPI(editor,&a);LogicalToPhysicalPointForPerMonitorDPI(editor,&b);
            detachQuick();
            traceStage(12);
            if(range->Clone(&origin)!=S_OK||!watchEditor(context)){
                detachQuick();return E_ABORT;
            }
            traceStage(13);
            quickAnchor={a.x,a.y,b.x,b.y};quickEditor=editor;quick=true;recovery=restoring;++epoch;
            try{call({{"action","quick"},{"editor",reinterpret_cast<uintptr_t>(editor)},{"epoch",epoch},
                      {"rect",{a.x,a.y,b.x,b.y}},{"recovery",restoring}});}
            catch(...){closeQuick();return E_FAIL;}
            return S_OK;
        }
        LONG start=0,end=0;
        if(!quick||!origin||op.at("epoch")!=epoch||quickEditor!=GetFocus()||
           range->CompareStart(cookie,origin.Get(),TF_ANCHOR_START,&start)!=S_OK||start||
           range->CompareEnd(cookie,origin.Get(),TF_ANCHOR_END,&end)!=S_OK||end)return E_ABORT;
        if(op.at("op")=="manageClip"||op.at("op")=="manageHistory")return S_OK;
        if(restoring!=op.value("recovery",false))return E_ABORT;
        auto expiry=op.at("expires").get<int64_t>();
        auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto text=wide(op.at("text").get<std::string>());
        if(text.empty()||text.size()>8192||(expiry&&expiry<=now)||op.at("id").get<std::string>().empty()||
           !op.at("rev").get<uint64_t>())return E_ABORT;
        // Consume before SetText. A reentrant focus change or a failed
        // selection update must never lead to a second paste.
        HWND original=quickEditor;
        detachQuick();++epoch;
        if(original!=GetFocus()||context!=activeContext.Get()||!safeWindow(original))return E_ABORT;
        if(range->SetText(cookie,0,text.data(),static_cast<LONG>(text.size()))!=S_OK)return E_FAIL;
        if(range->Collapse(cookie,TF_ANCHOR_END)!=S_OK)return E_FAIL;
        TF_SELECTION caret{range.Get(),{TF_AE_NONE,FALSE}};
        auto hr=context->SetSelection(cookie,1,&caret);
        if(!restoring&&hr==S_OK&&context==activeContext.Get())queuePaste(original);
        return hr;
    }
    void openManager(bool clipboard){
        auto term=std::move(pendingTerm);pendingTerm.clear();
        if(!session||!safeWindow(GetFocus())||!activeContext||(!clipboard&&term.empty()))return;
        session->manage(clipboard,clipboard?std::string():term,fs::path(modulePath()).u8string());
    }
    void takePick(){
        if(!session)return;
        auto item=call({{"action","take"}});
        if(item.is_null()||item.at("epoch")!=epoch||item.at("editor")!=reinterpret_cast<uintptr_t>(GetFocus()))return;
        const auto kind=item.at("kind").get<std::string>();
        if(kind=="close"){
            if(quick)closeQuick();else menu=false;
            return;
        }
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
        if(!manager||manager->GetFocus(&doc)!=S_OK||!doc||doc->GetTop(&ctx)!=S_OK||
           !ctx||ctx.Get()!=activeContext.Get()||!editable(ctx.Get())){closeQuick();return;}
        if(quick){
            if(kind!="paste"&&kind!="manageClip"&&kind!="manageHistory")return;
            item["op"]=kind;
            HWND editor=quickEditor;
            auto hr=editNow(ctx.Get(),item,kind=="paste"?TF_ES_READWRITE:TF_ES_READ);
            closeQuick();
            if(kind=="manageHistory"&&hr==S_OK&&session)session->manage(false,"",fs::path(modulePath()).u8string(),true);
            else if(kind=="manageClip"&&hr==S_OK)openManager(true);
            else if(kind=="paste"&&FAILED(hr)&&hr!=E_ABORT&&editor==GetFocus()&&session)
                call({{"action","notice"},{"editor",reinterpret_cast<uintptr_t>(editor)},{"epoch",epoch},
                      {"rect",{quickAnchor.left,quickAnchor.top,quickAnchor.right,quickAnchor.bottom}}});
            return;
        }
        if(!composition||!composing()||item.at("generation")!=view.at("generation"))return;
        auto index=item.at("index").get<size_t>();
        if(index>=view.at("candidates").size())return;
        menu=kind=="open";
        if(menu)return;
        if(kind!="select"){
            if(!personalComposition||!safeWindow(GetFocus()))return;
            item["op"]="menu";
            editNow(ctx.Get(),item,TF_ES_READ);
            return;
        }
        auto op=selection(index);op["epoch"]=epoch;op["editor"]=item.at("editor");
        editNow(ctx.Get(),op);
    }
    bool composing() const {return view.contains("code") && !view["code"].get<std::string>().empty();}
    std::string typed(WPARAM key) const {
        // The keypad decimal is a literal dot, independent of the layout's separator.
        // Num Lock off delivers VK_DELETE and still uses normal editing.
        if(key==VK_DECIMAL)return ".";
        BYTE state[256]{};wchar_t chars[4]{};
        if(!GetKeyboardState(state))return {};
        // 标志 4 保持死键状态不变，避免测试按键时改变系统键盘状态。
        int n=ToUnicodeEx(static_cast<UINT>(key),MapVirtualKeyW(static_cast<UINT>(key),MAPVK_VK_TO_VSC),state,chars,4,4,GetKeyboardLayout(0));
        return n==1&&chars[0]>=32&&chars[0]<127?std::string(1,static_cast<char>(chars[0])):std::string();
    }
    void reset() {
        closeQuick();menu=false;personalComposition=false;pendingTerm.clear();stopMouse();++epoch;view.clear();
        try{if(session)view=engine({{"op","reset"}});}catch(...){}
        hide();
    }
    void cancelContext() {
        receipt={};++journalField;journalOwner=nullptr;
        pasteEditor=nullptr;pendingTerm.clear();closeQuick();
        shiftFocus=pendingFocus=nullptr;
        if(activeContext && composition && client!=TF_CLIENTID_NULL){
            auto edit=new(std::nothrow) Edit(this,activeContext.Get(),{{"op","reset"}});
            if(edit){HRESULT result=E_FAIL;activeContext->RequestEditSession(client,edit,TF_ES_SYNC|TF_ES_READWRITE,&result);edit->Release();}
        }
        reset();composition.Reset();activeContext.Reset();
    }
    bool editable(ITfContext *context,bool allowCtrlPeriod=false) {
        if(!manager || !context || (shortcut()&&!allowCtrlPeriod))return false;
        ComPtr<ITfCompartmentMgr> compartments;
        if(FAILED(context->QueryInterface(IID_PPV_ARGS(&compartments))))return false;
        for(const GUID *id : {&GUID_COMPARTMENT_KEYBOARD_DISABLED,&GUID_COMPARTMENT_EMPTYCONTEXT}){
            ComPtr<ITfCompartment> compartment;
            VARIANT value;VariantInit(&value);
            if(SUCCEEDED(compartments->GetCompartment(*id,&compartment)) && SUCCEEDED(compartment->GetValue(&value))){
                bool disabled=value.vt==VT_I4 && value.lVal!=0;
                VariantClear(&value);if(disabled)return false;
            }
        }
        return true;
    }
    bool rawLetter(WPARAM key) const {
        return key>='A'&&key<='Z'&&(GetKeyState(VK_SHIFT)<0||(GetKeyState(VK_CAPITAL)&1));
    }
    bool punctuationShortcut(WPARAM key)const{return zapset::chord(key)==markCombo;}
    static bool editKey(WPARAM key){
        return key==VK_LEFT||key==VK_RIGHT||key==VK_HOME||key==VK_END||key==VK_DELETE;
    }
    static int pageStep(WPARAM key,const std::string &text){
        if(key==VK_NEXT||key==VK_ADD||text=="+"||text=="=")return 1;
        if(key==VK_PRIOR||key==VK_SUBTRACT||text=="-")return -1;
        return 0;
    }
    bool hasCandidates()const{
        return composing()&&view.contains("candidates")&&!view.at("candidates").empty();
    }
    bool allowed(ITfContext *context,WPARAM key) {
        if(!context||recording())return false;
        if(quick)return !shiftKey(key)&&!shortcut()&&key!=VK_MENU&&key!=VK_CONTROL&&key!=VK_LWIN&&key!=VK_RWIN;
        if(clipChord(key))return !secureMode&&!composing()&&!composition&&safeWindow(GetFocus())&&editable(context,true);
        const bool toggleMark=punctuationShortcut(key);
        if(!editable(context,toggleMark)||shiftKey(key))return false;
        const bool shift=GetKeyState(VK_SHIFT)<0;
        if(key==VK_SPACE&&shift)return true;
        if(english)return false;
        if(toggleMark||key==VK_DECIMAL)return true;
        const bool active=activeContext.Get()==context&&composing();
        if(rawLetter(key))return active;
        const auto text=typed(key);
        if(active&&hasCandidates()&&pageStep(key,text)&&(!shift||text=="+"))return true;
        if(!text.empty()&&zapmarks::hasChineseForm(text[0])&&(active||chineseMarks))return true;
        if(shift)return active&&text=="@";
        if(key>='A'&&key<='Z')return true;
        if(!active)return false;
        if(key==VK_UP||key==VK_DOWN||key==VK_NEXT||key==VK_PRIOR)return hasCandidates();
        return editKey(key)||key==VK_SPACE||key==VK_RETURN||key==VK_BACK||key==VK_ESCAPE||!text.empty();
    }
    // Only consult the immediate prefix inside the TSF edit lock. It never
    // enters the service request, a cache, or a diagnostic.
    static std::wstring beforeRange(TfEditCookie cookie,ITfRange *range){
        ComPtr<ITfRange> left;
        LONG moved=0;ULONG got=0;WCHAR buffer[128]{};
        if(FAILED(range->Clone(&left))||FAILED(left->Collapse(cookie,TF_ANCHOR_START))||
           FAILED(left->ShiftStart(cookie,-128,&moved,nullptr))||!moved||
           FAILED(left->GetText(cookie,0,buffer,128,&got)))return {};
        return {buffer,got};
    }
    // A click in the still-owned composition changes the host selection.
    // Count only the verified ASCII pinyin prefix, never surrounding text.
    int editorCaret(TfEditCookie cookie,ITfContext *context,ITfRange *range)const{
        auto code=view.value("code",std::string());
        if(code.empty()||code.size()>256||code!=view.value("preedit",""))return -1;
        TF_SELECTION s{};ULONG n=0;
        if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&s,&n)!=S_OK||n!=1)return -1;
        ComPtr<ITfRange> selected;selected.Attach(s.range);
        BOOL empty=FALSE;LONG start=0,end=0;
        if(!selected||FAILED(selected->IsEmpty(cookie,&empty))||!empty||
           FAILED(selected->CompareStart(cookie,range,TF_ANCHOR_START,&start))||start<0||
           FAILED(selected->CompareStart(cookie,range,TF_ANCHOR_END,&end))||end>0)return -1;
        ComPtr<ITfRange> left;WCHAR buffer[256]{};
        if(FAILED(range->Clone(&left))||FAILED(left->ShiftEndToRange(cookie,selected.Get(),TF_ANCHOR_START))||
           FAILED(left->GetText(cookie,0,buffer,256,&n))||n>code.size()||
           wide(code.substr(0,n))!=std::wstring(buffer,n))return -1;
        return static_cast<int>(n);
    }
    Json highlighted(){
        if(hasCandidates()){
            auto id=call({{"action","highlight"}}).get<size_t>();
            if(id<view.at("candidates").size())return selection(id);
        }
        return {{"op","command"},{"name","CommitRaw"}};
    }
    HRESULT editNow(ITfContext *context,Json op,DWORD access=TF_ES_READWRITE){
        pasteEditor=nullptr;
        struct Restore{bool &flag,old;~Restore(){flag=old;}} guard{ownEdit,ownEdit};
        ownEdit=true;
        auto edit=new(std::nothrow) Edit(this,context,std::move(op));if(!edit)return E_OUTOFMEMORY;
        HRESULT result=E_FAIL;
        HRESULT hr=context->RequestEditSession(client,edit,TF_ES_SYNC|access,&result);
        edit->Release();
        return FAILED(hr)?hr:result;
    }
    bool toggle(ITfContext *context){
        if(activeContext.Get()==context&&composing()&&
           editNow(context,{{"op","command"},{"name","CommitRaw"}})!=S_OK)return false;
        english=!english;
        editNow(context,{{"op","mode"}},TF_ES_READ);
        return true;
    }
    Json selection(size_t index) const {
        return {{"op","select"},{"index",index},{"generation",view.at("generation")}};
    }
    void traceStage(uintptr_t stage){
        if(signalWindow)SetPropW(signalWindow,L"ZapIME.Stage",reinterpret_cast<HANDLE>(stage));
    }
    // Called only for eligible rankings and verified commits under the same edit lock.
    void addContext(TfEditCookie cookie,ITfContext *context,ITfRange *range,HWND focus,Json &frame){
        ComPtr<ITfRange> left;
        LONG moved=0;ULONG count=0;WCHAR prefix[32]{};
        if(range->Clone(&left)==S_OK&&left->Collapse(cookie,TF_ANCHOR_START)==S_OK&&
           SUCCEEDED(left->ShiftStart(cookie,-32,&moved,nullptr))&&moved<=0&&moved>=-32&&
           SUCCEEDED(left->GetText(cookie,0,prefix,32,&count))&&count<=32){
            // Keep only this sentence's contiguous Han suffix. Do not send
            // numbers, URLs, control characters or text across a line break.
            auto start=count;
            while(start&&prefix[start-1]>=0x3400&&prefix[start-1]<=0x9fff)--start;
            char utf8[96]{};
            auto n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,prefix+start,
                      static_cast<int>(count-start),utf8,sizeof(utf8),nullptr,nullptr);
            if(focus==GetFocus()&&frame.at("epoch")==epoch&&context==activeContext.Get())
                frame["context"]=std::string(utf8,n);
        }
    }
    void showCandidates(TfEditCookie cookie,ITfContext *context,ITfRange *range,bool mode=false) {
        traceStage(3);
        if(!mode&&(!composing()||view.at("candidates").empty())){hide();return;}
        traceStage(4);
        ComPtr<ITfContextView> contextView;RECT rect{},bounds{};BOOL clipped=FALSE;
        const HWND focus=GetFocus();
        const auto stamp=epoch;
        if(!focus||context->GetActiveView(&contextView)!=S_OK||!contextView){hide();return;}
        const auto result=contextView->GetTextExt(cookie,range,&rect,&clipped);
        if(mode||focus==richEdit||!GetWindowRect(focus,&bounds)){
            candidateAnchor.clear();
            if(result!=S_OK||clipped||rect.bottom<=rect.top){hide();return;}
        }else if(!candidateAnchor.locate(focus,bounds,stamp,GetTickCount64(),result,clipped,rect,
            [&](RECT &point,BOOL &cut)->HRESULT{
                ComPtr<ITfRange> start;
                if(range->Clone(&start)!=S_OK||!start||start->Collapse(cookie,TF_ANCHOR_START)!=S_OK)
                    return E_FAIL;
                return contextView->GetTextExt(cookie,start.Get(),&point,&cut);
            })){hide();return;}
        if(stamp!=epoch||focus!=GetFocus()||(!mode&&(!composition||activeContext.Get()!=context))){
            hide();return;
        }
        POINT a{rect.left,rect.top},b{rect.right,rect.bottom};
        if(focus==richEdit&&!mode){
            richBounds=rect;
            MapWindowPoints(HWND_DESKTOP,focus,reinterpret_cast<POINT*>(&richBounds),2);
        }
        LogicalToPhysicalPointForPerMonitorDPI(focus,&a);LogicalToPhysicalPointForPerMonitorDPI(focus,&b);
        traceStage(5);
        hint=mode;
        Json frame={{"action","show"},{"editor",reinterpret_cast<uintptr_t>(focus)},{"epoch",epoch},
              {"rect",{a.x,a.y,b.x,b.y}},{"generation",view.at("generation")},
              {"mode",mode?(english?"英":"中"):""}};
        if(!mode&&personalComposition&&composition&&view.value("rank",false)&&
           context==activeContext.Get()&&focus==GetFocus()&&canUseLibrary(cookie,context,range))
            addContext(cookie,context,range,focus,frame);
        call(frame);
        traceStage(richEdit?7:6);
    }
public:
    Service(){++objects;}
    ~Service(){Deactivate();--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER;*out=nullptr;
        if(iid==IID_IUnknown || iid==IID_ITfTextInputProcessor || iid==IID_ITfTextInputProcessorEx)*out=static_cast<ITfTextInputProcessorEx *>(this);
        else if(iid==IID_ITfKeyEventSink)*out=static_cast<ITfKeyEventSink *>(this);
        else if(iid==IID_ITfThreadMgrEventSink)*out=static_cast<ITfThreadMgrEventSink *>(this);
        else if(iid==IID_ITfTextEditSink)*out=static_cast<ITfTextEditSink *>(this);
        else if(iid==IID_ITfMouseSink)*out=static_cast<ITfMouseSink *>(this);
        else if(iid==IID_ITfCompositionSink)*out=static_cast<ITfCompositionSink *>(this);
        else return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override{auto n=--refs;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE Activate(ITfThreadMgr *m,TfClientId id) override{return ActivateEx(m,id,0);}
    HRESULT STDMETHODCALLTYPE ActivateEx(ITfThreadMgr *m,TfClientId id,DWORD flags) override {
        secureMode=(flags&TF_TMAE_SECUREMODE)!=0;
        if(!m)return E_INVALIDARG;if(manager)return E_UNEXPECTED;
        try {
            zapipc::activationStage(2);
            manager=m;client=id;
            HRESULT hr=m->QueryInterface(IID_PPV_ARGS(&keys));
            if(SUCCEEDED(hr))hr=keys->AdviseKeyEventSink(client,this,TRUE);
            if(SUCCEEDED(hr))hr=m->QueryInterface(IID_PPV_ARGS(&source));
            if(SUCCEEDED(hr))hr=source->AdviseSink(IID_ITfThreadMgrEventSink,static_cast<ITfThreadMgrEventSink *>(this),&sourceCookie);
            if(FAILED(hr)){Deactivate();return hr;}
            zapipc::activationStage(3);
            startShiftObserver();
            if(shiftOwner!=this||!ensureSession()){Deactivate();return E_FAIL;}
            syncRouting(true);
            watchFocus();
            zapipc::activationStage(14);
            traceStage(14); // Active sink, live engine and initial input preferences.
            return S_OK;
        }catch(...){Deactivate();return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE Deactivate() override {
        assistant.reset();
        candidateAnchor.clear();
        detachQuick();unwatchEditor();pendingTerm.clear();personalComposition=false;menu=false;
        stopMouse();stopShiftObserver();english=false;
        if(source && sourceCookie!=TF_INVALID_COOKIE)source->UnadviseSink(sourceCookie);
        sourceCookie=TF_INVALID_COOKIE;source.Reset();
        if(keys && client!=TF_CLIENTID_NULL)keys->UnadviseKeyEventSink(client);
        keys.Reset();manager.Reset();activeContext.Reset();composition.Reset();client=TF_CLIENTID_NULL;
        session.reset();++epoch;hint=false;view.clear();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSetFocus(BOOL foreground) override {
        try{if(foreground)watchFocus();else{unwatchEditor();cancelContext();}return S_OK;}catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnTestKeyDown(ITfContext *context,WPARAM key,LPARAM,BOOL *eaten) override {
        if(!eaten)return E_POINTER;*eaten=FALSE;
        try{
            syncRouting();
            if(!shiftKey(key))shiftFocus=nullptr;
            if(pendingFocus)finishTap();
            if(!shiftKey(key))dismissHint();
            *eaten=allowed(context,key);return S_OK;
        }catch(...){shiftFocus=nullptr;return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnKeyDown(ITfContext *context,WPARAM key,LPARAM flags,BOOL *eaten) override {
        if(!eaten)return E_POINTER;*eaten=FALSE;
        try {
            if(!shiftKey(key)){shiftFocus=nullptr;dismissHint();}
            if(!allowed(context,key))return S_OK;
            if(quick){
                *eaten=TRUE;
                if(activeContext.Get()!=context||!editable(context)){closeQuick();return S_OK;}
                if(key==VK_RETURN&&(flags&(1LL<<30)))return S_OK;
                forwardQuick(key,typed(key));return S_OK;
            }
            if(menu&&key==VK_ESCAPE){
                menu=false;call({{"action","closeMenu"}});*eaten=TRUE;return S_OK;
            }
            menu=false;
            traceStage(1);
            if(!composition&&!composing()&&!ensureSession())return S_OK;
            if(context!=observedContext.Get())watchEditor(context);
            traceStage(2);
            if(clipChord(key)){
                if(activeContext.Get()!=context){cancelContext();activeContext=context;}
                *eaten=(flags&(1LL<<30))||editNow(context,{{"op","quickOpen"}},TF_ES_READ)==S_OK;
                return S_OK;
            }
            if(composition&&(!session||!session->alive())){
                editNow(context,{{"op","disconnect"}});return S_OK;
            }
            if(key==VK_SPACE&&GetKeyState(VK_SHIFT)<0){
                *eaten=(flags&(1LL<<30))||toggle(context);return S_OK;
            }
            if(punctuationShortcut(key)){
                if(!(flags&(1LL<<30)))chineseMarks=!chineseMarks;
                *eaten=TRUE;return S_OK;
            }
            if(activeContext.Get()!=context){cancelContext();activeContext=context;}
            const auto text=typed(key);
            if(hasCandidates()){
                if(auto step=pageStep(key,text)){
                    call({{"action","turn"},{"forward",step>0}});*eaten=TRUE;return S_OK;
                }
                if(key==VK_UP||key==VK_DOWN){
                    call({{"action","navigate"},{"down",key==VK_DOWN}});*eaten=TRUE;return S_OK;
                }
            }
            Json op;
            if(rawLetter(key)){
                if(text.empty())return S_OK;
                op={{"op","command"},{"name","CommitRaw"},{"suffix",text}};
            }else if(key==VK_ESCAPE)op={{"op","reset"}};
            else if(key==VK_BACK)op={{"op","command"},{"name","Backspace"}};
            else if(editKey(key)){
                auto command=key==VK_LEFT?"MoveLeft":key==VK_RIGHT?"MoveRight":
                             key==VK_HOME?"MoveHome":key==VK_END?"MoveEnd":"DeleteForward";
                op={{"op","command"},{"name",command}};
            }
            else if(key==VK_RETURN)op={{"op","command"},{"name","CommitRaw"}};
            else if(key==VK_SPACE)op=highlighted();
            else if(key>='0'&&key<='9'&&GetKeyState(VK_SHIFT)>=0){
                auto index=key=='0'?SIZE_MAX:candidate(key-'1');
                if(index<view.at("candidates").size())op=selection(index);
                else op={{"op","command"},{"name","CommitRaw"},{"suffix",std::string(1,static_cast<char>(key))}};
            }else{
                if(text.empty())return S_OK;
                const auto code=view.value("code",std::string());
                if(text=="@"||(text=="."&&code=="www")||(text==":"&&(code=="http"||code=="https"))){
                    op={{"op","command"},{"name","CommitRaw"},{"suffix",text}};
                }else if(zapmarks::hasChineseForm(text[0])&&!(text=="'"&&composing())){
                    op=composing()?highlighted():Json{{"op","mark"}};
                    op["mark"]=text;
                    if(key==VK_DECIMAL)op["keypadDecimal"]=true;
                }else op={{"op","key"},{"text",text}};
            }
            *eaten=editNow(context,std::move(op))==S_OK;
            return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnTestKeyUp(ITfContext *context,WPARAM key,LPARAM flags,BOOL *eaten) override {
        return OnKeyUp(context,key,flags,eaten);
    }
    HRESULT STDMETHODCALLTYPE OnKeyUp(ITfContext *,WPARAM,LPARAM,BOOL *eaten) override {
        if(!eaten)return E_POINTER;*eaten=FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPreservedKey(ITfContext *,REFGUID,BOOL *eaten) override {if(!eaten)return E_POINTER;*eaten=FALSE;return S_OK;}
    HRESULT STDMETHODCALLTYPE OnInitDocumentMgr(ITfDocumentMgr *) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE OnUninitDocumentMgr(ITfDocumentMgr *) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE OnSetFocus(ITfDocumentMgr *doc,ITfDocumentMgr *) override {
        try{
            unwatchEditor();cancelContext();
            ComPtr<ITfContext> ctx;
            if(doc&&doc->GetTop(&ctx)==S_OK)watchEditor(ctx.Get());
            return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnPushContext(ITfContext *) override {try{watchFocus();return S_OK;}catch(...){return E_FAIL;}}
    HRESULT STDMETHODCALLTYPE OnPopContext(ITfContext *context) override {
        try{
            shiftFocus=pendingFocus=nullptr;
            if(observedContext.Get()==context)unwatchEditor();
            if(activeContext.Get()==context)cancelContext();
            return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnMouseEvent(ULONG edge,ULONG,DWORD buttons,BOOL *eaten) override {
        if(!eaten)return E_POINTER;
        *eaten=FALSE;
        try{
            if(buttons!=MK_LBUTTON||!mouseTracker||!composition||!mouseFocus||mouseFocus!=GetFocus()||
               !signalWindow||shortcut()||!composing())return S_OK;
            const auto code=view.at("code").get<std::string>();
            if(edge<=code.size()&&code==view.at("preedit"))
                *eaten=PostMessageW(signalWindow,caretMessage,edge,static_cast<LPARAM>(epoch));
            return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE OnCompositionTerminated(TfEditCookie,ITfComposition *) override {try{if(!ending){composition.Reset();reset();}return S_OK;}catch(...){return E_FAIL;}}

    HRESULT STDMETHODCALLTYPE OnEndEdit(ITfContext *context,TfEditCookie cookie,ITfEditRecord *record) override{
        if(context!=observedContext.Get())return S_OK;
        if(!quick){
            if(ownEdit)return S_OK;
            pasteEditor=nullptr;
            try{
                // External insertion ending at a collapsed caret. TSF exposes
                // the changed range, not the clipboard or the paste command.
                HWND editor=GetFocus();
                if(!record||!canPredict(editor))return S_OK;
                ComPtr<IEnumTfRanges> changes;ComPtr<ITfRange> added;
                ULONG count=0;BOOL empty=TRUE;
                if(record->GetTextAndPropertyUpdates(TF_GTP_INCL_TEXT,nullptr,0,&changes)!=S_OK||!changes||
                   changes->Next(1,&added,&count)!=S_OK||!added||added->IsEmpty(cookie,&empty)!=S_OK||empty)return S_OK;
                TF_SELECTION selected{};
                if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&count)!=S_OK||count!=1)return S_OK;
                ComPtr<ITfRange> caret;caret.Attach(selected.range);
                LONG delta=0;
                if(caret&&caret->IsEmpty(cookie,&empty)==S_OK&&empty&&
                   added->CompareEnd(cookie,caret.Get(),TF_ANCHOR_START,&delta)==S_OK&&!delta&&
                   canUseLibrary(cookie,context,caret.Get())&&context==observedContext.Get())
                    queuePaste(editor);
            }catch(...){}
            return S_OK;
        }
        if(activeContext.Get()!=context)return S_OK;
        BOOL changed=FALSE;
        if(!record||record->GetSelectionStatus(&changed)!=S_OK||changed||
           (recovery&&(!origin||!canUseLibrary(cookie,context,origin.Get(),true)))){
            quick=false;
            if(!PostMessageW(signalWindow,changedMessage,epoch,0))closeQuick();
        }
        return S_OK;
    }
    HRESULT apply(TfEditCookie cookie,ITfContext *context,const Json &op) {
        if(op.at("op")=="assistantCapture"||op.at("op")=="assistantTransfer")
            return assistantEdit(cookie,context,op);
        if(op.at("op")=="predict"){
            auto editor=reinterpret_cast<HWND>(op.at("editor").get<uintptr_t>());
            if(op.at("epoch")!=epoch||context!=activeContext.Get()||!canPredict(editor))return E_ABORT;
            TF_SELECTION selected{};ULONG n=0;BOOL empty=FALSE;
            if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&n)!=S_OK||n!=1)return E_ABORT;
            ComPtr<ITfRange> caret;caret.Attach(selected.range);
            if(!caret||caret->IsEmpty(cookie,&empty)!=S_OK||!empty||!canUseLibrary(cookie,context,caret.Get()))return E_ABORT;
            Json hintFrame={{"action","predict"},{"editor",op.at("editor")},{"epoch",op.at("epoch")}};
            addContext(cookie,context,caret.Get(),editor,hintFrame);
            if(canPredict(editor)&&!hintFrame.value("context","").empty())call(hintFrame);
            return S_OK;
        }
        if(op.at("op")=="quickOpen"||op.at("op")=="paste"||op.at("op")=="manageClip"||op.at("op")=="manageHistory")
            return quickEdit(cookie,context,op);
        if(op.at("op")=="menu"){
            ComPtr<ITfRange> range;
            if(activeContext.Get()!=context||!composition||!personalComposition||op.at("epoch")!=epoch||
               op.at("generation")!=view.at("generation")||composition->GetRange(&range)!=S_OK||
               !canUseLibrary(cookie,context,range.Get()))return E_ABORT;
            if(op.at("kind")=="manage"){
                pendingTerm=view.at("candidates").at(op.at("index").get<size_t>()).get<std::string>();
                call({{"action","manageNotice"}});
            }else{
                auto change=op;change["action"]="menu";change["name"]=op.at("kind");call(change);
            }
            return S_OK;
        }
        if(op.at("op")=="mode"){
            TF_SELECTION selected{};ULONG fetched=0;
            if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&fetched)!=S_OK||fetched!=1)return E_FAIL;
            ComPtr<ITfRange> caret;caret.Attach(selected.range);
            if(caret&&SUCCEEDED(caret->Collapse(cookie,selected.style.ase==TF_AE_START?TF_ANCHOR_START:TF_ANCHOR_END)))
                showCandidates(cookie,context,caret.Get(),true);
            return S_OK;
        }
        if(activeContext.Get()!=context)return E_ABORT;
        if(op.at("op")=="select"&&op.at("generation")!=view.at("generation"))return E_ABORT;
        if(op.contains("epoch")&&(op.at("epoch")!=epoch||op.at("editor")!=reinterpret_cast<uintptr_t>(GetFocus())||
           GetAncestor(GetFocus(),GA_ROOT)!=GetForegroundWindow()))return E_ABORT;
        struct Update{Service *s;bool finished=false;~Update(){if(!finished)s->hide();}} update{this};
        stopMouse();++epoch;
        ComPtr<ITfRange> range;
        if(composition){
            if(FAILED(composition->GetRange(&range)))return E_FAIL;
        }else{
            TF_SELECTION selected{};ULONG fetched=0;
            if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&fetched)!=S_OK||fetched!=1)return E_FAIL;
            range.Attach(selected.range);
        }
        if(!range)return E_FAIL;
        const auto owner=GetFocus();
        auto stamp=epoch;
        personalComposition=(!composition||personalComposition)&&canUseLibrary(cookie,context,range.Get());
        if(owner!=journalOwner){journalOwner=owner;++journalField;receipt={};}
        auto route=session?session->keyboard():0;
        const bool journalEligible=(route&(zapjournal::historyBit|zapjournal::statsBit))&&
            personalComposition&&!recording()&&canUseLibrary(cookie,context,range.Get(),true);
        if(!journalEligible)++journalField;
        receipt.advance(route,composition!=nullptr,journalEligible,GetTickCount64());
        if(op.at("op")=="caret"){
            WCHAR buf[257]{};ULONG count=0;
            if(!composition||range->GetText(cookie,0,buf,257,&count)!=S_OK||!count||count>256||
               std::wstring(buf,count)!=wide(view.value("code",std::string()))){
                if(composition){ending=true;composition->EndComposition(cookie);ending=false;composition.Reset();}
                reset();return E_ABORT;
            }
        }
        auto operation=op;
        for(auto field:{"mark","keypadDecimal","suffix","epoch","editor"})operation.erase(field);
        const bool markOnly=op.at("op")=="mark";
        std::wstring mark;
        if(op.contains("mark")){
            auto ascii=op.at("mark").get<std::string>().at(0);
            if(chineseMarks&&!op.value("keypadDecimal",false)){
                const bool contextual=ascii=='.'||ascii=='"'||ascii=='\''||ascii==':'||ascii=='?'||ascii=='_';
                auto before=contextual?beforeRange(cookie,range.Get()):std::wstring();
                // A preceding digit belongs to the previous token if we're
                // committing a Chinese word before the mark.
                if(composition)before+=L" ";
                mark=zapmarks::translate(ascii,before);
            }
            if(mark.empty())mark.push_back(static_cast<wchar_t>(ascii));
        }
        Json next;
        std::wstring prefix;
        bool rawRemainder=false;
        try{
            if(op.at("op")=="disconnect")throw std::runtime_error("service exited");
            if(composition&&composing()&&(operation["op"]=="key"||operation["op"]=="command")&&
               operation.value("name","")!="CommitRaw"){
                auto moved=editorCaret(cookie,context,range.Get());
                if(moved>=0&&static_cast<size_t>(moved)!=view.value("caret",SIZE_MAX)){
                    auto positioned=engine({{"op","caret"},{"position",moved}});
                    if(positioned.contains("error"))throw std::runtime_error("invalid caret");
                    view=std::move(positioned);
                }
            }
            next=markOnly?view:engine(operation);
            if(next.contains("error")){
                if(composition){ending=true;composition->EndComposition(cookie);ending=false;composition.Reset();}
                reset();return S_OK;
            }
            if(!markOnly&&next.contains("commit")&&next["commit"].is_string())
                prefix=wide(next["commit"].get<std::string>());
            if(op.contains("suffix")){
                if(prefix.empty())return E_FAIL;
                prefix+=wide(op.at("suffix").get<std::string>());
            }
            if(!mark.empty()){
                // A mark ends the phrase. If a partial row was chosen,
                // preserve any unconverted suffix rather than discarding it.
                if(!markOnly&&!next.value("preedit","").empty()){
                    auto rest=engine({{"op","command"},{"name","CommitRaw"}});
                    if(!rest["commit"].is_string())throw std::runtime_error("unfinished phrase");
                    rawRemainder=true;
                    prefix+=wide(rest.at("commit").get<std::string>());
                    next=std::move(rest);
                }
                prefix+=mark;
            }
        }catch(...){
            // Leave already displayed preedit as raw text, never replay a key.
            if(composition){ending=true;composition->EndComposition(cookie);ending=false;composition.Reset();}
            view.clear();session.reset();return E_FAIL;
        }
        auto preedit=wide(next.value("preedit",std::string()));
        if(!composition&&prefix.empty()&&preedit.empty()){view=std::move(next);return S_OK;}
        const auto text=prefix+preedit;
        // A mouse position is never permission to replace editor text.
        HRESULT hr=op.at("op")=="caret"?S_OK:range->SetText(cookie,0,text.data(),static_cast<LONG>(text.size()));
        if(FAILED(hr)){reset();return hr;}
        ComPtr<ITfRange> committed;
        if(hr==S_OK&&receipt.flags&&!rawRemainder&&!prefix.empty()&&prefix.size()<=8192&&
           (operation.at("op")=="select"||markOnly)&&operation.value("name","")!="CommitRaw"&&
           range->Clone(&committed)!=S_OK)committed.Reset();
        // After SetText the key belongs to us. Never let a range/paint
        // failure replay it as a second character in the host application.
        auto failAfterWrite=[&](){
            if(composition){ending=true;composition->EndComposition(cookie);ending=false;composition.Reset();}
            reset();return S_OK;
        };
        if(!prefix.empty()&&!preedit.empty()){
            candidateAnchor.clear();
            LONG moved=0;
            auto count=static_cast<LONG>(prefix.size());
            if(FAILED(range->ShiftStart(cookie,count,&moved,nullptr))||moved!=count)return failAfterWrite();
            // Finish the old composition, then start one whose entire
            // range is the suffix. A host may retain its old anchors
            // after a ShiftStart during a mouse-triggered edit session.
            if(composition){
                ending=true;hr=composition->EndComposition(cookie);ending=false;
                composition.Reset();
                if(FAILED(hr))return failAfterWrite();
            }
        }
        if(preedit.empty()&&composition){
            ending=true;hr=composition->EndComposition(cookie);ending=false;composition.Reset();
            if(FAILED(hr))return failAfterWrite();
        }else if(!preedit.empty()&&!composition){
            candidateAnchor.clear();
            ComPtr<ITfContextComposition> composer;
            if(FAILED(context->QueryInterface(IID_PPV_ARGS(&composer)))||
               FAILED(composer->StartComposition(cookie,range.Get(),this,&composition))||!composition)
                return failAfterWrite();
        }
        ComPtr<ITfRange> caret;
        if(FAILED(range->Clone(&caret)))return failAfterWrite();
        if(!preedit.empty()){
            const auto raw=next.value("code",std::string());
            auto offset=std::min(next.value("caret",raw.size()),raw.size());
            LONG requested=static_cast<LONG>(wide(raw.substr(0,offset)).size()),moved=0;
            if(wide(raw)!=preedit)requested=static_cast<LONG>(preedit.size());
            if(FAILED(caret->ShiftStart(cookie,requested,&moved,nullptr))||moved!=requested||
               FAILED(caret->Collapse(cookie,TF_ANCHOR_START)))return failAfterWrite();
        }else if(FAILED(caret->Collapse(cookie,TF_ANCHOR_END)))return failAfterWrite();
        TF_SELECTION selection{caret.Get(),{TF_AE_NONE,FALSE}};
        if(FAILED(context->SetSelection(cookie,1,&selection)))return failAfterWrite();
        if(stamp!=epoch||activeContext.Get()!=context)return S_OK;
        view=std::move(next);
        // Successful text, composition and selection changes are all required.
        // Never capture surrounding text. Only verify the prefix just written.
        if(committed&&owner==GetFocus()&&session&&canUseLibrary(cookie,context,caret.Get(),true)){
            try{
                std::wstring check(prefix.size(),0);ULONG copied=0;
                if(committed->GetText(cookie,0,check.data(),static_cast<ULONG>(check.size()),&copied)==S_OK&&
                   copied==prefix.size()&&check==prefix&&session&&stamp==epoch&&owner==GetFocus()&&
                   context==activeContext.Get()){
                    auto ack=receipt.make(session->keyboard(),prefix,operation.at("op")=="select",journalField);
                    if(!ack.is_null()){
                        ack["generation"]=view.at("generation");
                        call(ack);
                    }
                }
            }catch(...){} // A local history failure never replays the edit.
            receipt.elapsed=0;
        }
        if(personalComposition&&operation.at("op")=="select"&&!op.contains("mark")&&!prefix.empty()&&
           preedit.empty()&&owner==GetFocus()&&canUseLibrary(cookie,context,caret.Get())){
            try{
                Json ack={{"action","learn"},{"generation",view.at("generation")}};
                if(view.value("predict",false)){
                    ack["editor"]=reinterpret_cast<uintptr_t>(owner);
                    ack["epoch"]=stamp;
                    addContext(cookie,context,caret.Get(),owner,ack);
                }
                if(owner==GetFocus()&&context==activeContext.Get()&&stamp==epoch)call(ack);
            }catch(...){}
        }
        if(!composition&&!pendingTerm.empty()&&owner==GetFocus()&&personalComposition)
            PostMessageW(signalWindow,manageMessage,epoch,0);
        if(composition&&!preedit.empty())trackMouse(context,range.Get());
        try{showCandidates(cookie,context,range.Get());}catch(...){hide();}
        update.finished=true;
        return S_OK;
    }
};
Edit::Edit(Service *service,ITfContext *ctx,Json op):owner(service),context(ctx),operation(std::move(op)){owner->AddRef();++objects;}
Edit::~Edit(){owner->Release();--objects;}
HRESULT STDMETHODCALLTYPE Edit::DoEditSession(TfEditCookie cookie){try{return owner->apply(cookie,context.Get(),operation);}catch(...){return E_FAIL;}}

class Factory final:public IClassFactory {
    std::atomic<long> refs{1};
public:
    Factory(){++objects;}~Factory(){--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {if(!out)return E_POINTER;*out=nullptr;if(iid!=IID_IUnknown&&iid!=IID_IClassFactory)return E_NOINTERFACE;*out=static_cast<IClassFactory *>(this);AddRef();return S_OK;}
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override{auto n=--refs;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer,REFIID iid,void **out) override {if(!out)return E_POINTER;*out=nullptr;if(outer)return CLASS_E_NOAGGREGATION;try{auto instance=new(std::nothrow) Service();if(!instance)return E_OUTOFMEMORY;auto hr=instance->QueryInterface(iid,out);instance->Release();return hr;}catch(...){return E_OUTOFMEMORY;}}
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {if(lock)++locks;else{long n=locks.load();while(n>0&&!locks.compare_exchange_weak(n,n-1)){}if(n<=0)return E_UNEXPECTED;}return S_OK;}
};

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid,REFIID iid,void **out){if(!out)return E_POINTER;*out=nullptr;if(clsid!=ZapClsid)return CLASS_E_CLASSNOTAVAILABLE;auto factory=new(std::nothrow) Factory();if(!factory)return E_OUTOFMEMORY;auto hr=factory->QueryInterface(iid,out);factory->Release();return hr;}
extern "C" HRESULT __stdcall DllCanUnloadNow(){return objects.load()==0&&locks.load()==0?S_OK:S_FALSE;}

static HRESULT registration(bool install) {
    // 只改本产品的当前用户 COM 项；不自动激活输入源或重置用户的其他键盘。
    const std::wstring key=std::wstring(L"Software\\Classes\\CLSID\\")+ZapClsidText;
    ComPtr<ITfInputProcessorProfileMgr> profiles;
    ComPtr<ITfCategoryMgr> categories;
    HRESULT hr=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&profiles));if(FAILED(hr))return hr;
    hr=CoCreateInstance(CLSID_TF_CategoryMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&categories));if(FAILED(hr))return hr;
    auto remove=[&](){
        HRESULT a=profiles->UnregisterProfile(ZapClsid,ZapLanguage,ZapProfile,0);
        HRESULT b=categories->UnregisterCategory(ZapClsid,GUID_TFCAT_TIP_KEYBOARD,ZapClsid);
        LSTATUS c=RegDeleteTreeW(HKEY_CURRENT_USER,key.c_str());
        return FAILED(a)?a:FAILED(b)?b:(c==ERROR_SUCCESS||c==ERROR_FILE_NOT_FOUND)?S_OK:HRESULT_FROM_WIN32(c);
    };
    if(!install)return remove();
    HKEY opened=nullptr;
    auto path=modulePath();if(path.empty())return E_FAIL;
    auto error=RegCreateKeyExW(HKEY_CURRENT_USER,(key+L"\\InprocServer32").c_str(),0,nullptr,0,KEY_WRITE,nullptr,&opened,nullptr);
    if(error!=ERROR_SUCCESS)return HRESULT_FROM_WIN32(error);
    error=RegSetValueExW(opened,nullptr,0,REG_SZ,reinterpret_cast<const BYTE *>(path.c_str()),static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)));
    if(error==ERROR_SUCCESS)error=RegSetValueExW(opened,L"ThreadingModel",0,REG_SZ,reinterpret_cast<const BYTE *>(L"Apartment"),sizeof(L"Apartment"));
    RegCloseKey(opened);if(error!=ERROR_SUCCESS){remove();return HRESULT_FROM_WIN32(error);}
    const wchar_t name[]=L"闪电输入法 ZapIME";
    hr=profiles->RegisterProfile(ZapClsid,ZapLanguage,ZapProfile,name,static_cast<ULONG>(wcslen(name)),path.c_str(),static_cast<ULONG>(path.size()),0,nullptr,0,TRUE,0);
    if(SUCCEEDED(hr))hr=categories->RegisterCategory(ZapClsid,GUID_TFCAT_TIP_KEYBOARD,ZapClsid);
    if(FAILED(hr))remove();return hr;
}
extern "C" HRESULT __stdcall DllRegisterServer(){try{return registration(true);}catch(...){return E_FAIL;}}
extern "C" HRESULT __stdcall DllUnregisterServer(){try{return registration(false);}catch(...){return E_FAIL;}}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)module=instance;return TRUE;}
