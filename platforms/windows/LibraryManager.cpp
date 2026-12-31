// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "Library.h"
#include "ClipboardHistory.h"
#include "TypingJournal.h"
#include "FluentHost.h"
#include "ManagerInstance.h"
#include "AssistantWindow.h"
#include "Settings.h"
#include "SettingsDialog.h"
#include "Version.h"
#include "UpdateClient.h"
#include "AccountClient.h"
#include "AccountPage.h"
#include "Registration.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <array>
#include <condition_variable>
#include <cwctype>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#pragma comment(lib,"comctl32.lib")
#pragma comment(lib,"dwmapi.lib")

// Called by a WinUI background task in this process. Never expose a named
// pipe, a command-line verb or a path to retrieve private text.
extern "C" __declspec(dllexport) char* __cdecl ZapLocalInput(HWND owner,const char *json){
    try{
        DWORD pid=0;
        if(!owner||!json||!GetWindowThreadProcessId(owner,&pid)||pid!=GetCurrentProcessId()||
           !GetPropW(owner,zaplib::instance::ready))return nullptr;
        auto in=zapipc::Json::parse(json);
        auto action=in.at("op").get<std::string>();
        bool copy=action=="copy";
        if(copy)in["op"]="select";
        else if(action=="select"||action=="expiry")return nullptr;
        auto out=zapjournal::request(in);
        if(copy&&!out.contains("error")){
            if(!zaplib::history::availableDesktop()||out.at("expires").get<int64_t>()<=zapjournal::now())return nullptr;
            out=zaplib::history::copy(owner,zaplib::wide(out.at("text").get<std::string>()));
        }
        auto bytes=out.dump();
        auto buf=static_cast<char*>(CoTaskMemAlloc(bytes.size()+1));
        if(buf)memcpy(buf,bytes.c_str(),bytes.size()+1);
        return buf;
    }catch(...){return nullptr;}
}

namespace zaplib {
namespace {
constexpr UINT readyMessage=WM_APP+192;
constexpr UINT accountReadyMessage=WM_APP+193;
constexpr UINT confirmMessage=WM_APP+194;
constexpr UINT focusRequest=WM_APP+196,focusOnly=WM_APP+197;
constexpr UINT_PTR searchTimer=1, expiryTimer=2, updateTimer=3, accountTimer=4;
constexpr wchar_t managerClass[]=L"ZapIME.LibraryManager", dialogClass[]=L"ZapIME.LibraryDialog";
constexpr int wordNav=101, clipNav=102, primary=103, search=104, tab0=105, tab1=106, tab2=107;
constexpr int clearRecords=108, undo=109, retry=110, previous=111, next=112, status=113, locate=114;
constexpr int dlgText=201, dlgCode=202, dlgSave=203, dlgCancel=204, dlgDuplicate=205;
constexpr int settingsNav=301, settingsAction=310, settingsRetry=311, settingsStatus=312;
// Keep the existing About control ID 305. Update is displayed before About.
constexpr int updatePage=5, accountPage=6, settingsCount=7;
constexpr const wchar_t *settingsTitles[]={L"常规",L"外观",L"快捷键",L"隐私",L"关于",L"更新",L"账户与同步"};
constexpr int updateAction=380, updateAutomatic=381, updateDownload=382, updateManage=383,
    updateBack=384, updateUninstall=385, updateTitle=386, updateDetail=387,
    updateInstalled=388, updateRunning=389, updateChecked=390, updateHistory0=391,
    updateHistory1=392, updateProgress=393, updatePrevious=394, updateNext=395,
    updateHistoryResult0=396,updateHistoryResult1=397,updateEnd=397;
constexpr int snippetNav=308,accountFooter=409, accountPrimary=410, accountSecondary=411,
    accountScope0=412, accountScope1=413, accountScope2=414, accountCenter=415, accountLogout=416,
    accountDevices=417, accountBack=418, accountStatus=419, accountMessage=420, accountName=421,
    accountProgress=422, accountLocal=423, accountRemote=424, accountBoth=425,
    accountLocalText=426, accountRemoteText=427, accountChooseFile=428, accountFileName=429,
    accountRecoveryCode=430, accountShowCode=431, accountCopies=432, accountCopyText=433,
    accountCopyCode=434, accountPrevious=435, accountNext=436, accountDisclosure=437, accountRowName=440,
    accountRowInfo=444, accountRevoke=448, accountServerAddress=452, accountUsername=453,
    accountPassword=454, accountEmail=455, accountDetect=456, accountRegister=457,
    accountForgot=458, accountSwitch=459, accountShowPassword=460, accountScope3=461,
    accountPreserve=462, accountExternal=463, accountMailToggle=464, accountAll=465, accountRefresh=466, accountEnd=466;
constexpr int rowBase=1000, summaryBase=1500, pageSize=6, maxClipboard=8192;
constexpr uint64_t dayMs=86400000;

bool darkMode(){
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if(SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0)&&
       (contrast.dwFlags&HCF_HIGHCONTRASTON))
        return GetRValue(GetSysColor(COLOR_WINDOW))<128;
    DWORD value=1,length=sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&length)==ERROR_SUCCESS&&!value;
}

struct Colors {
    COLORREF bg,nav,ink,muted,line,blue,pale,blueText,gold,warning,onAccent,notice;
};
Colors colors(bool dark){
    if(dark)return {RGB(38,42,49),RGB(28,31,37),RGB(243,247,255),RGB(182,197,218),
        RGB(81,94,112),RGB(162,199,255),RGB(57,76,106),RGB(168,205,255),RGB(245,191,83),
        RGB(248,170,164),RGB(18,32,51),RGB(31,44,65)};
    return {RGB(255,255,255),RGB(242,247,255),RGB(19,38,65),RGB(77,96,123),
        RGB(211,224,242),RGB(18,85,214),RGB(230,240,255),RGB(14,77,198),RGB(175,101,10),
        RGB(156,47,48),RGB(255,255,255),RGB(36,53,78)};
}
void paintBlock(HDC dc,RECT rect,COLORREF color){
    HBRUSH brush=CreateSolidBrush(color);
    if(brush){FillRect(dc,&rect,brush);DeleteObject(brush);}
}
void paintRounded(HDC dc,RECT rect,int radius,COLORREF back,COLORREF border){
    HBRUSH brush=CreateSolidBrush(back);
    HPEN pen=CreatePen(PS_SOLID,1,border);
    if(brush&&pen){
        auto oldBrush=SelectObject(dc,brush),oldPen=SelectObject(dc,pen);
        RoundRect(dc,rect.left,rect.top,rect.right,rect.bottom,radius,radius);
        SelectObject(dc,oldBrush);SelectObject(dc,oldPen);
    }
    if(brush)DeleteObject(brush);
    if(pen)DeleteObject(pen);
}
void label(HDC dc,RECT rect,const std::wstring &value,HFONT font,COLORREF color,UINT flags=DT_LEFT){
    auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);
    DrawTextW(dc,value.c_str(),static_cast<int>(value.size()),&rect,
              flags|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(dc,old);
}
std::wstring windowText(HWND hwnd,size_t max){
    auto length=static_cast<size_t>(GetWindowTextLengthW(hwnd));
    if(length>max)throw std::length_error("edit");
    std::wstring result(length+1,L'\0');
    auto n=GetWindowTextW(hwnd,result.data(),static_cast<int>(result.size()));
    result.resize(static_cast<size_t>(n));
    return result;
}
std::wstring field(const Json &value,const char *name){
    return wide(value.value(name,""));
}
uint64_t milliseconds(){
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER now{};
    now.LowPart=ft.dwLowDateTime;now.HighPart=ft.dwHighDateTime;
    return (now.QuadPart-116444736000000000ULL)/10000;
}
std::wstring age(uint64_t created,uint64_t expires){
    if(!expires)return L"长期保留";
    auto now=milliseconds();
    auto elapsed=(now>=created?(now-created)/dayMs:0);
    auto left=expires>now?(expires-now+dayMs-1)/dayMs:0;
    std::wstring first=elapsed==0?L"今天保存":(elapsed==1?L"昨天保存":std::to_wstring(elapsed)+L" 天前保存");
    return first+(left?L" · "+std::to_wstring(left)+L" 天后过期":L" · 已过期");
}
std::wstring oneLine(std::wstring value){
    for(auto &ch:value)if(ch<L' ')ch=L' ';
    return value;
}

std::wstring issue(const Json &reply){
    auto error=reply.value("error","");
    if(error=="clipboard_empty")return L"剪贴板中没有可保存的纯文本。";
    if(error=="clipboard_busy")return L"暂时无法读取剪贴板，请重试。";
    if(error=="clipboard_changed")return L"剪贴板内容已变化，请重新复制后再保存。";
    if(error=="too_long")return L"文本过长，最多可保存 8192 个 UTF-16 单元。";
    if(error=="sensitive")return L"内容被标记为敏感或疑似验证码，未保存。";
    if(error=="duplicate")return L"相同内容已存在。";
    if(error=="account_changed")return L"本机账号资料已切换。请关闭编辑窗口并重新操作。";
    if(error=="stale")return L"记录已更新，请刷新后重试。";
    if(error=="expired")return L"这条临时记录已过期。";
    if(error=="invalid")return L"请检查填写内容或长度，再试一次。";
    if(error=="limit")return L"本机记录已达上限，请整理后重试。";
    return L"操作未完成，请重试。";
}

enum class Task { list, preview, historyToggle, copyText, get, mutation, edit, clear, revert, clipboard, settingsRead, settingsSave, about,
                  updateRead, updateCommand, accountRead, accountCommand };
struct Result { Task kind; Json value; };
class Worker {
    using Job=std::pair<Task,std::function<Json()>>;
    HWND target;
    UINT message;
    std::mutex lock;
    std::condition_variable wake;
    std::optional<Job> queued;
    std::optional<Result> answer;
    bool stop=false;
    std::thread thread;
    void run(){
        for(;;){
            std::unique_lock<std::mutex> guard(lock);
            wake.wait(guard,[&]{return stop||queued.has_value();});
            if(stop)return;
            Job job=std::move(*queued);queued.reset();
            guard.unlock();
            Json result;
            try{result=job.second();}catch(...){result={{"error","storage"}};}
            guard.lock();
            if(stop)return;
            answer=Result{job.first,std::move(result)};
            PostMessageW(target,message,0,0);
        }
    }
public:
    explicit Worker(HWND hwnd,UINT ready=readyMessage):target(hwnd),message(ready),thread([this]{run();}){}
    ~Worker(){
        {std::lock_guard<std::mutex> guard(lock);stop=true;}
        wake.notify_one();thread.join();
    }
    void start(Task kind,std::function<Json()> work){
        std::lock_guard<std::mutex> guard(lock);
        queued=Job{kind,std::move(work)};wake.notify_one();
    }
    std::optional<Result> take(){
        std::lock_guard<std::mutex> guard(lock);
        auto value=std::move(answer);answer.reset();return value;
    }
};

class Manager {
    int wordSource=0;
    struct Page { std::wstring query; size_t tab=0,part=0; std::string id; };
    HWND window=nullptr,dialog=nullptr;
    int settingsPage=-1;
    bool settingsKnown=false,settingsBusy=false,settingsWriting=false,settingsRetryable=false;
    bool demoExpanded=false,fontDragging=false;
    int previewFont=20;
    zapset::Settings settings;
    std::optional<zapset::Settings> retryDraft;
    std::wstring settingsNotice;
    int historyKey=zapjournal::defaultKey;
    Json sessionInfo,versions=Json::object();
    std::unique_ptr<instance::Request> pendingEntry;
    zapipc::Handle entrySource;
    Json updateInfo=Json::object();
    bool updateKnown=false,versionManagement=false,updateCommandError=false,updateLayoutPending=false,updatePassive=false;
    size_t historyPage=0;
    ULONGLONG updatePendingUntil=0;
    int deferredUpdateClick=0;
    std::unique_ptr<Worker> worker;
    std::unique_ptr<Worker> accountWorker;
    zapaccountui::View account;
    bool accountBusy=false,accountPassive=false,accountVisited=false,recoveryShown=false;
    size_t devicePage=0,copyPage=0;
    std::wstring recoveryFile;
    std::string copySelection;
    std::optional<Json> deferredAccount;
    fs::path libraryProfile;
    bool passwordShown=false,detectDraft=false,switchPreserve=false,ignoreServerEdit=false,
        closeAfterDiscard=false;
    std::optional<Json> authRequest;
    zapaccountui::Page authReturn=zapaccountui::Page::home;
    Json authBasis;
    bool submitted=false,formTouched=false,mailExpanded=false;
    std::string formIssue;
    std::wstring formNotice;
    zapaccountui::PasswordSize passwordSize{L""};
    std::array<Page,3> pages{};
    bool snippet=false;
    bool clip=false,loading=false,busy=false,ready=false,deferred=false,internal=false,dark=false;
    bool dialogEdit=false,dialogWord=false,dialogSnippet=false,dialogSaving=false,warning=false;
    std::wstring dialogTitle,dialogDetails,dialogNote,originalText,originalCode,message,pendingNotice;
    Json records=Json::array(),editing=nullptr;
    std::string undoToken,duplicateId,highlight;
    std::function<void()> confirm;
    uint64_t version=0;
    size_t total=0,count=0,pins=0,learned=0;
    unsigned dpi=96;
    HFONT normal=nullptr,detailFont=nullptr,bold=nullptr,titleFont=nullptr,icons=nullptr;
    int activeNav=-1,journalNav=0;
    HBRUSH brush=nullptr;
    Colors palette=colors(false);
    int left=0,right=0,height=0,firstY=0,rowHeight=0;
    int scale(int n) const{return MulDiv(n,static_cast<int>(dpi),96);}
    Page &page(){return pages[snippet?2:clip?1:0];}
    bool favoritePage(){return clip&&page().tab==2;}
    const char *kind(){return snippet?"snippet":favoritePage()?"favorite":(clip?"clip":"word");}

    HWND child(HWND parent,int id){return GetDlgItem(parent,id);}
    void put(HWND parent,int id,int x,int y,int w,int h,bool show=true){
        auto ctrl=child(parent,id);
        if(ctrl)SetWindowPos(ctrl,nullptr,x,y,std::max(0,w),std::max(0,h),
                              SWP_NOZORDER|SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
    }
    void caption(HWND parent,int id,const wchar_t *name){
        auto ctrl=child(parent,id);
        if(ctrl&&windowText(ctrl,maxClipboard*2)!=name)SetWindowTextW(ctrl,name);
    }
    void enable(HWND parent,int id,bool active){
        EnableWindow(child(parent,id),active);
    }
    HWND control(HWND parent,const wchar_t *cls,int id,const wchar_t *value,DWORD style){
        auto result=CreateWindowExW(0,cls,value,WS_CHILD|style,0,0,1,1,parent,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if(!result)throw std::runtime_error("management control");
        SendMessageW(result,WM_SETFONT,reinterpret_cast<WPARAM>(normal),FALSE);
        return result;
    }
    void button(HWND parent,int id,const wchar_t *value){
        control(parent,L"BUTTON",id,value,WS_TABSTOP|BS_OWNERDRAW);
    }
    static LRESULT CALLBACK editProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data){
        auto *owner=reinterpret_cast<Manager*>(data);
        if(msg==WM_SETFOCUS||msg==WM_KILLFOCUS)InvalidateRect(GetParent(hwnd),nullptr,FALSE);
        if(msg==WM_NCDESTROY){
            RemoveWindowSubclass(hwnd,editProc,1);
            RemovePropW(hwnd,L"ZapIME.PrivateEdit");
        }else if(msg==WM_KILLFOCUS&&GetDlgCtrlID(hwnd)==accountPassword&&
                 reinterpret_cast<HWND>(w)!=owner->child(owner->window,accountShowPassword)){
            owner->maskPassword();
        }else if(GetDlgCtrlID(hwnd)==334&&msg==WM_KEYDOWN){
            if(w==VK_ESCAPE){owner->layout();return 0;}
            if(w==VK_RETURN){
                const auto size=windowText(hwnd,2);
                bool digits=!size.empty()&&std::all_of(size.begin(),size.end(),[](wchar_t c){return c>=L'0'&&c<=L'9';});
                owner->applyFont(digits?std::stoi(size):0);return 0;
            }
        }else if(GetDlgCtrlID(hwnd)==334&&msg==WM_CHAR&&(w==VK_ESCAPE||w==VK_RETURN)){
            return 0;
        }else if(msg==WM_KEYDOWN&&w==VK_ESCAPE&&owner->dialog){
            PostMessageW(owner->dialog,WM_COMMAND,dlgCancel,0);
            return 0;
        }else if(msg==WM_KEYDOWN&&w==VK_RETURN&&owner->dialog&&
                 (!(GetWindowLongPtrW(hwnd,GWL_STYLE)&ES_MULTILINE)||(GetKeyState(VK_CONTROL)&0x8000))){
            PostMessageW(owner->dialog,WM_COMMAND,dlgSave,0);
            return 0;
        }else if(msg==WM_CHAR&&owner->dialog&&(w==VK_ESCAPE||
                 (w==VK_RETURN&&(!(GetWindowLongPtrW(hwnd,GWL_STYLE)&ES_MULTILINE)||
                                  (GetKeyState(VK_CONTROL)&0x8000)))))return 0;
        return DefSubclassProc(hwnd,msg,w,l);
    }
    HWND input(HWND parent,int id,const std::wstring &value,int limit,bool multiline=false){
        auto hwnd=control(parent,L"EDIT",id,value.c_str(),
            WS_TABSTOP|(multiline?(ES_MULTILINE|ES_WANTRETURN|ES_AUTOVSCROLL|WS_VSCROLL):ES_AUTOHSCROLL));
        SetPropW(hwnd,L"ZapIME.PrivateEdit",reinterpret_cast<HANDLE>(1));
        SetWindowSubclass(hwnd,editProc,1,reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(hwnd,EM_SETLIMITTEXT,limit,0);
        return hwnd;
    }
    static BOOL CALLBACK setFont(HWND child,LPARAM font){SendMessageW(child,WM_SETFONT,font,FALSE);return TRUE;}
    void theme(){
        dark=settings.theme?settings.theme==2:darkMode();palette=colors(dark);
        BOOL attribute=dark;
        DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&attribute,sizeof(attribute));
        if(dialog)DwmSetWindowAttribute(dialog,DWMWA_USE_IMMERSIVE_DARK_MODE,&attribute,sizeof(attribute));
        if(brush)DeleteObject(brush);
        brush=CreateSolidBrush(palette.bg);
        const HFONT old[]={normal,detailFont,bold,titleFont,icons};
        auto font=[&](int size,int weight){
            return CreateFontW(-scale(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        };
        normal=font(15,FW_NORMAL);detailFont=font(14,FW_NORMAL);
        bold=font(17,FW_SEMIBOLD);titleFont=font(27,FW_SEMIBOLD);
        icons=CreateFontW(-scale(18),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe MDL2 Assets");
        EnumChildWindows(window,setFont,reinterpret_cast<LPARAM>(normal));
        if(dialog)EnumChildWindows(dialog,setFont,reinterpret_cast<LPARAM>(normal));
        for(auto item:old)if(item)DeleteObject(item);
    }
    void setMessage(const std::wstring &value,bool fail=false){
        publishLater();
        message=value;warning=fail;caption(window,status,value.c_str());
        if(window)InvalidateRect(window,nullptr,FALSE);
    }
    void setQueryText(const std::wstring &text){
        internal=true;
        SetWindowTextW(child(window,search),text.c_str());
        internal=false;
    }
    void updateRows(){
        SetPropW(window,L"ZapIME.LibraryPage",reinterpret_cast<HANDLE>(
            static_cast<UINT_PTR>(snippet?4:favoritePage()?3:clip?2:1)));
        if(ready)SetPropW(window,L"ZapIME.LibraryRows",reinterpret_cast<HANDLE>(records.size()+1));
        else RemovePropW(window,L"ZapIME.LibraryRows");
        for(int i=0;i<pageSize;++i){
            bool visible=ready&&static_cast<size_t>(i)<records.size();
            const auto row=visible?records.at(i):Json::object();
            caption(window,summaryBase+i,visible?oneLine(field(row,"text")).c_str():L"");
            caption(window,rowBase+i*3,row.value("pinned",false)?L"取消置顶":L"置顶");
            caption(window,rowBase+i*3+1,row.value("favorite","").empty()?L"另存为收藏":L"查看收藏");
            for(int k=0;k<3;++k)enable(window,rowBase+i*3+k,visible&&!busy);
        }
    }
    void createAccount(){
        for(int id:{accountFooter,accountPrimary,accountSecondary,accountScope0,accountScope1,accountScope2,
                accountCenter,accountLogout,accountDevices,accountBack,accountLocal,accountRemote,accountBoth,
                accountChooseFile,accountShowCode,accountCopies,accountPrevious,accountNext,
                accountRevoke,accountRevoke+1,accountRevoke+2,accountRevoke+3,accountDetect,
                accountRegister,accountForgot,accountSwitch,accountShowPassword,accountScope3,
                accountPreserve,accountExternal,accountMailToggle,accountAll,accountRefresh})button(window,id,L"");
        for(int id:{accountStatus,accountMessage,accountName,accountProgress,accountFileName,accountDisclosure,
                accountRowName,accountRowName+1,accountRowName+2,accountRowName+3,
                accountRowInfo,accountRowInfo+1,accountRowInfo+2,accountRowInfo+3})
            control(window,L"STATIC",id,L"",SS_LEFT|SS_NOPREFIX|
                ((id==accountMessage||id==accountDisclosure)?0:SS_CENTERIMAGE|SS_ENDELLIPSIS));
        for(int id:{accountLocalText,accountRemoteText,accountCopyText}){
            auto text=input(window,id,L"",maxClipboard,true);
            SendMessageW(text,EM_SETREADONLY,TRUE,0);
        }
        auto code=input(window,accountRecoveryCode,L"",256);
        SetWindowLongPtrW(code,GWL_STYLE,GetWindowLongPtrW(code,GWL_STYLE)|ES_PASSWORD);
        SendMessageW(code,EM_SETPASSWORDCHAR,0x25cf,0);
        SendMessageW(code,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"输入恢复码"));
        auto shortcut=input(window,accountCopyCode,L"",128);
        SendMessageW(shortcut,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"输入快捷码"));
        auto address=input(window,accountServerAddress,L"",512);
        SendMessageW(address,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"https://sync.example.com"));
        auto username=input(window,accountUsername,L"",254);
        SendMessageW(username,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"输入用户名"));
        auto password=input(window,accountPassword,L"",1024);
        SetWindowLongPtrW(password,GWL_STYLE,GetWindowLongPtrW(password,GWL_STYLE)|ES_PASSWORD);
        SendMessageW(password,EM_SETPASSWORDCHAR,0x25cf,0);
        SendMessageW(password,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"输入密码"));
        auto email=input(window,accountEmail,L"",254);
        SendMessageW(email,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"选填"));
    }
    bool authForm()const{
        using zapaccountui::Page;
        return account.page==Page::nativeLogin||account.page==Page::registration;
    }
    bool registration()const{return account.page==zapaccountui::Page::registration;}
    bool registrationClosed()const{return registration()&&!account.snapshot.value("registrationOpen",false);}
    bool authUnknown()const{return registration()&&formIssue=="unknown";}
    bool showMail()const{return registration()&&mailExpanded&&!registrationClosed()&&!authUnknown();}
    int formExtra()const{return std::clamp(MulDiv(height,96,static_cast<int>(dpi))-530,0,130);}
    int headingHeight()const{return 98+formExtra()/3;}
    int profileBottom()const{return 131+formExtra()/5;}
    int scopeTop()const{return profileBottom()+44;}
    int scopePitch()const{return 52+formExtra()/10;}
    int scopeEnd()const{return scopeTop()+4*scopePitch();}
    int footerTop()const{return 470+formExtra();}
    int scopeId(int i)const{return i==3?accountScope3:accountScope0+i;}
    int devicePitch()const{return 60+formExtra()/9;}
    int formStart()const{return headingHeight()+47+(registration()?0:45);}
    int formGap()const{return 87+formExtra()/6;}
    int formBottom()const{return 450+formExtra();}
    int contentLeft()const{return left+std::max(scale(6),(right-left-scale(480))/2);}
    int contentRight()const{return right-(contentLeft()-left);}
    void resetForm(){
        formIssue.clear();formNotice.clear();formTouched=false;mailExpanded=false;submitted=false;
        SetWindowTextW(child(window,accountEmail),L"");
    }
    int firstInvalid(){
        if(GetWindowTextLengthW(child(window,accountUsername))==0||
           (registration()&&(!zapaccountui::validUser(windowText(child(window,accountUsername),254))||formIssue=="username")))return accountUsername;
        if(!passwordSize.allowed(registration()))return accountPassword;
        if(showMail()&&(!zapaccountui::validMail(windowText(child(window,accountEmail),254))||formIssue=="email"))return accountEmail;
        return 0;
    }
    bool authReady(){
        return !candidateWorking()&&!submitted&&!account.candidate().empty()&&
               (registrationClosed()||authUnknown()||!firstInvalid());
    }
    void refreshForm(){
        if(!authForm())return;
        enable(window,accountPrimary,(!accountBusy||accountPassive)&&authReady());
        InvalidateRect(window,nullptr,FALSE);
    }
    void authEdited(int id){
        if(id==accountPassword){
            wchar_t secret[1025]{};
            int length=GetWindowTextW(child(window,id),secret,static_cast<int>(std::size(secret)));
            passwordSize=zapaccountui::PasswordSize({secret,static_cast<size_t>(length)});
            SecureZeroMemory(secret,sizeof(secret));
        }
        if(!authForm()||submitted)return;
        if((formIssue=="username"&&id==accountUsername)||(formIssue=="email"&&id==accountEmail)||
           formIssue=="credentials"||formIssue=="notice"||(formIssue=="success"&&id==accountUsername)){
            formIssue.clear();formNotice.clear();
        }
        refreshForm();
    }
    bool authKey(MSG &msg){
        if(msg.message!=WM_KEYDOWN)return false;
        if(account.page==zapaccountui::Page::password&&msg.wParam==VK_ESCAPE){
            accountCommand(accountSecondary,BN_CLICKED);return true;
        }
        if(account.page==zapaccountui::Page::consent&&msg.wParam==VK_TAB){
            std::vector<HWND> order;
            for(int id:{accountDevices,accountAll,accountScope0,accountScope1,accountScope2,accountScope3,accountSecondary,accountPrimary})
                if(IsWindowEnabled(child(window,id)))order.push_back(child(window,id));
            auto pos=std::find(order.begin(),order.end(),GetFocus());
            if(pos==order.end())return false;
            const bool reverse=GetKeyState(VK_SHIFT)<0;
            if((reverse&&pos==order.begin())||(!reverse&&pos+1==order.end()))
                SetFocus(child(window,settingsNav+accountPage));
            else SetFocus(reverse?*std::prev(pos):*std::next(pos));
            return true;
        }
        if(!authForm())return false;
        auto focus=GetFocus();
        if(msg.wParam==VK_RETURN&&(focus==child(window,accountUsername)||focus==child(window,accountPassword)||
                                     focus==child(window,accountEmail))){
            if(!submitted&&!candidateWorking()&&!authUnknown()){
                formTouched=true;refreshForm();
                if(auto id=firstInvalid()){SetFocus(child(window,id));return true;}
            }
            return false;
        }
        if(msg.wParam!=VK_TAB||GetKeyState(VK_CONTROL)<0||GetKeyState(VK_MENU)<0)return false;
        std::vector<HWND> order;
        for(int id:{accountSwitch,accountUsername,accountPassword,accountShowPassword,accountMailToggle,accountEmail,
                    accountPrimary,accountRegister,accountForgot,accountSecondary}){
            auto h=child(window,id);
            if(h&&IsWindowEnabled(h)&&IsWindowVisible(h))order.push_back(h);
        }
        auto pos=std::find(order.begin(),order.end(),focus);
        if(pos==order.end())return false;
        if((GetKeyState(VK_SHIFT)<0&&pos==order.begin())||(GetKeyState(VK_SHIFT)>=0&&pos+1==order.end()))return false;
        SetFocus(GetKeyState(VK_SHIFT)<0?*std::prev(pos):*std::next(pos));return true;
    }
    void maskPassword(){
        if(!passwordShown)return;
        passwordShown=false;
        auto edit=child(window,accountPassword);
        if(!edit)return;
        SendMessageW(edit,EM_SETPASSWORDCHAR,0x25cf,0);
        InvalidateRect(edit,nullptr,TRUE);
        if(auto eye=child(window,accountShowPassword))InvalidateRect(eye,nullptr,TRUE);
    }
    void clearPassword(){
        ++secretEpoch;
        if(auto edit=child(window,accountPassword)){
            SetWindowTextW(edit,L"");SendMessageW(edit,EM_SETPASSWORDCHAR,0x25cf,0);
            SendMessageW(edit,EM_EMPTYUNDOBUFFER,0,0);
        }
        passwordShown=false;
    }
    void showServerDraft(const std::wstring &address){
        ignoreServerEdit=true;SetWindowTextW(child(window,accountServerAddress),address.c_str());
        ignoreServerEdit=false;
    }
    bool candidateReady()const{
        return account.detected()&&detectDraft;
    }
    bool candidateWorking()const{
        auto state=account.candidateState();
        return state=="detecting"||state=="signingIn"||state=="registering"||state=="sendingReset";
    }
    std::wstring candidateNote()const{
        if(account.page==zapaccountui::Page::server&&!detectDraft)return L"请输入 HTTPS 地址，检测通过后即可登录或注册。";
        auto reason=accountText(account.snapshot,"candidateError",260);
        if(!reason.empty())return reason;
        const auto state=account.candidateState();
        if(state=="detecting")return L"正在检测服务器…";
        if(state=="signingIn")return L"正在登录…";
        if(state=="registering")return L"正在注册账号…";
        if(state=="sendingReset")return L"正在发送重置链接…";
        if(state=="registered")return L"注册成功，请登录。";
        if(state=="resetSent")return L"如果已绑定验证邮箱，请检查邮箱中的重置链接。";
        if(candidateReady())return L"连接正常";
        return L"请检测连接后继续。";
    }
    void beginConfigure(){
        resetForm();clearPassword();authRequest.reset();detectDraft=false;switchPreserve=false;
        account.configure();showServerDraft(account.signedIn()?L"":wide(account.server()));
        SetWindowTextW(child(window,accountUsername),L"");SetWindowTextW(child(window,accountEmail),L"");
        layout();
    }
    void discardConfigure(){
        clearPassword();detectDraft=false;switchPreserve=false;
        account.cancelServer();showServerDraft(wide(account.server()));
        accountRequest({{"op","discard"}});
    }
    void enterCandidateLogin(){
        account.page=zapaccountui::Page::nativeLogin;
        resetForm();clearPassword();layout();
        SetFocus(child(window,GetWindowTextLengthW(child(window,accountUsername))?accountPassword:accountUsername));
    }
    bool revocable(const Json &request)const{
        if(request.value("op","")!="revoke")return true;
        const auto target=request.value("id",std::string{});
        if(target.empty())return false;
        for(const auto &row:accountDeviceRows())
            if(row.value("id","")==target)return !row.value("self",false)&&
                !row.value("owner",false)&&!row.value("revoked",false);
        return false;
    }
    void beginNativeVerification(Json request){
        authRequest=std::move(request);authBasis=account.snapshot;authReturn=account.page;
        clearPassword();account.page=zapaccountui::Page::password;layout();
        SetFocus(child(window,accountPassword));
    }
    void clearRecovery(){
        ++secretEpoch;
        if(auto code=child(window,accountRecoveryCode)){
            SetWindowTextW(code,L"");SendMessageW(code,EM_EMPTYUNDOBUFFER,0,0);SendMessageW(code,EM_SETPASSWORDCHAR,0x25cf,0);
        }
        recoveryShown=false;recoveryFile.clear();
    }
    static std::wstring accountText(const Json &row,const char *key,size_t limit=180){
        if(!row.is_object()||!row.contains(key)||!row[key].is_string())return {};
        auto value=field(row,key);if(value.size()>limit)value.resize(limit);return value;
    }
    void accountCaption(int id,const std::wstring &text){
        auto ctrl=child(window,id);
        if(ctrl&&windowText(ctrl,maxClipboard*2)!=text)SetWindowTextW(ctrl,text.c_str());
    }
    std::wstring accountStatusText()const{
        const auto state=account.state();
        if(state=="reading")return L"正在读取账户状态…";
        if(state=="unconfigured")return L"账户服务尚未配置";
        if(state=="waiting")return L"等待浏览器确认";
        if(state=="local")return L"已登录 · 仅本机";
        if(state=="syncing")return L"正在同步";
        if(state=="synced")return L"已同步";
        if(state=="offline")return L"网络暂不可用";
        if(state=="expired")return L"登录已过期";
        if(state=="revoked")return L"本机授权已撤销";
        if(state=="recovery")return L"需要恢复原密钥";
        if(state=="conflict")return L"有同步冲突需要处理";
        if(state=="paused")return L"同步已暂停";
        if(state=="error")return L"操作暂未完成";
        return L"仅保存在本机";
    }
    std::wstring accountFooterText()const{
        if(!account.known||account.state()=="signedOut"||account.state()=="unconfigured")return L"仅保存在本机";
        if(account.state()=="conflict")return L"待处理 "+std::to_wstring(std::max(1,account.snapshot.value("pending",0)))+L" 项";
        if(account.state()=="recovery")return L"同步已暂停";
        return accountStatusText();
    }
    std::wstring accountNote()const{
        const auto state=account.state();
        auto checked=accountText(account.snapshot,"checked");
        auto reason=accountText(account.snapshot,"message",260);
        if(state=="synced"&&!checked.empty()&&reason.empty())return L"最近成功同步  "+checked;
        if(!reason.empty())return reason;
        if(state=="syncing")return L"可以关闭窗口，继续打字。";
        if(state=="offline")return L"待同步资料已留在本机，联网后再核对。";
        if(state=="revoked")return L"本机已有资料仍保留，请重新登录并授权。";
        if(state=="expired")return L"本机资料仍保留，请重新登录。";
        if(state=="conflict")return L"请核对两个版本，处理前保留现有内容。";
        if(state=="recovery"||state=="paused")return L"恢复前保留已有资料，本机仍可正常输入。";
        if(state=="unconfigured")return L"正式账户服务尚未配置，暂时无法登录或上传。";
        if(state=="waiting")return L"请在浏览器完成本人验证后返回此窗口。";
        if(!checked.empty())return L"最近成功同步  "+checked;
        if(state=="local")return L"选择需要同步的资料，其余资料保留在本机。";
        return L"尚无成功同步记录。";
    }
    COLORREF accountAccent()const{
        const auto state=account.state();
        if(state=="synced")return dark?RGB(135,221,178):RGB(26,129,83);
        if(state=="offline"||state=="conflict"||state=="paused"||state=="recovery"||state=="expired"||state=="error")return palette.gold;
        return palette.blueText;
    }
    COLORREF accountCardColor()const{
        if(account.state()=="recovery"||account.state()=="conflict"||account.state()=="offline"||account.state()=="paused")
            return dark?RGB(64,52,35):RGB(255,243,220);
        return palette.pale;
    }
    Json accountDeviceRows()const{
        auto source=account.devices();Json rows=Json::array();
        if(source.is_array())for(bool revoked:{false,true})for(const auto &row:source)
            if(row.is_object()&&row.value("revoked",false)==revoked)rows.push_back(row);
        return rows;
    }
    int serverTop()const{return 187+formExtra()/5;}
    int serverEnd()const{return serverTop()+309;}
    void layoutAccount(){
        using zapaccountui::Page;
        const bool active=settingsPage==accountPage;
        accountCaption(accountFooter,accountFooterText());
        put(window,accountFooter,scale(12),height-scale(52),scale(174),scale(42));
        enable(window,accountFooter,!busy);
        if(!active){
            for(int id=accountPrimary;id<=accountEnd;++id)if(child(window,id))ShowWindow(child(window,id),SW_HIDE);
            for(auto key:{L"ZapIME.AccountPage",L"ZapIME.AccountStatus",L"ZapIME.AccountReady"})RemovePropW(window,key);
            return;
        }
        SetPropW(window,L"ZapIME.AccountPage",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(account.page)));
        SetPropW(window,L"ZapIME.AccountStatus",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(zapaccountui::statusCode(account.state()))));
        if(account.known&&!accountBusy)SetPropW(window,L"ZapIME.AccountReady",reinterpret_cast<HANDLE>(1));
        else RemovePropW(window,L"ZapIME.AccountReady");
        const bool usable=!accountBusy||accountPassive;
        std::array<bool,accountEnd-accountPrimary+1> shown{};
        auto item=[&](int id,const std::wstring &text,int x,int y,int w,int h,bool enabled=true,HFONT font=nullptr){
            shown[id-accountPrimary]=true;
            if(id!=accountRecoveryCode&&id!=accountCopyCode&&id!=accountServerAddress&&
               id!=accountUsername&&id!=accountPassword&&id!=accountEmail)accountCaption(id,text);
            put(window,id,x,scale(y),w,scale(h));enable(window,id,enabled);
            SendMessageW(child(window,id),WM_SETFONT,reinterpret_cast<WPARAM>(font?font:normal),FALSE);
        };
        auto action=[&](int id,const std::wstring &text,int x,int y,int w,bool enabled=true){
            item(id,text,x,y,scale(w),34,usable&&enabled);
        };
        auto note=[&](int y,int h=42,int reserve=14){item(accountMessage,accountNote(),left+scale(55),y,right-left-scale(55+reserve),h,true,detailFont);};
        auto back=[&](){action(accountBack,L"‹",left,22,34);};
        auto identity=[&](){
            auto name=accountText(account.snapshot,"displayName");
            item(accountName,name.empty()?accountText(account.snapshot,"account"):name,left+scale(59),75,right-left-scale(259),38,true,bold);
            if(account.modern())item(accountDisclosure,wide(account.server()),left+scale(59),108,right-left-scale(65),23,true,detailFont);
            action(accountLogout,L"退出登录",right-scale(98),77,98);
        };
        const bool formEnabled=usable&&!candidateWorking();
        const bool hasUser=GetWindowTextLengthW(child(window,accountUsername))>0;
        const bool hasPassword=GetWindowTextLengthW(child(window,accountPassword))>0;
        auto edit=[&](int id,int y,int reserve=0){
            item(id,L"",left+scale(12),y+7,right-left-scale(reserve+24),23,formEnabled,normal);
        };
        auto candidateFeedback=[&](int y){
            item(accountMessage,candidateNote(),left,y,right-left,62,true,detailFont);
        };
        switch(account.page){
        case Page::server:{
            const bool switching=account.signedIn()&&!account.server().empty();
            const int top=serverTop(),bottom=serverEnd(),x=left+scale(22),end=right-scale(22);
            if(switching)item(accountStatus,wide(account.server()),x,120,end-x-scale(140),28,true,normal);
            item(accountServerAddress,L"",x+scale(36),top+109,end-x-scale(181),23,formEnabled);
            item(accountDetect,candidateWorking()?L"检测中…":L"检测连接",end-scale(121),top+98,scale(121),44,
                formEnabled&&GetWindowTextLengthW(child(window,accountServerAddress))>0);
            item(accountMessage,candidateNote(),x,top+154,end-x,53,true,detailFont);
            if(switching)item(accountDisclosure,L"切换后需重新登录。原资料保留在本机，不会自动上传到新服务器。",x,top+203,end-x,39,true,detailFont);
            item(accountPrimary,switching?L"切换并登录":L"下一步",end-scale(138),bottom-59,scale(138),40,formEnabled&&candidateReady());
            if(switching||account.configuring())action(accountSecondary,L"取消",x,bottom-56,100);
            break;}
        case Page::nativeLogin:
        case Page::registration:{
            const int x=contentLeft(),end=contentRight(),width=end-x,y=formStart(),gap=formGap(),bottom=formBottom();
            const bool enabled=formEnabled&&!submitted;
            const bool reg=registration();
            if(registrationClosed()){
                item(accountPrimary,L"去登录",x,y+124,width,40,enabled,bold);
                item(accountSwitch,L"更换服务器",x,y+174,width,30,enabled);
                break;
            }
            if(authUnknown()){
                item(accountPrimary,L"去登录",x,y+160,width,42,enabled,bold);
                item(accountSecondary,L"返回注册",x,y+210,width,30,enabled);
                break;
            }
            item(accountSwitch,L"更换",right-scale(71),headingHeight()-17,scale(60),32,enabled);
            auto formEdit=[&](int id,int top,const wchar_t *cue,int reserve){
                item(id,L"",x+scale(12),top+32,width-scale(reserve+12),22,enabled);
                SendMessageW(child(window,id),EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(cue));
            };
            formEdit(accountUsername,y,reg?L"例如 lin_2026":L"用户名或已验证的邮箱",reg?40:12);
            formEdit(accountPassword,y+gap,reg?L"设置 12–128 个字符的密码":L"请输入登录密码",46);
            item(accountShowPassword,passwordShown?L"隐藏密码":L"显示密码",end-scale(40),y+gap+27,scale(34),31,enabled);
            if(reg){
                const int mail=y+gap*2;
                item(accountMailToggle,showMail()?L"⌄  邮箱（选填）":L"›  添加邮箱（选填）",x,mail,scale(167),25,enabled,detailFont);
                if(showMail())formEdit(accountEmail,mail,L"例如 name@example.com",12);
            }
            auto pending=reg?L"正在注册…":L"正在登录…";
            const int reserve=reg?scale(136):0;
            item(accountPrimary,submitted||candidateWorking()?pending:(reg?L"注册账户":L"登录"),
                 x+reserve,bottom,width-reserve,40,enabled&&authReady(),bold);
            if(reg)item(accountSecondary,L"返回登录",x,bottom,scale(122),40,enabled);
            else{
                item(accountRegister,L"没有账户？立即注册",x,bottom+44,scale(170),30,enabled,detailFont);
                item(accountForgot,L"忘记密码",end-scale(86),bottom+44,scale(86),30,enabled,detailFont);
            }
            break;}
        case Page::forgot:{
            item(accountStatus,wide(account.candidate()),left,78,right-left,30,true,bold);
            if(account.snapshot.value("mailEnabled",false)){
                edit(accountUsername,142);
                candidateFeedback(195);
                item(accountDisclosure,L"如果账号已绑定验证邮箱，将收到重置链接。",left,288,right-left,50,true,detailFont);
                action(accountPrimary,L"发送重置链接",right-scale(158),477,158,formEnabled&&hasUser);
            }else item(accountMessage,L"服务器未配置邮件，请联系管理员协助重置密码。",left,145,right-left,70,true,detailFont);
            action(accountSecondary,L"返回登录",left,477,116,formEnabled);
            break;}
        case Page::consent:{
            const int bottom=footerTop();
            action(accountDevices,L"设备管理",right-scale(104),19,104);
            action(accountAll,account.selectionCount()==4?L"取消全选":L"全选",right-scale(90),profileBottom()+5,90);
            for(int i=0;i<4;++i){
                item(scopeId(i),zapaccountui::scopeNames[i],left+scale(5),scopeTop()+i*scopePitch()+1,
                     right-left-scale(10),scopePitch()-2,usable);
                InvalidateRect(child(window,scopeId(i)),nullptr,FALSE);
            }
            item(accountDisclosure,L"仅同步所选的已有和新增资料。授权管理员可查看同步内容。",
                 left+scale(6),scopeEnd()+14,right-left-scale(12),44,true,detailFont);
            item(accountPrimary,L"开启同步",right-scale(138),bottom,scale(138),40,usable&&account.anySelected(),bold);
            item(accountSecondary,L"暂不开启",right-scale(270),bottom,scale(120),40,usable);
            break;}
        case Page::switchPending:{
            item(accountStatus,wide(account.server()),left,92,right-left,30,true,bold);
            item(accountMessage,account.pending()?L"原服务器还有 "+std::to_wstring(account.pending())+L" 项资料尚未确认。":L"旧服务器的待发资料已确认。",left,156,right-left,60,true,bold);
            item(accountDisclosure,L"先同步到原服务器，或者保留在原账号的本机资料中。切换后只有原账号可以继续同步这些记录。",left,223,right-left,78,true,detailFont);
            action(accountPreserve,L"保留在本机，继续切换",left,371,206,account.state()!="syncing");
            action(accountPrimary,account.pending()?L"先同步":L"继续切换",right-scale(140),477,140,account.state()!="syncing");
            action(accountSecondary,L"取消切换",left,477,116);
            break;}
        case Page::password:{
            const int x=contentLeft()+scale(16),end=contentRight()-scale(16),y=130+formExtra()/2;
            const bool revoke=authRequest&&authRequest->value("op","")=="revoke";
            item(accountStatus,wide(account.server()),x,y+23,end-x,30,true,bold);
            item(accountMessage,revoke?L"请输入当前账户密码，验证后撤销目标设备的授权。":L"请输入当前账户密码，确认所选的同步范围。",x,y+65,end-x,45,true,detailFont);
            item(accountPassword,L"",x+scale(12),y+124,end-x-scale(96),23,usable);
            action(accountShowPassword,passwordShown?L"隐藏":L"显示",end-scale(61),y+118,61);
            action(accountPrimary,revoke?L"验证并撤销":L"验证并继续",end-scale(147),y+195,147,hasPassword);
            action(accountSecondary,L"取消",end-scale(260),y+195,100);
            break;}
        case Page::login:{
            const bool configured=account.known&&account.state()!="unconfigured";
            item(accountStatus,accountStatusText(),left+scale(17),145,right-left-scale(34),28,true,bold);
            for(size_t i=0;i<3;++i)
                action(accountScope0+static_cast<int>(i),(account.selection[i]?L"☑  ":L"☐  ")+std::wstring(zapaccountui::scopeNames[i]),
                    left,230+static_cast<int>(i)*48,178,configured);
            item(accountDisclosure,L"资料由服务器托管，授权管理员可查看同步内容，操作会留痕。",left,378,right-left,40,true,detailFont);
            const auto state=account.state();
            if(state=="unconfigured"||state=="expired"||state=="revoked"||state=="error"||state=="offline"||
                !accountText(account.snapshot,"message").empty())
                item(accountMessage,accountNote(),left+scale(5),420,right-left-scale(10),46,true,detailFont);
            action(accountPrimary,L"登录并开启同步",left,477,170,configured&&account.any());
            action(accountSecondary,configured?L"仅登录":L"重新读取",left+scale(183),477,108,account.known);
            action(accountSwitch,L"自定义服务器",right-scale(130),477,130,account.known);
            break;}
        case Page::waiting:
            item(accountStatus,accountStatusText(),left+scale(55),95,right-left-scale(69),32,true,bold);
            note(136,75);
            action(accountPrimary,L"重新打开浏览器",left,240,170);
            action(accountSecondary,L"取消",left+scale(186),240,98);
            break;
        case Page::home:{
            const auto state=account.state();
            const int y=scopeEnd()+9,foot=footerTop();
            action(accountDevices,L"设备管理",right-scale(104),19,104);
            action(accountCenter,L"用户中心",right-scale(214),19,100);
            for(int i=0;i<(account.native()?4:3);++i){
                action(scopeId(i),account.enabled(i)?L"开启":L"关闭",right-scale(72),
                       scopeTop()+i*scopePitch()+(scopePitch()-34)/2,64,!account.firstSync());
                InvalidateRect(child(window,scopeId(i)),nullptr,FALSE);
            }
            item(accountStatus,accountStatusText(),left+scale(15),y+3,right-left-scale(160),27,true,bold);
            if(state=="syncing"){
                const int total=std::max(0,account.snapshot.value("total",0));
                const int done=std::clamp(account.snapshot.value("done",0),0,total);
                item(accountProgress,total?std::to_wstring(done)+L" / "+std::to_wstring(total)+L" 条":L"正在核对",
                     right-scale(149),y+3,scale(138),27,true,bold);
            }else{
                auto title=state=="recovery"||state=="paused"?L"继续恢复":state=="conflict"?L"查看冲突":
                           account.firstSync()?L"选择同步内容":L"立即同步";
                action(accountPrimary,title,right-scale(140),y+16,128,account.firstSync()||account.any()||
                       state=="recovery"||state=="paused"||state=="conflict");
                item(accountMessage,accountNote(),left+scale(15),y+30,right-left-scale(163),39,true,detailFont);
            }
            action(accountSwitch,L"切换服务器",left,foot,112);
            if(!account.copies().empty())action(accountCopies,L"冲突副本补码",left+scale(121),foot,130);
            action(accountLogout,L"退出登录",right-scale(104),foot,104);
            break;}
        case Page::devices:{
            auto rows=accountDeviceRows();
            bool first=account.firstSync();
            if(first)rows=Json::array();
            action(accountBack,first?L"返回选择内容":L"返回同步管理",right-scale(130),19,130);
            if(!first)action(accountRefresh,L"刷新",right-scale(78),profileBottom()+5,78);
            if(devicePage*4>=rows.size())devicePage=rows.empty()?0:(rows.size()-1)/4;
            for(size_t i=0;i<4&&devicePage*4+i<rows.size();++i){
                const auto &row=rows[devicePage*4+i];
                const int y=scopeTop()+static_cast<int>(i)*devicePitch()+(devicePitch()-52)/2;
                auto name=accountText(row,"name");if(name.empty())name=L"设备";
                if(row.value("self",false))name+=L"  ·  本机";
                if(row.value("owner",false))name+=L"  ·  所有者";
                item(accountRowName+static_cast<int>(i),name,left+scale(62),y,right-left-scale(202),26,true,bold);
                auto detail=accountText(row,"expires");
                item(accountRowInfo+static_cast<int>(i),row.value("revoked",false)?L"已撤销":detail.empty()?L"已授权":L"有效期至 "+detail,left+scale(62),y+26,right-left-scale(202),24,true,detailFont);
                if(!row.value("self",false)&&!row.value("revoked",false)&&!row.value("owner",false))
                    action(accountRevoke+static_cast<int>(i),L"撤销授权",right-scale(120),y+9,106);
            }
            if(first)action(accountSecondary,L"选择同步内容",(left+right-scale(160))/2,scopeTop()+154,160);
            if(rows.size()>4){
                action(accountPrevious,L"上一页",right-scale(176),footerTop()-49,82,devicePage>0);
                action(accountNext,L"下一页",right-scale(82),footerTop()-49,82,(devicePage+1)*4<rows.size());
            }
            if(account.state()=="error"||account.state()=="offline")
                item(accountMessage,accountNote(),left,footerTop(),right-left,44,true,detailFont);
            break;}
        case Page::conflict:{
            back();auto conflict=account.conflict();
            if(!conflict.is_object())break;
            item(accountStatus,L"同一条资料有两处修改",left+scale(55),89,right-left-scale(69),30,true,bold);
            item(accountMessage,accountNote(),left+scale(55),121,right-left-scale(69),30,true,detailFont);
            const int middle=left+(right-left)/2;
            auto remote=accountText(conflict,"device");if(remote.empty())remote=L"远端设备";
            action(accountLocal,(account.choice=="local"?L"◉  ":L"○  ")+std::wstring(L"这台电脑"),left+scale(10),213,135);
            action(accountRemote,(account.choice=="remote"?L"◉  ":L"○  ")+remote.substr(0,12),middle+scale(14),213,155);
            item(accountLocalText,conflict.value("localDeleted",false)?L"（已删除）":accountText(conflict,"local",maxClipboard),left+scale(12),277,middle-left-scale(24),94);
            item(accountRemoteText,conflict.value("remoteDeleted",false)?L"（已删除）":accountText(conflict,"remote",maxClipboard),middle+scale(14),277,right-middle-scale(26),94);
            action(accountBoth,(account.choice=="both"?L"◉  ":L"○  ")+std::wstring(L"两个版本都保留"),left,394,177,account.keepBoth());
            action(accountSecondary,L"稍后处理",right-scale(228),477,106);
            action(accountPrimary,L"确认保留",right-scale(108),477,108,!account.resolution().is_null());
            break;}
        case Page::recovery:
            identity();
            item(accountStatus,L"需要恢复原密钥",left+scale(55),144,right-left-scale(69),34,true,bold);
            note(180);
            item(accountFileName,recoveryFile.empty()?L"未选择文件":std::filesystem::path(recoveryFile).filename().wstring().substr(0,160),
                left+scale(97),261,right-left-scale(224),36,true,detailFont);
            action(accountChooseFile,L"选择文件",right-scale(110),261,110);
            item(accountRecoveryCode,L"",left+scale(99),327,right-left-scale(184),28,usable);
            action(accountShowCode,recoveryShown?L"隐藏":L"显示",right-scale(70),323,70);
            action(accountSecondary,L"稍后恢复",right-scale(272),477,116);
            action(accountPrimary,L"恢复并继续同步",right-scale(145),477,145,!recoveryFile.empty()&&GetWindowTextLengthW(child(window,accountRecoveryCode))>0);
            break;
        case Page::copies:{
            back();const auto rows=account.copies();
            if(rows.empty()){item(accountStatus,L"暂无待补码的副本",left,93,right-left,40);break;}
            if(copyPage>=rows.size())copyPage=0;
            copySelection=rows[copyPage].value("id","");
            item(accountCopyText,accountText(rows[copyPage],"text",maxClipboard),left+scale(12),135,right-left-scale(24),142);
            item(accountCopyCode,L"",left+scale(12),329,right-left-scale(24),29,usable);
            if(rows.size()>1){action(accountPrevious,L"上一条",left,402,84,copyPage>0);action(accountNext,L"下一条",left+scale(94),402,84,copyPage+1<rows.size());}
            action(accountPrimary,L"保存快捷码",right-scale(116),477,116,GetWindowTextLengthW(child(window,accountCopyCode))>0);
            item(accountMessage,accountNote(),left,448,right-left-scale(128),43,true,detailFont);
            break;}
        }
        for(int id=accountPrimary;id<=accountEnd;++id)if(!shown[id-accountPrimary]&&child(window,id))ShowWindow(child(window,id),SW_HIDE);
    }
    void createSettings(){
        INITCOMMONCONTROLSEX common{sizeof(common),ICC_BAR_CLASSES};
        if(!InitCommonControlsEx(&common))throw std::runtime_error("settings controls");
        for(int i=0;i<settingsCount;++i)button(window,settingsNav+i,settingsTitles[i]);
        static const std::pair<int,const wchar_t*> buttons[]={
            {settingsAction,L"恢复默认"},{settingsRetry,L"重试"},
            {320,L"中文"},{321,L"英文"},{322,L"中文标点"},{323,L"英文标点"},
            {324,L"开启"},{325,L"开启"},{326,L"关闭　›"},
            {330,L"跟随系统"},{331,L"浅色"},{332,L"深色"},
            {335,L"−"},{336,L"＋"},{337,L"横排"},{338,L"竖排"},
            {339,L"⌄"},{340,L"⌃"},{350,L""},{351,L""},{352,L""},
            {360,L"开启"},{361,L"去管理　›"},{362,L"去管理　›"},
            {updateAction,L"检查更新"},{updateAutomatic,L"关闭"},{updateDownload,L"关闭"},
            {updateManage,L"版本管理　›"},{updateBack,L"‹"},{updateUninstall,L"卸载"},
            {updatePrevious,L"上一页"},{updateNext,L"下一页"}
        };
        for(auto [id,labelText]:buttons)button(window,id,labelText);
        auto slider=control(window,TRACKBAR_CLASSW,333,L"候选字号",WS_TABSTOP|TBS_NOTICKS);
        SendMessageW(slider,TBM_SETRANGE,TRUE,MAKELPARAM(14,32));
        input(window,334,L"20",2);
        for(int id:{settingsStatus,341,370,371,372,373,374}){
            auto style=id==374?SS_LEFT|SS_NOPREFIX:SS_LEFT|SS_CENTERIMAGE|SS_NOPREFIX|SS_ENDELLIPSIS;
            control(window,L"STATIC",id,L"",style);
        }
        for(int id:{updateTitle,updateDetail,updateInstalled,updateRunning,updateChecked,
                    updateHistory0,updateHistory1,updateProgress,updateHistoryResult0,updateHistoryResult1}){
            const bool alignRight=id==updateInstalled||id==updateRunning||id==updateHistoryResult0||id==updateHistoryResult1;
            DWORD style=(alignRight?SS_RIGHT:SS_LEFT)|SS_NOPREFIX;
            style|=id==updateDetail?0:SS_CENTERIMAGE|SS_ENDELLIPSIS;
            control(window,L"STATIC",id,L"",style);
        }
    }
    std::string updateStatus()const{
        return updateKnown?updateInfo.value("status","unknown"):"reading";
    }
    bool updateWorking()const{
        auto state=updateStatus();
        return state=="checking"||state=="downloading"||state=="verifying"||state=="recovering";
    }
    bool updateUsable()const{return updateKnown&&updateStatus()!="unavailable";}
    bool updatePending()const{return GetTickCount64()<updatePendingUntil;}
    static int updateStatusCode(const std::string &state){
        // Accessible native controls also expose the current state text.
        static const char *values[]={"reading","unconfigured","idle","checking","latest",
            "available","downloading","verifying","ready","current","reopen","recovered",
            "failed","invalid","offline","storage","incompatible","unknown","unavailable","recovering"};
        for(size_t i=0;i<std::size(values);++i)if(state==values[i])return static_cast<int>(i)+1;
        return 18;
    }
    std::wstring updateField(const char *name,const wchar_t *fallback=L"未知")const{
        auto value=field(updateInfo,name);
        return value.empty()?fallback:oneLine(value).substr(0,180);
    }
    std::pair<std::wstring,std::wstring> updateTexts()const{
        auto state=updateStatus();
        if(state=="reading")return {L"正在读取更新信息…",L"正在核对本机状态。"};
        if(state=="unavailable")return {L"更新组件不可用",L"请使用完整安装包安装闪电输入法。"};
        if(state=="unconfigured")return {L"更新源尚未配置",L"正式更新地址和验签公钥配置后才能检查更新。仍可管理本机版本。"};
        if(state=="checking")return {L"正在检查更新…",L"你可以关闭此窗口，继续使用当前版本。"};
        if(state=="latest")return {L"已是最新版",L"可以手动检查是否有新版本。"};
        if(state=="available")return {L"可用版本 "+updateField("target"),L"点击下载即可在后台准备新版。也可以稍后下载。"};
        if(state=="downloading")return {L"正在下载 "+updateField("target"),L"下载完成后自动验证签名。"};
        if(state=="verifying")return {L"正在验证更新",L"验证签名和文件完整性，完成后再准备新版。"};
        if(state=="ready")return {L"新版已就绪",L"签名验证通过。完成组字后切到其他输入法，再切回闪电。"};
        if(state=="current")return {L"当前应用已使用新版",L"已经核对当前应用运行的版本。"};
        if(state=="reopen")return {L"请重新打开当前应用",L"先保存工作，再完整退出并重新打开受影响的应用。"};
        if(state=="recovered")return {L"已自动恢复到 "+updateField("running"),L"新版启动失败，已核对当前应用恢复到可用版本。"};
        if(state=="failed")return {L"未能恢复输入服务",L"请先切换到其他输入法，再重试恢复或重新运行安装程序。"};
        if(state=="invalid")return {L"无法验证更新包",L"签名或文件完整性验证失败，已停止安装。"};
        if(state=="offline")return {L"暂时无法检查或下载",L"检查网络连接后重试。现有版本保持不变。"};
        if(state=="storage")return {L"更新未能保存",L"请检查磁盘空间及写入权限，然后重试。"};
        if(state=="incompatible")return {L"需要新的安装程序",L"接入组件存在变更，请使用新版完整安装包。"};
        if(state=="recovering")return {L"正在恢复输入服务",L"正在核对上一个可用版本，尚未确认恢复成功。"};
        if(state=="idle")return {L"检查更新",L"可手动检查，也可以启用自动更新。"};
        return {L"暂未取得完整版本信息",L"回到原应用重新打开管理页，才能核对实际运行版本。"};
    }
    std::string primaryUpdateCommand()const{
        auto state=updateStatus();
        if(state=="available"||state=="invalid")return "download";
        if(state=="failed")return "recover";
        if(state=="incompatible"||!updateInfo.value("configured",false))return {};
        return "check";
    }
    bool updateReread()const{
        const auto state=updateStatus();
        return !updateKnown||((state=="unknown"||state=="storage")&&!updateInfo.value("configured",false));
    }
    void layoutUpdate(){
        if(settingsPage!=updatePage){
            for(int id=updateAction;id<=updateEnd;++id)ShowWindow(child(window,id),SW_HIDE);
            RemovePropW(window,L"ZapIME.UpdatePage");
            RemovePropW(window,L"ZapIME.UpdateReady");
            RemovePropW(window,L"ZapIME.UpdateStatus");
            return;
        }
        auto state=updateStatus();
        bool working=updateWorking();
        bool canCommand=updateUsable()&&!busy&&!updatePending();
        updateLayoutPending=updatePending();
        std::array<bool,updateEnd-updateAction+1> shown{};
        auto setProp=[&](const wchar_t *key,int n){
            SetPropW(window,key,reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(n)));
        };
        setProp(L"ZapIME.UpdatePage",versionManagement?2:1);
        setProp(L"ZapIME.UpdateStatus",updateStatusCode(state));
        if(updateKnown)setProp(L"ZapIME.UpdateReady",1);
        else RemovePropW(window,L"ZapIME.UpdateReady");
        auto buttonAt=[&](int id,const wchar_t *s,int x,int y,int w,bool usable){
            shown[id-updateAction]=true;
            caption(window,id,s);put(window,id,x,scale(y),scale(w),scale(34));enable(window,id,usable);
        };
        auto staticAt=[&](int id,const std::wstring &s,int x,int y,int w,int h,HFONT font){
            shown[id-updateAction]=true;
            caption(window,id,s.c_str());put(window,id,x,scale(y),w,scale(h));
            SendMessageW(child(window,id),WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
        };
        auto hideOther=[&]{
            for(int id=updateAction;id<=updateEnd;++id)
                if(!shown[id-updateAction])ShowWindow(child(window,id),SW_HIDE);
        };
        if(versionManagement)buttonAt(updateBack,L"‹",left,22,34,!busy);
        const auto command=primaryUpdateCommand();
        std::wstring action=command=="download"?(state=="invalid"?L"重新下载":L"立即下载"):
            command=="recover"?L"重试恢复":state=="recovered"?L"重新检查":L"检查更新";
        const bool reread=updateReread();
        if(reread)action=L"重新读取";
        buttonAt(updateAction,action.c_str(),right-scale(108),22,108,
            !busy&&((canCommand&&!working&&!command.empty())||reread));
        auto texts=updateTexts();
        staticAt(updateTitle,texts.first,left+scale(54),90,right-left-scale(68),34,bold);
        const bool showProgress=state=="downloading"||state=="verifying";
        if(showProgress){
            const int percent=std::clamp(updateInfo.value("progress",0),0,100);
            staticAt(updateProgress,std::to_wstring(percent)+L"%",right-scale(63),131,scale(52),26,detailFont);
        }
        staticAt(updateDetail,texts.second,left+scale(54),showProgress?153:129,right-left-scale(68),showProgress?27:52,detailFont);
        staticAt(updateInstalled,updateField("installed"),right-scale(205),198,scale(205),32,normal);
        staticAt(updateRunning,updateField("running"),right-scale(205),251,scale(205),32,normal);
        auto checked=updateCommandError?std::wstring(L"操作暂未启动，请重试。"):updateField("checked",L"尚未检查更新");
        if(!updateCommandError&&checked!=L"尚未检查更新")checked=L"最近检查  "+checked;
        caption(window,updateChecked,checked.c_str());
        SendMessageW(child(window,updateChecked),WM_SETFONT,reinterpret_cast<WPARAM>(detailFont),FALSE);
        shown[updateChecked-updateAction]=true;
        put(window,updateChecked,left,height-scale(43),right-left,scale(31));
        if(!versionManagement){
            bool automatic=updateInfo.value("automatic",false), download=updateInfo.value("download",false);
            buttonAt(updateAutomatic,automatic?L"开启":L"关闭",right-scale(72),350,72,canCommand);
            buttonAt(updateDownload,download?L"开启":L"关闭",right-scale(72),407,72,canCommand&&automatic);
            buttonAt(updateManage,L"版本管理　›",right-scale(142),457,142,!busy);
            hideOther();
            return;
        }
        const Json history=updateInfo.value("history",Json::array());
        const size_t length=history.is_array()?history.size():0;
        if(!length)historyPage=0;
        else if(historyPage*2>=length)historyPage=(length-1)/2;
        for(size_t i=0;i<2;++i){
            auto index=historyPage*2+i;
            if(index<length){
                auto &item=history[index];
                const int rowY=341+static_cast<int>(i)*36;
                staticAt(updateHistory0+static_cast<int>(i),oneLine(field(item,"version")).substr(0,180),
                         left,rowY,(right-left)*40/100,32,normal);
                staticAt(updateHistoryResult0+static_cast<int>(i),oneLine(field(item,"result")).substr(0,180),
                         left+(right-left)*42/100,rowY,(right-left)*58/100,32,normal);
            }else if(!length&&!i){
                auto note=!updateKnown?L"正在读取…":state=="storage"?L"更新记录暂不可用，请重新读取。":L"暂无更新记录";
                staticAt(updateHistory0,note,left,341,right-left,32,detailFont);
            }
        }
        if(length>2){
            buttonAt(updatePrevious,L"上一页",right-scale(166),410,80,!busy&&historyPage>0);
            buttonAt(updateNext,L"下一页",right-scale(80),410,80,!busy&&(historyPage+1)*2<length);
        }
        buttonAt(updateUninstall,L"卸载",right-scale(96),451,96,canCommand&&!working);
        hideOther();
    }
    void renderStatus(bool show){
        const auto stateText=settingsBusy
            ?(settingsWriting?L"正在保存…":L"正在读取…")
            :settingsNotice;
        caption(window,settingsStatus,stateText.c_str());
        put(window,settingsStatus,left+scale(10),height-scale(42),right-left-scale(118),scale(31),
            show&&!stateText.empty());
        caption(window,settingsRetry,retryDraft?L"重试":L"重新加载");
        put(window,settingsRetry,right-scale(99),height-scale(43),scale(99),scale(33),
            show&&settingsRetryable&&!settingsBusy);
    }
    void layoutSettings(){
        std::array<bool,65> shown{};
        auto hideOther=[&]{
            for(int id=settingsAction;id<=374;++id){
                if(auto item=child(window,id)){
                    if(!shown[id-settingsAction])ShowWindow(item,SW_HIDE);
                    else if(id>=320&&id<=360)InvalidateRect(item,nullptr,FALSE);
                }
            }
        };
        layoutUpdate();
        layoutAccount();
        if(settingsPage<0){
            hideOther();
            RemovePropW(window,L"ZapIME.SettingsPage");
            RemovePropW(window,L"ZapIME.SettingsReady");
            RemovePropW(window,L"ZapIME.VersionState");
            return;
        }
        SetPropW(window,L"ZapIME.SettingsPage",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(settingsPage+1)));
        bool available=settingsPage==accountPage?account.known:settingsPage==updatePage?updateKnown:settingsKnown&&!settingsBusy;
        if(available)SetPropW(window,L"ZapIME.SettingsReady",reinterpret_cast<HANDLE>(1));
        else RemovePropW(window,L"ZapIME.SettingsReady");
        if(settingsPage!=4)RemovePropW(window,L"ZapIME.VersionState");
        if(settingsPage==updatePage||settingsPage==accountPage){hideOther();return;}
        auto place=[&](int id,int fromRight,int y,int width,bool usable=true){
            shown[id-settingsAction]=true;
            put(window,id,right-scale(fromRight),scale(y),scale(width),scale(34));
            enable(window,id,usable);
        };
        if(settingsPage<3||settingsPage==4){
            caption(window,settingsAction,settingsPage==4?L"重新读取":L"恢复默认");
            place(settingsAction,104,22,104,settingsPage==4?!settingsBusy:available);
        }
        switch(settingsPage){
        case 0:
            place(320,218,112,103,available);place(321,104,112,104,available);
            place(322,218,176,103,available);place(323,104,176,104,available);
            caption(window,324,settings.mixed?L"开启":L"关闭");
            caption(window,325,settings.correction?L"开启":L"关闭");
            place(324,72,312,72,available);place(325,72,376,72,available);
            {
                int groups=0;
                for(int bit=0;bit<6;++bit)if(settings.fuzzy&(1<<bit))++groups;
                caption(window,326,groups?(L"已启用 "+std::to_wstring(groups)+L" 组　›").c_str():L"关闭　›");
                place(326,154,440,154,available);
            }
            break;
        case 1:
            place(330,243,280,81,available);place(331,160,280,78,available);place(332,78,280,78,available);
            place(333,233,337,156,available);place(334,61,337,61,available);
            if(!fontDragging){
                SendMessageW(child(window,333),TBM_SETPOS,TRUE,settings.font);
                caption(window,334,std::to_wstring(settings.font).c_str());
            }
            place(335,143,394,42,available&&settings.count>3);place(336,43,394,43,available&&settings.count<9);
            caption(window,341,std::to_wstring(settings.count).c_str());place(341,83,394,42);
            place(337,180,451,87,available);place(338,87,451,87,available);
            if(!settings.vertical){
                place(340,87,88,34,available&&demoExpanded);
                place(339,48,88,34,available&&!demoExpanded);
            }
            break;
        case 2:
            caption(window,350,settings.shift==1?L"左 Shift　›":settings.shift==2?L"右 Shift　›":L"Shift　›");
            caption(window,351,(zapset::keyName(settings.marks)+L"　›").c_str());
            caption(window,352,(zapset::keyName(settings.clip)+L"　›").c_str());
            place(350,208,112,208,available);place(351,208,218,208,available);place(352,208,438,208,available);
            break;
        case 3:
            caption(window,360,settings.learning?L"开启":L"关闭");
            place(360,72,112,72,available);place(361,104,240,104,!settingsBusy);
            place(362,104,430,104,!settingsBusy);
            break;
        case 4:{
            const char *keys[]={"installed","loaded","service","signature","advice"};
            for(int index=0;index<5;++index){
                auto value=field(versions,keys[index]);
                if(index==2){
                    auto protocol=field(versions,"protocol");
                    if(!protocol.empty()&&protocol!=L"未知"&&protocol!=L"—")value+=L"　·　"+protocol;
                }
                caption(window,370+index,value.empty()?L"未知":value.c_str());
            }
            for(int i=0;i<3;++i)place(370+i,241,200+62*i,241);
            shown[373-settingsAction]=shown[374-settingsAction]=true;
            put(window,373,left+scale(64),scale(105),right-left-scale(64),scale(28));
            put(window,374,left+scale(12),scale(416),right-left-scale(24),scale(57));
            auto state=versions.value("state","");
            int n=state=="match"?1:state=="reopen"?2:state=="switch"?3:4;
            SetPropW(window,L"ZapIME.VersionState",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(n)));
            break;
        }
        }
        shown[settingsStatus-settingsAction]=shown[settingsRetry-settingsAction]=true;
        hideOther();
        renderStatus(true);
    }
    bool picked(int id)const{
        switch(id){
        case 320:return !settings.english;
        case 321:return settings.english;
        case 322:return settings.chineseMarks;
        case 323:return !settings.chineseMarks;
        case 324:return settings.mixed;
        case 325:return settings.correction;
        case 330:case 331:case 332:return settings.theme==id-330;
        case 337:return !settings.vertical;
        case 338:return settings.vertical;
        case 360:return settings.learning;
        default:return false;
        }
    }
    void beginSettings(Task task,std::function<Json()> work){
        settingsBusy=true;
        settingsWriting=task==Task::settingsSave;
        settingsNotice.clear();settingsRetryable=false;
        send(task,std::move(work));
    }
    void readSettings(){
        if(busy)return;
        bool shortcuts=settingsPage==2;
        beginSettings(Task::settingsRead,[shortcuts]{
            auto result=zapset::load();
            if(shortcuts)try{result["historyKey"]=zapjournal::readPolicy().key;}catch(...){}
            return result;
        });
    }
    void readAbout(){
        if(busy)return;
        versions=Json::object();
        beginSettings(Task::about,[info=sessionInfo]{return zapset::about(info);});
    }
    void readUpdates(bool passive=false){
        if(busy||settingsPage!=updatePage)return;
        updatePassive=passive;
        auto read=[info=sessionInfo]{return zapupdate::read(info);};
        if(passive){
            // Keep the old page visible while a worker reads the small state file.
            busy=true;
            worker->start(Task::updateRead,std::move(read));
        }else send(Task::updateRead,std::move(read));
    }
    void launchUpdate(const std::string &command){
        if(busy||!updateUsable()||updatePending()||command.empty())return;
        updateCommandError=false;
        updatePassive=false;
        send(Task::updateCommand,[command,info=sessionInfo]{
            bool launched=zapupdate::launch(command);
            if(launched&&command=="uninstall")return Json{{"close",true}};
            return Json{{"started",launched},{"snapshot",zapupdate::read(info)}};
        });
    }
    void completeUpdate(Task task,const Json &reply){
        if(task==Task::updateCommand&&reply.value("close",false)){
            PostMessageW(window,WM_CLOSE,0,0);return;
        }
        auto snapshot=reply;
        const auto previousInfo=updateInfo;
        const bool previouslyKnown=updateKnown;
        if(task==Task::updateCommand){
            updateCommandError=!reply.value("started",false);
            if(!updateCommandError)updatePendingUntil=GetTickCount64()+1200;
            snapshot=reply.value("snapshot",Json::object());
        }
        if(!snapshot.is_object()||snapshot.contains("error")||!snapshot.contains("status")){
            updateKnown=false;
            updateInfo=Json::object();
        }else{
            updateInfo=std::move(snapshot);
            updateKnown=true;
        }
        if(!updatePassive||task==Task::updateCommand||previouslyKnown!=updateKnown||previousInfo!=updateInfo||
           updateLayoutPending!=updatePending())layout();
        if(deferredUpdateClick){
            auto id=deferredUpdateClick;deferredUpdateClick=0;
            auto control=child(window,id);
            if(control&&IsWindowEnabled(control)&&IsWindowVisible(control))
                PostMessageW(window,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(control));
        }
    }
    void accountRequest(Json request,bool passive=false){
        auto clearSecrets=[](Json &value){
            for(const char *key:{"code","password"})if(value.contains(key)&&value[key].is_string()){
                auto &secret=value[key].get_ref<std::string&>();
                if(!secret.empty())SecureZeroMemory(secret.data(),secret.size());
            }
        };
        const auto op=request.value("op","");
        const bool candidateOperation=op=="detect"||op=="discard"||op=="nativeLogin"||
            op=="nativeRegister"||op=="forgot"||op=="status"||op=="cancel"||op=="reopen";
        if(!candidateOperation&&account.modern()&&!request.contains("activeServer")&&
            !account.server().empty()&&!account.snapshot.value("account","").empty()){
            request["activeServer"]=account.server();
            request["activeAccount"]=account.snapshot.value("account","");
        }
        if(!accountWorker){clearSecrets(request);return;}
        if(accountBusy){
            if(!passive&&accountPassive&&!deferredAccount)deferredAccount=std::move(request);
            else clearSecrets(request);
            return;
        }
        accountBusy=true;accountPassive=passive;
        const auto task=request.value("op","")=="status"?Task::accountRead:Task::accountCommand;
        accountWorker->start(task,[request=std::move(request),clearSecrets]() mutable{
            struct EraseCode {
                Json &request;
                decltype(clearSecrets) erase;
                ~EraseCode(){erase(request);}
            } erase{request,clearSecrets};
            return zapaccount::invoke(std::move(request));
        });
        if(!passive)layout();
    }
    bool accountScopeUnchanged(const Json &basis)const{
        if(basis.value("account","")!=account.snapshot.value("account","")||
           basis.value("server","")!=account.snapshot.value("server",""))return false;
        for(auto key:zapaccountui::scopes)
            if(basis.value(key,false)!=account.snapshot.value(key,false))return false;
        return true;
    }
    void completeAccount(){
        auto result=accountWorker->take();if(!result)return;
        const auto priorPage=account.page;
        const bool passive=accountPassive;
        const auto priorSnapshot=account.snapshot;
        const auto priorCandidate=account.candidateState();
        const bool priorKnown=account.known;
        accountBusy=false;accountPassive=false;
        account.read(std::move(result->value));
        if(settingsPage<0&&!dialog&&!busy&&!libraryProfile.empty()&&libraryProfile!=database()){
            records=Json::array();ready=false;
            refresh();
        }
        if(detectDraft&&account.page==zapaccountui::Page::server&&account.detected()&&
           priorCandidate!=account.candidateState())showServerDraft(wide(account.candidate()));
        if(account.page==zapaccountui::Page::server&&priorPage!=account.page&&!account.configuring())
            showServerDraft(wide(account.server()));
        int formFocus=0;
        if(submitted&&!candidateWorking()&&!deferredAccount){
            submitted=false;
            if(registration()&&account.candidateState()=="registered"){
                account.page=zapaccountui::Page::nativeLogin;
                resetForm();clearPassword();formIssue="success";formFocus=accountPassword;
            }else if(authForm()){
                clearPassword();
                formIssue=account.snapshot.value("candidateIssue","");
                if(formIssue.empty())formIssue=registration()&&account.state()=="error"?"unknown":"notice";
                formNotice=candidateNote();
                if(formIssue=="email")mailExpanded=true;
                formFocus=authUnknown()?accountPrimary:formIssue=="username"?accountUsername:
                    formIssue=="email"?accountEmail:accountPassword;
            }else resetForm();
        }
        if(priorPage!=account.page&&priorPage!=zapaccountui::Page::consent)clearPassword();
        if(account.page!=zapaccountui::Page::password)authRequest.reset();
        if(account.page==zapaccountui::Page::copies&&priorPage==zapaccountui::Page::copies){
            const auto rows=account.copies();size_t index=0;
            while(index<rows.size()&&rows[index].value("id","")!=copySelection)++index;
            if(index<rows.size())copyPage=index;
            else{copyPage=0;copySelection.clear();SetWindowTextW(child(window,accountCopyCode),L"");}
        }
        if(account.page!=zapaccountui::Page::recovery&&priorPage==zapaccountui::Page::recovery)clearRecovery();
        if(account.page!=zapaccountui::Page::copies&&priorPage==zapaccountui::Page::copies){
            copySelection.clear();SetWindowTextW(child(window,accountCopyCode),L"");
        }
        if(deferredAccount){
            auto request=std::move(*deferredAccount);deferredAccount.reset();
            const auto op=request.value("op","");
            if((op=="scopes"||op=="revoke")&&(!accountScopeUnchanged(priorSnapshot)||!revocable(request))){
                if(request.contains("password")&&request["password"].is_string()){
                    auto &secret=request["password"].get_ref<std::string&>();
                    if(!secret.empty())SecureZeroMemory(secret.data(),secret.size());
                }
                account.snapshot["message"]="同步范围已更新，请重新选择。";layout();
            }else if(op=="recover"&&account.page!=zapaccountui::Page::recovery){
                auto &code=request.at("code").get_ref<std::string&>();
                if(!code.empty())SecureZeroMemory(code.data(),code.size());
                layout();
            }else accountRequest(std::move(request));
        }
        else if(closeAfterDiscard&&account.candidateState()=="idle"){
            closeAfterDiscard=false;DestroyWindow(window);
        }
        else if(!passive||formFocus||(settingsPage==accountPage&&!GetPropW(window,L"ZapIME.AccountReady"))||priorKnown!=account.known||priorPage!=account.page||priorSnapshot!=account.snapshot)layout();
        if(formFocus&&settingsPage==accountPage&&IsWindowVisible(child(window,formFocus)))
            SetFocus(child(window,formFocus));
    }
    void openAccount(){
        if(busy||dialog)return;
        journalNav=0;settingsPage=accountPage;accountVisited=true;KillTimer(window,searchTimer);
        if(account.page==zapaccountui::Page::server&&!account.configuring()){
            showServerDraft(wide(account.server()));
        }
        layout();accountRequest({{"op","status"}});
    }
    void chooseRecoveryFile(){
        IFileOpenDialog *raw=nullptr;
        if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&raw))))return;
        struct Release { IFileOpenDialog *ptr; ~Release(){ptr->Release();} } release{raw};
        FILEOPENDIALOGOPTIONS options{};raw->GetOptions(&options);
        raw->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST);
        raw->SetTitle(L"选择账户恢复文件");
        if(FAILED(raw->Show(window)))return;
        IShellItem *item=nullptr;
        if(FAILED(raw->GetResult(&item)))return;
        PWSTR file=nullptr;
        auto result=item->GetDisplayName(SIGDN_FILESYSPATH,&file);item->Release();
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> storage(file,&CoTaskMemFree);
        if(SUCCEEDED(result)&&file)recoveryFile=file;
        layout();
    }
    void accountCommand(int id,int notification){
        using zapaccountui::Page;
        if(id==accountFooter&&notification==BN_CLICKED){openAccount();return;}
        if(settingsPage!=accountPage||dialog)return;
        if((id==accountRecoveryCode||id==accountCopyCode)&&notification==EN_CHANGE){
            const bool canSubmit=id==accountRecoveryCode?!recoveryFile.empty():true;
            enable(window,accountPrimary,canSubmit&&GetWindowTextLengthW(child(window,id))>0&&(!accountBusy||accountPassive));
            return;
        }
        if(id==accountUsername||id==accountPassword||id==accountEmail){
            if(notification==EN_CHANGE){
                authEdited(id);
                if(authForm())return;
            }
            if(authForm()&&(notification==EN_KILLFOCUS||notification==EN_SETFOCUS)){
                InvalidateRect(window,nullptr,FALSE);return;
            }
        }
        if((id==accountServerAddress||id==accountUsername||id==accountPassword||id==accountEmail)&&notification==EN_CHANGE){
            if(id==accountServerAddress&&!ignoreServerEdit){
                detectDraft=false;enable(window,accountPrimary,false);
                enable(window,accountDetect,GetWindowTextLengthW(child(window,accountServerAddress))>0&&(!accountBusy||accountPassive));
                accountCaption(accountMessage,L"请输入 HTTPS 地址，检测通过后即可登录或注册。");
                InvalidateRect(window,nullptr,FALSE);
            }else if(id!=accountServerAddress&&!candidateWorking()){
                auto page=account.page;
                if(page==Page::nativeLogin||page==Page::registration||page==Page::password||page==Page::forgot){
                    auto user=GetWindowTextLengthW(child(window,accountUsername))>0;
                    auto password=GetWindowTextLengthW(child(window,accountPassword))>0;
                    enable(window,accountPrimary,(!accountBusy||accountPassive)&&
                        (page==Page::password?password:page==Page::forgot?user:user&&password));
                }
            }
            return;
        }
        if(notification!=BN_CLICKED||(accountBusy&&(!accountPassive||deferredAccount)))return;
        auto ctrl=child(window,id);if(!ctrl||!IsWindowVisible(ctrl)||!IsWindowEnabled(ctrl))return;
        if(id==accountDetect){
            auto address=windowText(child(window,accountServerAddress),512);
            if(address.empty())return;
            detectDraft=true;account.configure();account.snapshot["candidateState"]="detecting";account.snapshot["candidateError"]="";
            accountRequest({{"op","detect"},{"server",utf8(address)}});return;
        }
        if(submitted||candidateWorking())return;
        if(id==accountSwitch){beginConfigure();return;}
        if(id==accountMailToggle&&registration()){
            mailExpanded=!mailExpanded;
            if(!mailExpanded){SetWindowTextW(child(window,accountEmail),L"");if(formIssue=="email")formIssue.clear();}
            layout();SetFocus(child(window,mailExpanded?accountEmail:accountMailToggle));return;
        }
        if(id==accountRegister||id==accountForgot){
            resetForm();clearPassword();account.page=id==accountRegister?Page::registration:Page::forgot;
            if(registration()&&!zapaccountui::validUser(windowText(child(window,accountUsername),254)))
                SetWindowTextW(child(window,accountUsername),L"");
            layout();
            SetFocus(child(window,IsWindowVisible(child(window,accountUsername))?accountUsername:accountPrimary));return;
        }
        if(id==accountShowPassword){
            passwordShown=!passwordShown;
            SendMessageW(child(window,accountPassword),EM_SETPASSWORDCHAR,passwordShown?0:0x25cf,0);
            InvalidateRect(child(window,accountPassword),nullptr,TRUE);layout();
            SetFocus(child(window,accountPassword));return;
        }
        if(id==accountPreserve&&account.page==Page::switchPending){
            if(account.pending()){
                confirmDialog(L"保留原服务器待发资料？",L"暂停原账号发送，之后切回原服务器和账号可继续。资料不会发送至新服务器。",
                    [this]{switchPreserve=true;enterCandidateLogin();});
            }else enterCandidateLogin();
            return;
        }
        if(id==accountAll&&account.page==Page::consent){
            account.toggleAll();layout();return;
        }
        if(account.page==Page::devices&&account.firstSync()&&(id==accountBack||id==accountSecondary)){
            account.firstConsentDismissed=false;account.page=Page::consent;layout();return;
        }
        if(id==accountBack||(id==accountSecondary&&(account.page==Page::conflict||account.page==Page::recovery))){
            clearRecovery();SetWindowTextW(child(window,accountCopyCode),L"");account.back();layout();return;
        }
        if(id==accountLogout){
            const int pending=std::max(0,account.snapshot.value("pending",0));
            auto detail=pending?L"还有 "+std::to_wstring(pending)+L" 项本机修改待同步。可取消并先立即同步，或保留待同步资料并退出。只有原账户可以继续同步。":
                L"将停止此设备的同步。现有本机资料会保留。";
            confirmDialog(L"退出当前账户？",detail,[this,basis=account.snapshot]{
                if(accountScopeUnchanged(basis))accountRequest({{"op","logout"}});
                else{account.snapshot["message"]="当前账号已变化，请重新核对。";layout();}
            });return;
        }
        if((id>=accountScope0&&id<=accountScope2)||id==accountScope3){
            const size_t i=id==accountScope3?3:static_cast<size_t>(id-accountScope0);
            if(account.page==Page::login||account.page==Page::consent){account.toggleSelection(i,ctrl);layout();return;}
            if(account.page!=Page::home)return;
            auto request=account.changeScope(i);
            auto apply=[this,request,basis=account.snapshot]{
                if(accountScopeUnchanged(basis)&&account.signedIn()){
                    if(account.native()&&account.snapshot.value("firstConsent",false)&&
                       account.snapshot.value("needsPassword",false))beginNativeVerification(request);
                    else accountRequest(request);
                }
                else{account.snapshot["message"]="同步范围已更新，请重新选择。";layout();}
            };
            if(account.enabled(i)){
                confirmDialog(std::wstring(L"关闭")+zapaccountui::scopeNames[i]+L"同步？",L"此后停止收发该类资料。已经发出的请求可能完成，两端已有副本保留。",
                    apply);
            }else{
                confirmDialog(std::wstring(L"开启")+zapaccountui::scopeNames[i]+L"同步？",L"资料由服务器托管，授权管理员可查看同步内容，操作会留痕。首次授权可能要求重新验证本人。",
                    apply);
            }
            return;
        }
        if(id==accountCenter){accountRequest({{"op","center"}});return;}
        if(id==accountDevices||id==accountRefresh){
            account.page=Page::devices;devicePage=0;layout();
            if(!account.firstSync())accountRequest({{"op","devices"}});
            return;
        }
        if(id>=accountRevoke&&id<accountRevoke+4&&account.page==Page::devices){
            auto rows=accountDeviceRows();const auto index=devicePage*4+static_cast<size_t>(id-accountRevoke);
            if(index>=rows.size()||rows[index].value("self",false)||rows[index].value("revoked",false)||rows[index].value("owner",false))return;
            const auto row=rows[index];auto name=accountText(row,"name");
            Json request={{"op","revoke"},{"id",row.at("id")}};
            confirmDialog(L"撤销设备授权？",name+L" 将停止后续同步，已保存在该设备上的资料会保留。操作前须重新验证本人。",
                [this,request,basis=account.snapshot]{
                    if(!accountScopeUnchanged(basis)||!revocable(request)){account.snapshot["message"]="账号或设备已变化，请重新核对。";layout();return;}
                    if(account.native())beginNativeVerification(request);else accountRequest(request);
                });return;
        }
        if(id==accountLocal||id==accountRemote||id==accountBoth){
            account.choice=id==accountLocal?"local":id==accountRemote?"remote":"both";layout();return;
        }
        if(id==accountChooseFile){chooseRecoveryFile();return;}
        if(id==accountShowCode){
            recoveryShown=!recoveryShown;
            SendMessageW(child(window,accountRecoveryCode),EM_SETPASSWORDCHAR,recoveryShown?0:0x25cf,0);
            InvalidateRect(child(window,accountRecoveryCode),nullptr,TRUE);layout();return;
        }
        if(id==accountCopies){account.page=Page::copies;copyPage=0;layout();return;}
        if(id==accountPrevious||id==accountNext){
            auto &index=account.page==Page::copies?copyPage:devicePage;
            if(id==accountPrevious&&index)--index;
            if(id==accountNext)++index;
            if(account.page==Page::copies)SetWindowTextW(child(window,accountCopyCode),L"");
            layout();return;
        }
        if(id!=accountPrimary&&id!=accountSecondary)return;
        auto sendPassword=[this](Json request){
            auto password=windowText(child(window,accountPassword),1024);
            if(password.empty())return;
            struct Clear{std::wstring &value;~Clear(){SecureZeroMemory(value.data(),value.size()*sizeof(wchar_t));}} erase{password};
            request["password"]=utf8(password);clearPassword();
            accountRequest(std::move(request));
        };
        switch(account.page){
        case Page::server:
            if(id==accountSecondary){discardConfigure();break;}
            if(!candidateReady())break;
            if(account.signedIn()&&account.candidate()==account.server()){
                account.snapshot["candidateError"]="与当前服务器相同。";layout();break;
            }
            if(account.pending()||account.state()=="syncing"){
                account.page=Page::switchPending;layout();
            }else enterCandidateLogin();
            break;
        case Page::switchPending:
            if(id==accountSecondary){discardConfigure();break;}
            if(account.pending())accountRequest({{"op","switchSync"}});
            else enterCandidateLogin();
            break;
        case Page::nativeLogin:
            if(id==accountSecondary){discardConfigure();break;}
            if(account.pending()&&!switchPreserve){account.page=Page::switchPending;layout();break;}
            if(!authReady())break;
            submitted=true;formIssue.clear();formNotice.clear();formTouched=false;
            account.snapshot["candidateState"]="signingIn";account.snapshot["candidateError"]="";
            sendPassword({{"op","nativeLogin"},{"server",account.candidate()},
                {"login",utf8(windowText(child(window,accountUsername),254))},{"only",true},{"preserve",switchPreserve}});
            break;
        case Page::registration:
            if(id==accountSecondary&&!authUnknown()){enterCandidateLogin();break;}
            if(id==accountPrimary&&authUnknown()){enterCandidateLogin();break;}
            if(authUnknown()){formIssue.clear();formNotice.clear();formTouched=false;layout();SetFocus(child(window,accountUsername));break;}
            if(registrationClosed()){enterCandidateLogin();break;}
            if(!authReady())break;
            submitted=true;formIssue.clear();formNotice.clear();formTouched=false;
            account.snapshot["candidateState"]="registering";account.snapshot["candidateError"]="";
            sendPassword({{"op","nativeRegister"},{"server",account.candidate()},
                {"username",utf8(windowText(child(window,accountUsername),254))},{"email",utf8(windowText(child(window,accountEmail),254))}});
            break;
        case Page::forgot:
            if(id==accountSecondary){enterCandidateLogin();break;}
            account.snapshot["candidateState"]="sendingReset";account.snapshot["candidateError"]="";
            accountRequest({{"op","forgot"},{"server",account.candidate()},{"login",utf8(windowText(child(window,accountUsername),254))}});
            break;
        case Page::consent:
            if(id==accountSecondary){
                account.firstConsentDismissed=true;account.page=Page::home;layout();break;
            }
            if(account.anySelected()){
                auto request=account.consent();
                account.firstConsentDismissed=true;account.page=Page::home;
                if(account.snapshot.value("needsPassword",false))beginNativeVerification(request);
                else accountRequest(std::move(request));
            }
            break;
        case Page::password:{
            if(id==accountSecondary){
                authRequest.reset();clearPassword();account.page=authReturn;
                if(authReturn==Page::home&&account.firstSync()){
                    account.firstConsentDismissed=false;account.page=Page::consent;
                }
                layout();break;
            }
            if(!authRequest||!accountScopeUnchanged(authBasis)||!account.signedIn()||!revocable(*authRequest)){
                authRequest.reset();clearPassword();account.page=Page::home;layout();break;
            }
            auto request=std::move(*authRequest);authRequest.reset();account.page=authReturn;
            sendPassword(std::move(request));break;}
        case Page::login:
            if(account.state()=="unconfigured")accountRequest({{"op","status"}});
            else if(id==accountSecondary||account.any())accountRequest(account.login(id==accountSecondary));
            break;
        case Page::waiting:
            accountRequest({{"op",id==accountPrimary?"reopen":"cancel"}});break;
        case Page::home:
            if(account.state()=="conflict"||account.state()=="recovery"||account.state()=="paused"){
                account.review();layout();
            }else if(account.firstSync()){
                account.firstConsentDismissed=false;account.page=Page::consent;layout();
            }else accountRequest({{"op","sync"}});
            break;
        case Page::conflict:{
            auto request=account.resolution();if(request.is_null())break;
            if(account.choice=="both")accountRequest(std::move(request));
            else{
                const auto side=account.choice=="local"?L"这台电脑":L"远端设备";
                auto c=account.conflict();const bool deleted=c.value(account.choice=="local"?"localDeleted":"remoteDeleted",false);
                confirmDialog(L"只保留所选版本？",std::wstring(L"将以")+side+(deleted?L"的删除为准。":L"的内容为准，另一份内容将被替换。"),
                    [this,request]{accountRequest(request);});
            }
            break;}
        case Page::recovery:{
            auto secret=windowText(child(window,accountRecoveryCode),256);
            if(secret.empty()||recoveryFile.empty())break;
            Json request={{"op","recover"},{"path",utf8(recoveryFile)},{"code",utf8(secret)}};
            SecureZeroMemory(secret.data(),secret.size()*sizeof(wchar_t));
            SetWindowTextW(child(window,accountRecoveryCode),L"");
            recoveryShown=false;SendMessageW(child(window,accountRecoveryCode),EM_SETPASSWORDCHAR,0x25cf,0);
            accountRequest(std::move(request));break;}
        case Page::copies:{
            auto copies=account.copies();if(copyPage>=copies.size()||copies[copyPage].value("id","")!=copySelection)break;
            auto code=windowText(child(window,accountCopyCode),128);if(code.empty())break;
            accountRequest({{"op","assign"},{"id",copies[copyPage].at("id")},{"code",utf8(code)}});
            SetWindowTextW(child(window,accountCopyCode),L"");break;}
        case Page::devices:break;
        }
    }
    void updateCommand(int id,int notification){
        if(settingsPage!=updatePage||busy||dialog||notification!=BN_CLICKED)return;
        const auto ctrl=child(window,id);
        if(!ctrl||!IsWindowVisible(ctrl)||!IsWindowEnabled(ctrl))return;
        if(id==updateManage){versionManagement=true;historyPage=0;layout();readUpdates();return;}
        if(id==updateBack){versionManagement=false;layout();readUpdates();return;}
        if(id==updatePrevious&&historyPage){--historyPage;layout();return;}
        if(id==updateNext){++historyPage;layout();return;}
        if(id==updateAction&&updateReread()){
            updateCommandError=false;readUpdates();return;
        }
        if(!updateUsable()||updatePending())return;
        if(id==updateAction&&!updateWorking())launchUpdate(primaryUpdateCommand());
        if(id==updateAutomatic)launchUpdate(updateInfo.value("automatic",false)?"auto-off":"auto-on");
        if(id==updateDownload&&updateInfo.value("automatic",false))
            launchUpdate(updateInfo.value("download",false)?"download-off":"download-on");
        if(id==updateUninstall&&versionManagement&&!updateWorking())launchUpdate("uninstall");
    }
    void saveSettings(const zapset::Settings &draft){
        if(!settingsKnown||busy)return;
        retryDraft=draft;
        beginSettings(Task::settingsSave,[draft,old=settings.clip,marks=settings.marks]{
            if(draft.clip!=old||draft.marks!=marks){
                auto reserved=zapjournal::readPolicy().key;
                auto assistant=zapset::assistantKey();
                if(draft.clip==reserved||draft.marks==reserved||
                   (draft.clip!=old&&draft.clip==assistant)||(draft.marks!=marks&&draft.marks==assistant))
                    return Json{{"error","occupied"}};
            }
            if(draft.clip!=old&&!zapset::available(draft.clip))return Json{{"error","occupied"}};
            return zapset::save(draft);
        });
    }
    void completeSettings(Task task,const Json &reply){
        settingsBusy=false;settingsWriting=false;
        if(reply.contains("error")){
            settingsRetryable=true;
            auto error=reply.value("error","");
            if(task==Task::about){
                versions=Json::object();settingsNotice=L"无法读取版本信息。请重新读取。";
            }else if(task==Task::settingsRead){
                settingsKnown=false;retryDraft.reset();
                settingsNotice=L"无法读取设置。请重新加载。";
            }else if(error=="occupied"){
                settingsNotice=L"快捷键已被占用，原设置已保留。请换一组按键。";
                settingsRetryable=false;
                retryDraft.reset();
            }else if(error=="stale"||error=="uncertain"){
                settingsKnown=false;retryDraft.reset();
                settingsNotice=error=="stale"?L"其他窗口已修改设置。请重新加载。":L"保存结果待核对，请重新加载。";
            }else{
                settingsNotice=L"保存失败。已保留原值，可重试。";
            }
        }else if(task==Task::about){
            versions=reply;
        }else{
            const auto previousTheme=settings.theme;
            settings=reply.get<zapset::Settings>();
            historyKey=reply.value("historyKey",historyKey);
            settingsKnown=true;retryDraft.reset();
            if(task==Task::settingsSave)settingsNotice=L"已保存";
            if(previousTheme!=settings.theme)theme();
        }
        if(task==Task::settingsRead&&settingsPage<0&&!ready){
            refresh();
        }else layout();
    }
    void openSettingsPage(int pageIndex,int journal=0){
        if(busy||dialog)return;
        if(pageIndex==accountPage){openAccount();return;}
        if(settingsPage==accountPage){
            if((accountBusy&&!accountPassive)||candidateWorking())return;
            if(account.configuring())discardConfigure();
            clearRecovery();clearPassword();authRequest.reset();
        }
        journalNav=journal;settingsPage=pageIndex;
        fontDragging=false;demoExpanded=false;
        settingsNotice.clear();settingsRetryable=false;retryDraft.reset();
        KillTimer(window,searchTimer);
        if(settingsPage==4)readAbout();
        else if(settingsPage==updatePage){
            versionManagement=false;historyPage=0;
            updateCommandError=false;updateKnown=false;updateInfo=Json::object();
            readUpdates();
        }
        else readSettings();
    }
    void restoreSettings(){
        auto restored=settings;
        const zapset::Settings defaults{};
        std::wstring details;
        if(settingsPage==0){
            restored.english=defaults.english;restored.chineseMarks=defaults.chineseMarks;
            restored.mixed=defaults.mixed;restored.correction=defaults.correction;restored.fuzzy=defaults.fuzzy;
            details=L"恢复默认中文、中文标点和全拼。开启简混拼、拼音纠错，关闭模糊音。";
        }else if(settingsPage==1){
            restored.theme=defaults.theme;restored.font=defaults.font;restored.count=defaults.count;
            restored.vertical=defaults.vertical;
            details=L"恢复跟随系统、默认字号、五个候选和横排。";
        }else if(settingsPage==2){
            restored.shift=defaults.shift;restored.marks=defaults.marks;restored.clip=defaults.clip;
            details=L"恢复双侧 Shift 切换中英文、Ctrl + . 切换标点、Ctrl + Shift + ; 打开快捷浮窗。";
        }else return;
        confirmDialog(L"恢复本页默认设置？",details+L"\n\n其他页面和已经保存的资料会保留。",
                      [this,restored]{saveSettings(restored);});
    }
    void applyFont(int value){
        if(!settingsKnown||settingsBusy||settingsPage!=1)return;
        fontDragging=false;
        if(value<14||value>32){
            settingsNotice=L"字号应在 14 至 32 之间。已恢复当前字号。";
            settingsRetryable=false;layout();return;
        }
        if(value==settings.font){layout();return;}
        auto draft=settings;draft.font=value;saveSettings(draft);
    }
    void sliderChanged(WPARAM command){
        if(!settingsKnown||settingsBusy||settingsPage!=1)return;
        const int value=static_cast<int>(SendMessageW(child(window,333),TBM_GETPOS,0,0));
        switch(LOWORD(command)){
        case TB_THUMBTRACK:
            fontDragging=true;previewFont=value;
            caption(window,334,std::to_wstring(value).c_str());
            InvalidateRect(window,nullptr,FALSE);
            break;
        case TB_THUMBPOSITION:
            // Release sends both THUMBPOSITION and ENDTRACK. Save once.
            break;
        default:
            applyFont(value);
            break;
        }
    }
    void settingsCommand(int id,int notification){
        if(settingsPage<0||busy||dialog)return;
        if(id==settingsAction){
            if(settingsPage==4)readAbout();
            else if(settingsKnown)restoreSettings();
            return;
        }
        if(id==settingsRetry){
            if(settingsPage==4)readAbout();
            else if(retryDraft)saveSettings(*retryDraft);
            else readSettings();
            return;
        }
        if(id==361||id==362){
            switchPage(id==362,0,true);
            return;
        }
        if(!settingsKnown||notification!=BN_CLICKED)return;
        if(id==339||id==340){demoExpanded=id==339;layout();return;}
        auto draft=settings;
        const char *option=nullptr;
        switch(id){
        case 320:case 321:draft.english=id==321;break;
        case 322:case 323:draft.chineseMarks=id==322;break;
        case 324:draft.mixed=!draft.mixed;break;
        case 325:draft.correction=!draft.correction;break;
        case 326:option="fuzzy";break;
        case 330:case 331:case 332:draft.theme=id-330;break;
        case 335:case 336:draft.count=std::clamp(draft.count+(id==335?-1:1),3,9);break;
        case 337:case 338:draft.vertical=id==338;break;
        case 350:option="shift";break;
        case 351:option="marks";break;
        case 352:option="clip";break;
        case 360:draft.learning=!draft.learning;break;
        default:return;
        }
        if(option&&!zapset::editOption(window,draft,option,dark))return;
        if(Json(draft)!=Json(settings))saveSettings(draft);
    }
    #include "FluentController.inc"
    void layout(){
        publishLater();
        RECT area{};GetClientRect(window,&area);
        left=scale(232);right=area.right-scale(33);height=area.bottom;
        // Owner-drawn children are clipped out of the parent paint. Repaint both
        // ends of a navigation change even when the controls did not move.
        const int nextNav=journalNav?journalNav:settingsPage>=0?settingsNav+settingsPage:snippet?snippetNav:clip?clipNav:wordNav;
        if(activeNav!=nextNav){
            for(int id:{activeNav,nextNav})if(id>=0)if(auto hwnd=child(window,id))InvalidateRect(hwnd,nullptr,FALSE);
            RemovePropW(window,L"ZapIME.FluentReady");
            activeNav=nextNav;
            SetPropW(window,L"ZapIME.ActiveNav",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(activeNav)));
        }
        for(int i=0;i<settingsCount;++i){
            int row=i==accountPage?0:i==4?6:i==5?5:i+1;
            put(window,settingsNav+i,scale(12),scale(13+40*row),scale(174),scale(38));
            enable(window,settingsNav+i,!busy);
        }
        put(window,wordNav,scale(12),scale(303),scale(174),scale(38));
        put(window,snippetNav,scale(12),scale(343),scale(174),scale(38));
        put(window,clipNav,scale(12),scale(383),scale(174),scale(38));
        enable(window,snippetNav,!busy||loading);
        enable(window,wordNav,!busy||loading);
        enable(window,clipNav,!busy||loading);
        layoutSettings();
        if(settingsPage>=0){
            for(int id=primary;id<=locate;++id)ShowWindow(child(window,id),SW_HIDE);
            for(int i=0;i<pageSize;++i){
                ShowWindow(child(window,summaryBase+i),SW_HIDE);
                for(int j=0;j<3;++j)ShowWindow(child(window,rowBase+i*3+j),SW_HIDE);
            }
            RemovePropW(window,L"ZapIME.LibraryRows");
            RemovePropW(window,L"ZapIME.LibraryPage");
            InvalidateRect(window,nullptr,FALSE);
            return;
        }
        caption(window,primary,snippet?L"＋ 添加短语":clip?L"＋ 保存当前文本":L"＋ 添加词条");
        put(window,primary,right-scale(164),scale(22),scale(164),scale(40));
        enable(window,primary,!busy);
        enable(window,wordNav,!busy||loading);
        enable(window,clipNav,!busy||loading);
        put(window,search,left+scale(35),scale(88),right-left-scale(47),scale(25));
        SendMessageW(child(window,search),EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(
            snippet?L"搜索短语或快捷码":clip?L"搜索已保存的文本":L"搜索词条或拼音"));
        static constexpr const wchar_t *wordTabs[]={L"全部词条",L"已置顶",L"最近使用"};
        static constexpr const wchar_t *clipTabs[]={L"临时记录",L"已置顶",L"收藏夹"};
        for(int i=0;i<3;++i){
            caption(window,tab0+i,snippet?L"全部短语":(clip?clipTabs:wordTabs)[i]);
            put(window,tab0+i,left+i*scale(104),scale(128),scale(96),scale(35),!snippet||i==0);
            InvalidateRect(child(window,tab0+i),nullptr,FALSE);
            enable(window,tab0+i,!busy||loading);
        }
        firstY=scale(clip?174:211);
        rowHeight=std::clamp((height-scale(message.empty()?52:94)-firstY)/pageSize,scale(33),scale(61));
        for(int i=0;i<pageSize;++i){
            const int y=firstY+i*rowHeight;
            bool visible=ready&&static_cast<size_t>(i)<records.size();
            // A visible native text control gives automation and accessibility
            // the same text that is drawn in the row.
            auto labelWidth=clip?right-left-scale(196):(right-left)*26/100;
            if(visible)for(int slot=0;slot<3;++slot)InvalidateRect(child(window,rowBase+i*3+slot),nullptr,FALSE);
            put(window,summaryBase+i,left+scale(10),y+(clip?scale(4):0),labelWidth,
                clip?rowHeight*55/100:rowHeight,visible);
            put(window,rowBase+i*3,right-scale(clip?186:127),y+(rowHeight-scale(32))/2,
                scale(70),scale(32),visible&&!favoritePage()&&!snippet);
            put(window,rowBase+i*3+1,right-scale(114),y+(rowHeight-scale(32))/2,
                scale(64),scale(32),visible&&clip&&!favoritePage());
            put(window,rowBase+i*3+2,right-scale(46),y+(rowHeight-scale(32))/2,
                scale(36),scale(32),visible);
        }
        caption(window,clearRecords,clip?L"清空临时记录":L"清除学习记录");
        put(window,clearRecords,right-scale(128),height-scale(43),scale(128),scale(34),!favoritePage()&&!snippet);
        enable(window,clearRecords,ready&&!busy&&(clip?count:learned)>0);
        const bool paged=ready&&(page().part>0||total>static_cast<size_t>(pageSize));
        put(window,previous,right-scale(293),height-scale(43),scale(71),scale(34),paged);
        put(window,next,right-scale(215),height-scale(43),scale(71),scale(34),paged);
        enable(window,previous,!busy&&page().part>0);
        enable(window,next,!busy&&(page().part+1)*pageSize<total);
        put(window,retry,left+(right-left-scale(88))/2,firstY+scale(107),scale(88),scale(36),!ready&&!loading&&!busy);
        bool statusShown=!message.empty();
        const bool showAll=!page().id.empty();
        caption(window,locate,showAll?L"显示全部":L"查看收藏");
        if(statusShown){
            put(window,status,left+scale(12),height-scale(91),right-left-scale(127),scale(32),true);
            put(window,undo,right-scale(99),height-scale(91),scale(91),scale(32),!undoToken.empty());
            put(window,locate,right-scale(99),height-scale(91),scale(91),scale(32),
                undoToken.empty()&&(showAll||(clip&&message==L"已清空临时记录，收藏仍在。")));
        }else{
            for(int id:{status,undo,locate})ShowWindow(child(window,id),SW_HIDE);
            if(showAll)put(window,locate,left,height-scale(43),scale(102),scale(34));
        }
        enable(window,undo,!busy);
        updateRows();
        InvalidateRect(window,nullptr,FALSE);
    }
    void create(){
        dpi=GetDpiForWindow(window);theme();
        createSettings();
        createAccount();
        button(window,wordNav,L"个人词库");button(window,clipNav,L"剪贴板");
        button(window,snippetNav,L"常用短语");
        button(window,primary,L"");input(window,search,page().query,256);
        for(int i=0;i<3;++i)button(window,tab0+i,L"");
        button(window,clearRecords,L"");button(window,undo,L"撤销");button(window,retry,L"重试");
        button(window,previous,L"上一页");button(window,next,L"下一页");
        button(window,locate,L"查看收藏");
        control(window,L"STATIC",status,L"",SS_LEFT|SS_CENTERIMAGE|SS_ENDELLIPSIS|SS_NOPREFIX);
        for(int i=0;i<pageSize;++i){
            control(window,L"STATIC",summaryBase+i,L"",SS_LEFT|SS_CENTERIMAGE|SS_ENDELLIPSIS|SS_NOPREFIX);
            for(int k=0;k<3;++k)button(window,rowBase+i*3+k,k==2?L"更多操作":L"");
        }
        worker=std::make_unique<Worker>(window);
        accountWorker=std::make_unique<Worker>(window,accountReadyMessage);
        SetTimer(window,expiryTimer,30000,nullptr);
        SetTimer(window,updateTimer,1500,nullptr);
        SetTimer(window,accountTimer,1800,nullptr);
        readSettings();
        accountRequest({{"op","status"}},true);
    }
    void send(Task task,std::function<Json()> callback){
        busy=true;
        loading=task==Task::list;
        worker->start(task,std::move(callback));
        layout();
    }
    void refresh(){
        if(busy){deferred=true;return;}
        deferred=false;ready=false;
        auto profile=database();
        if(profile!=libraryProfile){
            libraryProfile=std::move(profile);
            // Previous IDs, undo receipts, and selection belong to another library.
            for(auto &entry:pages){entry.part=0;entry.id.clear();}
            undoToken.clear();highlight.clear();preview=nullptr;newHistory=false;
            localCount=localPins=0;
            ++profileEpoch;
        }
        const char *filter=page().tab==1?"pinned":(!clip&&page().tab==2?"recent":"all");
        Json query={{"op","list"},{"kind",kind()},{"filter",filter},{"query",utf8(page().query)},
                    {"offset",page().part*pageSize},{"limit",pageSize}};
        if(!clip)query["modified"]=true;
        if(!clip&&!snippet&&wordSource)query["source"]=wordSource==1?"manual":"learned";
        if(!page().id.empty())query["id"]=page().id;
        send(Task::list,[query=std::move(query),profile=libraryProfile,isClip=clip,id=highlight]{
            auto data=request(query,profile);
            if(isClip&&!data.contains("error")){
                data["history"]=history::status();
                const auto &rows=data.at("rows");
                if(!rows.empty()){
                    auto it=std::find_if(rows.begin(),rows.end(),[&](auto &r){return r.at("id")==id;});
                    auto &row=it==rows.end()?rows.front():*it;
                    auto item=request({{"op","get"},{"id",row.at("id")},{"rev",row.at("rev")}},profile);
                    if(item.contains("row"))data["preview"]=item.at("row");
                }
            }
            return data;
        });
    }
    void switchPage(bool clipboard,size_t tab,bool forceTab=false,bool shortPhrase=false){
        if(busy&&!loading)return;
        if(settingsPage==accountPage){
            if((accountBusy&&!accountPassive)||candidateWorking())return;
            if(account.configuring())discardConfigure();
            clearRecovery();clearPassword();authRequest.reset();
        }
        journalNav=0;settingsPage=-1;
        snippet=shortPhrase;clip=clipboard&&!snippet;
        if(forceTab){page().tab=tab;page().part=0;page().id.clear();}
        setQueryText(page().query);
        KillTimer(window,searchTimer);
        refresh();
    }
    void findId(std::string id,bool clipboard,size_t tab,bool shortPhrase=false){
        if(!shortPhrase&&!clipboard)wordSource=0;
        snippet=shortPhrase;clip=clipboard&&!snippet;page().tab=tab;page().part=0;page().query.clear();
        page().id=std::move(id);highlight=page().id;
        setQueryText(L"");
        refresh();
    }
    void mutate(Task action,Json query,std::wstring success){
        pendingNotice=std::move(success);
        send(action,[query=std::move(query),profile=libraryProfile]{return request(query,profile);});
    }
    void complete(){
        auto result=worker->take();
        if(!result)return;
        busy=false;loading=false;
        auto &reply=result->value;
        if(result->kind==Task::settingsRead||result->kind==Task::settingsSave||result->kind==Task::about){
            completeSettings(result->kind,reply);
            return;
        }
        if(result->kind==Task::updateRead||result->kind==Task::updateCommand){
            completeUpdate(result->kind,reply);
            return;
        }
        const bool failed=reply.contains("error");
        if(result->kind==Task::historyToggle||result->kind==Task::copyText||result->kind==Task::preview){
            if(libraryProfile!=database()||deferred){refresh();return;}
            if(failed){setMessage(issue(reply),true);refresh();return;}
            if(result->kind==Task::historyToggle){
                recording=reply;
                setMessage(reply.value("enabled",false)?L"已开启，从下次复制开始记录。":L"已关闭，已有记录仍可查看。");
                refresh();return;
            }
            if(result->kind==Task::preview)preview=reply.at("row");
            else setMessage(L"已复制，可按 Ctrl+V 粘贴。");
            layout();return;
        }
        if(result->kind==Task::list){
            if(deferred){refresh();return;}
            if(libraryProfile!=database()){refresh();return;}
            if(failed){
                ready=false;records=Json::array();setMessage(L"读取本机资料失败，请重试。",true);
            }else{
                records=reply.at("rows");
                if(clip){
                    recording=reply.at("history");
                    preview=reply.value("preview",Json(nullptr));
                    highlight=preview.is_object()?preview.value("id",""):"";
                    localCount=reply.value("localCount",size_t{0});
                    localPins=reply.value("localPins",size_t{0});
                    if(!records.empty()&&page().tab==0&&!page().part&&page().query.empty()&&
                       highlight==records.front().at("id"))newHistory=false;
                }
                total=reply.at("total").get<size_t>();count=reply.at("count").get<size_t>();
                pins=reply.at("pins").get<size_t>();learned=reply.at("learned").get<size_t>();
                version=reply.at("version").get<uint64_t>();ready=true;
                if(records.empty()&&page().part){--page().part;refresh();return;}
                if(message==L"读取本机资料失败，请重试。")setMessage(L"");
            }
            layout();
            return;
        }
        if(result->kind==Task::get){
            if(libraryProfile!=database()){refresh();return;}
            if(failed){setMessage(issue(reply),true);refresh();}
            else openEdit(reply.at("row"));
            layout();
            return;
        }
        dialogSaving=false;
        if(failed&&result->kind==Task::edit){
            dialogNote=issue(reply);
            duplicateId=reply.value("id","");
            layoutDialog();
        }else if(failed){
            if(result->kind==Task::revert)undoToken.clear();
            setMessage(issue(reply),true);
            refresh();
        }else{
            undoToken=reply.value("token","");
            setMessage(pendingNotice);
            if(result->kind==Task::edit){
                bool added=editing.is_null();
                closeDialog(false);
                auto id=reply.value("id","");
                if(added&&!id.empty()){findId(std::move(id),false,0,snippet);return;}
                highlight=id;
            }
            if(result->kind==Task::clipboard){
                snippet=false;clip=true;page().tab=0;page().part=0;page().id.clear();page().query.clear();
                setQueryText(L"");
                highlight=reply.value("id","");
            }
            refresh();
        }
        layout();
    }
    bool selected(const Json &row,size_t i)const{
        return highlight.empty()?i==0:row.value("id","")==highlight;
    }
    void drawButton(const DRAWITEMSTRUCT &draw){
        auto id=static_cast<int>(draw.CtlID);
        auto rect=draw.rcItem;
        const bool disabled=draw.itemState&ODS_DISABLED;
        const bool pressed=draw.itemState&ODS_SELECTED;
        COLORREF bg=palette.bg,fg=palette.ink,border=palette.bg;
        const bool scopeControl=(id>=accountScope0&&id<=accountScope2)||id==accountScope3;
        const bool authControl=scopeControl||id==accountShowPassword||id==accountSecondary||id==accountRegister||
            id==accountForgot||id==accountMailToggle||id==accountSwitch||id==accountAll||id==accountDevices;
        if(authControl&&(authForm()||account.page==zapaccountui::Page::consent)&&settingsPage==accountPage){
            auto dc=draw.hDC;
            auto link=disabled?palette.muted:palette.blueText;
            if(id==accountShowPassword){
                paintBlock(dc,rect,palette.bg);
                const int x=rect.right/2,y=rect.bottom/2;
                auto pen=CreatePen(PS_SOLID,std::max(1,scale(1)),passwordShown?link:palette.muted);
                auto old=SelectObject(dc,pen);auto hollow=SelectObject(dc,GetStockObject(NULL_BRUSH));
                POINT eye[]={{x-scale(10),y},{x-scale(4),y-scale(8)},{x+scale(4),y-scale(8)},{x+scale(10),y},
                             {x+scale(4),y+scale(8)},{x-scale(4),y+scale(8)},{x-scale(10),y}};
                PolyBezier(dc,eye,7);Ellipse(dc,x-scale(3),y-scale(3),x+scale(3),y+scale(3));
                if(passwordShown){MoveToEx(dc,x-scale(9),y-scale(8),nullptr);LineTo(dc,x+scale(9),y+scale(8));}
                SelectObject(dc,hollow);SelectObject(dc,old);DeleteObject(pen);
            }else if(scopeControl){
                const auto i=id==accountScope3?3:id-accountScope0;
                const auto on=account.selection[i];
                paintBlock(dc,rect,pressed?palette.pale:palette.bg);
                static const wchar_t *details[]={L"手动添加的词语和读音",L"常用短语及快捷码",L"已收藏的内容",L"仅同步手动保存的剪贴板内容"};
                scopeLabel(dc,i,scale(10),0,rect.right-scale(45),rect.bottom,details[i]);
                auto v=rect.bottom/2;
                RECT tick{rect.right-scale(24),v-scale(10),rect.right-scale(4),v+scale(10)};
                paintRounded(dc,tick,scale(6),on?palette.blue:palette.bg,on?palette.blue:palette.muted);
                if(on)label(dc,tick,L"✓",detailFont,palette.onAccent,DT_CENTER);
                if(i<3)paintBlock(dc,{scale(12),rect.bottom-1,rect.right-scale(12),rect.bottom},palette.line);
            }else{
                const auto fill=id==accountSwitch&&!registrationClosed()?(dark?RGB(34,52,81):RGB(234,244,255)):palette.bg;
                if(id==accountSecondary&&account.page==zapaccountui::Page::consent)
                    paintRounded(dc,rect,scale(10),pressed?palette.pale:palette.bg,palette.line);
                else paintBlock(dc,rect,pressed?palette.pale:fill);
                label(dc,rect,windowText(draw.hwndItem,100),detailFont,link,
                      id==accountMailToggle||id==accountRegister?DT_LEFT:id==accountForgot?DT_RIGHT:DT_CENTER);
            }
            if(draw.itemState&ODS_FOCUS)DrawFocusRect(dc,&rect);
            return;
        }
        bool rounded=false,underline=false;
        const bool nav=id==clipNav||id==wordNav||id==snippetNav||id==accountFooter||(id>=settingsNav&&id<settingsNav+settingsCount);
        if(((id>=accountScope0&&id<=accountScope2)||id==accountScope3)&&account.page==zapaccountui::Page::home){
            const bool on=account.enabled(id==accountScope3?3:static_cast<size_t>(id-accountScope0));
            paintBlock(draw.hDC,rect,palette.bg);
            RECT track{rect.left+scale(9),rect.top+scale(6),rect.right-scale(9),rect.bottom-scale(6)};
            auto trackColor=disabled?palette.line:(on?palette.blue:palette.line);
            paintRounded(draw.hDC,track,scale(22),trackColor,trackColor);
            const int dot=scale(15),cy=(track.top+track.bottom)/2,cx=on?track.right-scale(12):track.left+scale(12);
            paintRounded(draw.hDC,{cx-dot/2,cy-dot/2,cx+dot/2,cy+dot/2},dot,RGB(255,255,255),RGB(255,255,255));
            if(draw.itemState&ODS_FOCUS){InflateRect(&rect,-2,-2);DrawFocusRect(draw.hDC,&rect);}
            return;
        }
        if(id==updateAutomatic||id==updateDownload||id==324||id==325||id==360){
            bool on=id<updateAction?picked(id):updateInfo.value(id==updateAutomatic?"automatic":"download",false);
            paintBlock(draw.hDC,rect,palette.bg);
            RECT track{rect.left+scale(11),rect.top+scale(6),rect.right-scale(11),rect.bottom-scale(6)};
            auto trackColor=disabled?palette.line:(on?palette.blue:palette.line);
            paintRounded(draw.hDC,track,scale(22),trackColor,trackColor);
            int dot=scale(14),cy=(track.top+track.bottom)/2,cx=on?track.right-scale(12):track.left+scale(12);
            paintRounded(draw.hDC,{cx-dot/2,cy-dot/2,cx+dot/2,cy+dot/2},
                         dot,RGB(255,255,255),RGB(255,255,255));
            if(draw.itemState&ODS_FOCUS){InflateRect(&rect,-2,-2);DrawFocusRect(draw.hDC,&rect);}
            return;
        }
        if(nav){
            const bool current=id==activeNav;
            bg=current?palette.pale:palette.nav;fg=current?palette.blueText:palette.muted;
            if(id==accountFooter&&account.known&&account.signedIn())fg=accountAccent();
            border=bg;rounded=current;
        }else if(settingsPage>=0&&picked(id)){
            bg=palette.pale;fg=palette.blueText;border=palette.pale;rounded=true;
        }else if(id==settingsAction||id==settingsRetry){
            fg=palette.blueText;border=palette.line;rounded=true;
        }else if(id==updateAction||id==updateManage||id==updateBack){
            fg=palette.blueText;border=palette.line;rounded=true;
        }else if(id==updateUninstall){
            fg=palette.warning;border=palette.line;rounded=true;
        }else if(id==accountPrimary&&account.page==zapaccountui::Page::password&&authRequest&&authRequest->value("op","")=="revoke"){
            bg=disabled?palette.pale:palette.warning;fg=disabled?palette.muted:palette.onAccent;border=bg;rounded=true;
        }else if(id==accountPrimary||id==accountDetect){
            bg=disabled?palette.pale:palette.blue;fg=disabled?palette.muted:palette.onAccent;border=bg;rounded=true;
        }else if(id>=accountRevoke&&id<accountRevoke+4){
            fg=palette.warning;border=palette.warning;rounded=true;
        }else if(id>=accountSecondary&&id<=accountEnd){
            fg=palette.blueText;border=palette.line;rounded=true;
        }else if(id>=tab0&&id<=tab2){
            underline=static_cast<size_t>(id-tab0)==page().tab;
            fg=underline?palette.blueText:palette.muted;
            bg=underline?palette.pale:palette.bg;rounded=true;border=bg;
        }else if(id>=rowBase&&id<rowBase+pageSize*3){
            const auto index=static_cast<size_t>((id-rowBase)/3);
            const auto slot=(id-rowBase)%3;
            if(!ready||index>=records.size())return;
            auto &row=records.at(index);
            paintBlock(draw.hDC,rect,selected(row,index)?palette.pale:palette.bg);
            if(pressed)paintRounded(draw.hDC,rect,scale(9),palette.pale,palette.line);
            if(slot==0){
                const bool pinned=row.value("pinned",false);
                label(draw.hDC,rect,pinned?L"取消置顶":L"置顶",detailFont,palette.blueText,DT_CENTER);
            }else{
                const bool starred=slot==1&&!row.value("favorite","").empty();
                label(draw.hDC,rect,slot==1?(starred?L"查看收藏":L"收藏"):L"…",detailFont,
                      starred?palette.gold:palette.blueText,DT_CENTER);
            }
            if(draw.itemState&ODS_FOCUS){InflateRect(&rect,-2,-2);DrawFocusRect(draw.hDC,&rect);}
            return;
        }else if(id==primary||id==dlgSave){
            auto destructive=id==dlgSave&&!dialogEdit&&dialogTitle.find(L"开启")!=0;
            bg=disabled?palette.pale:(destructive?palette.warning:palette.blue);
            fg=disabled?palette.muted:palette.onAccent;border=bg;rounded=true;
        }else if(id==clearRecords||id==undo||id==locate||id==dlgDuplicate){
            fg=palette.blueText;
            if(id==clearRecords&&!disabled){
                bg=dark?RGB(63,39,44):RGB(255,241,243);fg=palette.warning;border=bg;rounded=true;
            }
            if(id==undo||(id==locate&&!message.empty())){bg=palette.notice;fg=RGB(175,210,255);}
        }else{border=palette.line;rounded=true;}
        if(disabled)fg=palette.muted;
        paintBlock(draw.hDC,rect,nav?palette.nav:
                       (id==undo||(id==locate&&!message.empty()))?palette.notice:palette.bg);
        if(pressed){bg=palette.pale;fg=palette.blueText;}
        if(rounded||pressed)paintRounded(draw.hDC,rect,scale(13),bg,border);
        else paintBlock(draw.hDC,rect,bg);

        if(id==accountFooter){
            const auto color=account.signedIn()?accountAccent():palette.muted;
            int cy=(rect.top+rect.bottom)/2;
            paintRounded(draw.hDC,{scale(14),cy-scale(4),scale(22),cy+scale(4)},scale(8),color,color);
            rect.left+=scale(32);label(draw.hDC,rect,windowText(draw.hwndItem,200),detailFont,fg);
        }else if(nav){
            static const wchar_t *glyphs[]={L"\uE713",L"\uE7F4",L"\uE765",L"\uE72E",L"\uE946",L"\uE72C",L"\uE77B"};
            const auto glyph=id==snippetNav?L"\uE8A5":id==wordNav?L"\uE82D":id==clipNav?L"\uE8C8":glyphs[id-settingsNav];
            bool active=id==activeNav;
            if(active)paintRounded(draw.hDC,{0,scale(9),scale(4),rect.bottom-scale(9)},scale(4),palette.blue,palette.blue);
            auto tile=rect;tile.right=scale(47);
            label(draw.hDC,tile,glyph,icons,fg,DT_CENTER);
            rect.left+=scale(48);
            label(draw.hDC,rect,windowText(draw.hwndItem,200),active?bold:normal,fg);
        }else label(draw.hDC,rect,windowText(draw.hwndItem,200),normal,fg,DT_CENTER);
        if(draw.itemState&ODS_FOCUS){InflateRect(&rect,-2,-2);DrawFocusRect(draw.hDC,&rect);}
    }
    void drawAppearancePreview(HDC dc){
        RECT stage{left,scale(77),right,scale(262)};
        paintRounded(dc,stage,scale(16),palette.pale,palette.pale);
        if(!settingsKnown){
            label(dc,{left+scale(14),stage.top,right,stage.bottom},L"候选窗预览",normal,palette.muted);
            return;
        }
        label(dc,{left+scale(14),scale(84),right-scale(104),scale(119)},L"候选窗预览",detailFont,palette.muted);
        const int editLeft=left+scale(14);
        const int editTop=scale(settings.vertical?107:123);
        label(dc,{editLeft,editTop,right,editTop+scale(27)},L"nihao",normal,palette.ink);
        paintBlock(dc,{editLeft,editTop+scale(24),editLeft+scale(41),editTop+scale(25)},palette.ink);
        paintBlock(dc,{editLeft+scale(44),editTop+scale(2),editLeft+scale(45),editTop+scale(25)},palette.blue);
        RECT available{settings.vertical?left+scale(121):left+scale(12),
                       scale(settings.vertical?104:153),right-scale(12),scale(254)};
        const int fontSize=fontDragging?previewFont:settings.font;
        const auto candidateFont=CreateFontW(-scale(fontSize-2),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        const HFONT resultFont=candidateFont?candidateFont:normal;
        static const wchar_t *example[]={L"你好",L"你好吗",L"你好啊",L"拟好",L"你好呀",L"你",L"尼",L"妮",L"泥"};
        static const wchar_t *extras[]={L"你",L"尼",L"妮",L"泥",L"逆",L"拟",L"腻",L"倪",L"霓",L"溺"};
        const int cellH=scale(settings.vertical?std::max(30,fontSize+14):std::max(26,fontSize+7));
        const int actual=available.right-available.left;
        const int stageHeight=available.bottom-available.top;
        const int cellGuess=scale(fontSize*3+24);
        int fit=std::clamp(actual/std::max(1,cellGuess),1,settings.count);
        if(settings.vertical){
            fit=std::clamp(stageHeight/cellH,1,settings.count);
            available.right=std::min(available.right,available.left+scale(fontSize*4+54));
            if(fit<settings.count){
                label(dc,{available.right+scale(10),scale(104),right-scale(5),scale(136)},
                      L"翻页查看其余候选",detailFont,palette.muted);
            }
        }
        const int columns=settings.vertical?1:fit;
        const int rows=settings.vertical?fit:demoExpanded?std::clamp(stageHeight/cellH,1,3):1;
        available.bottom=available.top+rows*cellH;
        paintRounded(dc,available,scale(12),palette.bg,palette.line);
        auto oldFont=SelectObject(dc,resultFont);
        for(int row=0;row<rows;++row){
            if(row&&!settings.vertical)paintBlock(dc,{available.left+scale(4),available.top+row*cellH,
                                                       available.right-scale(4),available.top+row*cellH+1},palette.line);
            for(int col=0;col<columns;++col){
                RECT cell{available.left+(available.right-available.left)*col/columns+scale(4),
                          available.top+row*cellH+scale(3),
                          available.left+(available.right-available.left)*(col+1)/columns-scale(4),
                          available.top+(row+1)*cellH-scale(3)};
                bool first=!row&&!col;
                if(first)paintRounded(dc,cell,scale(9),palette.blue,palette.blue);
                const int index=settings.vertical?row:col;
                const auto color=first?palette.onAccent:palette.ink;
                if(!row||settings.vertical){
                    auto number=cell;number.right=number.left+scale(25);
                    label(dc,number,std::to_wstring(index+1),detailFont,first?color:palette.muted,DT_CENTER);
                    cell.left=number.right;
                    label(dc,cell,example[index],resultFont,color);
                }else label(dc,cell,extras[((row-1)*columns+col)%10],resultFont,color,DT_CENTER);
            }
        }
        SelectObject(dc,oldFont);
        if(candidateFont)DeleteObject(candidateFont);
    }
    COLORREF updateCardColor()const{
        const auto state=updateStatus();
        if(state=="invalid"||state=="failed"||state=="recovered"||state=="offline"||
           state=="storage"||state=="incompatible"||state=="reopen")
            return dark?RGB(62,50,32):RGB(255,244,224);
        if(state=="current"||state=="latest")return dark?RGB(32,61,54):RGB(226,245,238);
        return palette.pale;
    }
    void renderUpdate(HDC dc){
        auto state=updateStatus();
        auto background=updateCardColor();
        const bool alert=state=="invalid"||state=="failed"||state=="recovered"||
            state=="offline"||state=="storage"||state=="incompatible"||state=="reopen";
        const bool good=state=="ready"||state=="current"||state=="latest";
        auto color=alert?palette.gold:good?(dark?RGB(137,220,180):RGB(24,122,91)):palette.blue;
        int titleLeft=left+(versionManagement?scale(46):0);
        label(dc,{titleLeft,scale(17),right-scale(115),scale(67)},
              versionManagement?L"版本管理":L"更新",titleFont,palette.ink);
        paintRounded(dc,{left,scale(77),right,scale(184)},scale(12),background,background);
        RECT circle{left+scale(13),scale(101),left+scale(44),scale(132)};
        paintRounded(dc,circle,scale(31),background,color);
        const wchar_t *symbol=alert?L"!":good?L"✓":state=="downloading"?L"↓":L"↻";
        label(dc,circle,symbol,bold,color,DT_CENTER);
        if(state=="downloading"||state=="verifying"){
            int percent=std::clamp(updateInfo.value("progress",0),0,100);
            RECT lineBox{left+scale(54),scale(140),right-scale(70),scale(147)};
            paintRounded(dc,lineBox,scale(7),palette.line,palette.line);
            if(percent>0){
                lineBox.right=lineBox.left+MulDiv(lineBox.right-lineBox.left,percent,100);
                paintRounded(dc,lineBox,scale(7),palette.blue,palette.blue);
            }
        }
        auto row=[&](int y,const wchar_t *text,const wchar_t *detail=L"",int reserve=208){
            int end=right-scale(reserve);
            bool hasDetail=*detail!=L'\0';
            label(dc,{left,scale(y),end,scale(y+(hasDetail?23:34))},text,bold,palette.ink);
            if(hasDetail)label(dc,{left,scale(y+23),end,scale(y+48)},detail,detailFont,palette.muted);
            paintBlock(dc,{left,scale(y+42),right,scale(y+42)+1},palette.line);
        };
        row(198,L"本机已安装");row(251,L"当前应用正在使用");
        frame(dc,189,299);frame(dc,306,versionManagement?492:451);
        label(dc,{left,scale(303),right,scale(337)},
              versionManagement?L"更新记录":L"自动更新",bold,palette.blueText);
        paintBlock(dc,{left,scale(337),right,scale(337)+1},palette.line);
        if(!versionManagement){
            row(350,L"自动检查更新",L"",86);
            row(407,L"后台下载更新",L"",86);
            return;
        }
        for(int i=0;i<2;++i)paintBlock(dc,{left,scale(373+i*36),right,scale(373+i*36)+1},palette.line);
        label(dc,{left,scale(445),right-scale(108),scale(467)},L"卸载闪电输入法",bold,palette.ink);
        label(dc,{left,scale(467),right-scale(108),scale(493)},
              L"默认保留个人词库、剪贴板和设置",detailFont,palette.muted);
    }
    void profileBanner(HDC dc,bool login){
        const int top=scale(64),bottom=scale(login?headingHeight()+28:profileBottom());
        const int cy=(top+bottom)/2;
        const auto sky=dark?RGB(34,52,81):RGB(234,244,255);
        const auto tile=dark?RGB(45,69,106):RGB(209,229,255);
        paintRounded(dc,{left,top,right,bottom},scale(17),sky,sky);
        const int x=left+scale(login?18:85);
        const bool art=right-left>=scale(login?570:505);
        const int limit=right-scale((art?160:4)+(login?74:12));
        auto server=wide(login?account.candidate():account.server());
        if(server.compare(0,8,L"https://")==0)server.erase(0,8);
        auto name=accountText(account.snapshot,"displayName");
        if(name.empty())name=accountText(account.snapshot,"account");
        if(!login){
            const int a=left+scale(17),r=scale(26);
            paintRounded(dc,{a,cy-r,a+2*r,cy+r},2*r,tile,tile);
            label(dc,{a,cy-r,a+2*r,cy+r},L"\uE77B",icons,palette.blueText,DT_CENTER);
        }
        const bool issue=login?formIssue=="maintenance":account.state()=="offline"||account.state()=="error";
        const auto color=issue?palette.gold:dark?RGB(113,224,190):RGB(0,127,91);
        const int edge=limit-scale(91);
        label(dc,{x,cy-scale(25),edge,cy+scale(2)},login?server:name,bold,palette.ink);
        paintRounded(dc,{edge+scale(5),cy-scale(15),edge+scale(13),cy-scale(7)},scale(8),color,color);
        label(dc,{edge+scale(19),cy-scale(25),limit,cy+scale(2)},issue?L"待重试":L"已连接",detailFont,color);
        label(dc,{x,cy+scale(1),limit,cy+scale(25)},login?L"使用此服务器上的账户":server,detailFont,palette.muted);
        if(!art)return;
        for(int i=0;i<3;++i){
            int k=limit+scale(12+46*i),y=cy-scale(14+i*3);
            const auto bg=i==2?palette.blue:palette.bg;
            paintRounded(dc,{k,y+scale(3),k+scale(39),y+scale(39)},scale(11),tile,tile);
            RECT cap{k,y,k+scale(39),y+scale(36)};
            paintRounded(dc,cap,scale(11),bg,bg);
            label(dc,cap,i==0?L"拼":i==1?L"音":L"\uE945",i==2?icons:bold,i==2?palette.onAccent:palette.blueText,DT_CENTER);
        }
    }
    void scopeLabel(HDC dc,int i,int x,int y,int end,int h,const std::wstring &detail){
        const int mid=y+h/2;
        const wchar_t *glyphs[]={L"\uE82D",L"\uE8BD",L"\uE734",L"\uE77F"};
        RECT tile{x,mid-scale(17),x+scale(34),mid+scale(17)};
        paintRounded(dc,tile,scale(10),palette.pale,palette.pale);
        label(dc,tile,glyphs[i],icons,palette.blueText,DT_CENTER);
        label(dc,{x+scale(47),mid-scale(23),end,mid+scale(1)},zapaccountui::scopeNames[i],bold,palette.ink);
        label(dc,{x+scale(47),mid+scale(1),end,mid+scale(23)},detail,detailFont,palette.muted);
    }
    void renderAuth(HDC dc){
        const bool reg=registration();
        label(dc,{left,scale(13),right,scale(58)},L"账户与同步",titleFont,palette.ink);
        profileBanner(dc,true);
        const int x=contentLeft(),end=contentRight(),y=formStart(),gap=formGap();
        auto region=[&](int a,int b)->RECT{return {x,scale(a),end,scale(b)};};
        auto green=dark?RGB(113,224,190):RGB(0,127,91);
        auto red=dark?RGB(255,147,154):RGB(201,36,61);
        if(!reg&&formIssue!="success")
            label(dc,region(y-44,y-9),L"登录闪电输入法",bold,palette.ink);
        if(registrationClosed()){
            label(dc,region(y+23,y+70),L"当前服务器未开放注册",bold,palette.ink);
            label(dc,region(y+74,y+105),L"已有账号可以登录，或联系管理员开通。",normal,palette.muted);
            return;
        }
        if(authUnknown()){
            label(dc,region(y+4,y+30),L"用户名",detailFont,palette.muted);
            label(dc,region(y+31,y+66),windowText(child(window,accountUsername),254),bold,palette.ink);
            paintRounded(dc,region(y+73,y+140),scale(13),dark?RGB(64,50,28):RGB(255,244,225),palette.line);
            label(dc,{x+scale(14),scale(y+76),end,scale(y+105)},L"暂时无法确认注册结果",bold,palette.gold);
            label(dc,{x+scale(14),scale(y+105),end,scale(y+137)},L"请先尝试登录，避免重复注册。密码已清除。",detailFont,palette.gold);
            return;
        }
        const bool success=formIssue=="success";
        if(success){
            paintRounded(dc,region(y-39,y-4),scale(12),dark?RGB(20,59,47):RGB(226,247,238),palette.bg);
            label(dc,{x+scale(13),scale(y-40),end,scale(y-3)},L"✓  注册成功，请使用刚设置的密码登录。",detailFont,green);
        }
        auto field=[&](int id,int pos,const wchar_t *name,bool bad,const std::wstring &hint,COLORREF hintColor){
            if(name)label(dc,region(pos,pos+22),name,bold,palette.ink);
            const bool focus=GetFocus()==child(window,id);
            auto border=bad?red:focus?palette.blue:palette.line;
            auto r=region(pos+24,pos+62);
            paintRounded(dc,r,scale(11),palette.bg,border);
            if(focus){InflateRect(&r,1,1);paintRounded(dc,r,scale(11),palette.bg,border);}
            if(!hint.empty())label(dc,region(pos+63,pos+85),hint,detailFont,bad?red:hintColor);
        };
        auto user=windowText(child(window,accountUsername),254);
        const bool badName=formIssue=="username"||((reg?!zapaccountui::validUser(user):user.empty())&&(formTouched||!user.empty()));
        std::wstring userHint=formIssue=="username"?formNotice:!reg?(badName?L"请输入用户名或已验证的邮箱。":L""):
            !user.empty()&&!badName?L"用户名格式正确":L"3–64 位，以英文字母或数字开头，可含 . _ -";
        field(accountUsername,y,L"用户名",badName,userHint,!user.empty()?green:palette.muted);
        if(reg&&!badName&&!user.empty()){
            RECT check{end-scale(30),scale(y+33),end-scale(10),scale(y+53)};
            paintRounded(dc,check,scale(20),green,green);
            label(dc,check,L"✓",detailFont,palette.onAccent,DT_CENTER);
        }
        const auto n=passwordSize.characters;
        const bool badPassword=formIssue=="credentials"||(!passwordSize.allowed(reg)&&(formTouched||n>0));
        const int pass=y+gap;
        std::wstring help;
        if(formIssue=="credentials")help=formNotice;
        else if(!passwordSize.valid)help=L"密码含有无效字符，请重新输入。";
        else if(reg&&badPassword&&n<12)help=L"还差 "+std::to_wstring(12-n)+L" 个字符，至少需要 12 个。";
        else if(reg&&n>128)help=L"最多 128 个字符，请缩短密码。";
        else if(!reg&&badPassword)help=n?L"密码过长。":L"请输入密码。";
        else if(reg)help=n?L"密码长度符合要求":L"可粘贴密码管理器生成的密码。";
        field(accountPassword,pass,reg?L"密码 · 12–128 个字符":L"密码",badPassword,help,palette.muted);
        if(reg&&n)label(dc,region(pass,pass+22),L"已输入 "+std::to_wstring(n)+L" 个字符",detailFont,
                        badPassword?red:palette.muted,DT_RIGHT);
        const int mail=y+gap*2;
        if(reg){
            if(!account.snapshot.value("mailEnabled",false))
                label(dc,{x+scale(174),scale(mail),end,scale(mail+24)},L"当前服务器未开启邮件找回",detailFont,palette.muted,DT_RIGHT);
            if(showMail()){
                auto bad=formIssue=="email"||!zapaccountui::validMail(windowText(child(window,accountEmail),254));
                field(accountEmail,mail,nullptr,bad,formIssue=="email"?formNotice:bad?L"请输入有效的邮箱地址。":L"",palette.muted);
            }
        }
        if(!formNotice.empty()&&(formIssue=="notice"||formIssue=="maintenance"))
            label(dc,region(formBottom()-36,formBottom()-4),formNotice,detailFont,red);
    }
    void frame(HDC dc,int top,int bottom,int pad=12){
        paintRounded(dc,{left-scale(pad),scale(top),right+scale(pad),scale(bottom)},scale(22),palette.bg,palette.line);
    }
    void serverPanel(HDC dc){
        const bool switching=account.signedIn()&&!account.server().empty();
        const int top=serverTop(),bottom=serverEnd(),x=left+scale(22),end=right-scale(22);
        auto sky=dark?RGB(36,54,84):RGB(231,241,255);
        paintRounded(dc,{left,scale(75),right,scale(top-17)},scale(24),sky,sky);
        const int art=right-scale(right-left>=scale(575)?189:116);
        label(dc,{x,scale(85),art,scale(119)},switching?L"切换服务器":L"连接你的同步服务器",bold,palette.ink);
        if(!switching)label(dc,{x,scale(120),art,scale(149)},L"检测通过后，再输入账户信息。",normal,palette.muted);
        // Draw at the window's actual DPI; keep the address and controls native.
        int cx=right-scale(60),cy=scale((top+58)/2);
        auto tile=[&](int dx,int dy,int w,int h)->RECT{
            return {cx+scale(dx),cy+scale(dy),cx+scale(dx+w),cy+scale(dy+h)};
        };
        if(right-left>=scale(575)){
            label(dc,tile(-83,-44,42,31),L"\uE753",icons,palette.blue,DT_CENTER);
            for(int i=0;i<5;++i)paintRounded(dc,tile(-72+i*12,-10,3,3),scale(3),palette.blue,palette.blue);
            paintRounded(dc,tile(-104,0,51,40),scale(14),palette.line,palette.line);
            paintRounded(dc,tile(-104,-5,51,40),scale(14),palette.bg,palette.bg);
            auto icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101));
            if(icon)DrawIconEx(dc,cx-scale(90),cy+scale(3),icon,scale(24),scale(24),0,nullptr,DI_NORMAL);
        }
        paintRounded(dc,tile(-20,-34,39,69),scale(12),palette.bg,palette.blue);
        label(dc,tile(-20,-28,39,52),L"\uE945",icons,palette.blueText,DT_CENTER);
        paintBlock(dc,tile(-6,28,12,2),palette.blue);
        frame(dc,top,bottom,0);
        auto row=[&](int a,int b)->RECT{return {x,scale(top+a),end,scale(top+b)};};
        label(dc,{x,scale(top+12),x+scale(23),scale(top+49)},L"\uE968",icons,palette.blueText);
        label(dc,{x+scale(31),scale(top+12),end,scale(top+49)},switching?L"新服务器":L"连接服务器",bold,palette.ink);
        bool error=detectDraft&&account.candidateState()=="error";
        label(dc,row(12,49),candidateWorking()?L"检测中":candidateReady()?L"已连接":error?L"检测失败":L"待检测",
              detailFont,error?palette.warning:candidateReady()?(dark?RGB(134,225,193):RGB(9,118,89)):palette.muted,DT_RIGHT);
        label(dc,row(58,89),L"服务器地址",normal,palette.ink);
        auto box=row(98,142);box.right-=scale(133);
        paintRounded(dc,box,scale(14),palette.bg,error?palette.warning:GetFocus()==child(window,accountServerAddress)?palette.blue:palette.line);
        label(dc,{x+scale(10),box.top,x+scale(33),box.bottom},L"\uE72E",icons,palette.muted);
        if(switching)paintRounded(dc,row(200,243),scale(9),dark?RGB(64,52,35):RGB(255,243,220),palette.line);
        else paintBlock(dc,{x,scale(top+222),end,scale(top+222)+1},palette.line);
        if(!switching&&!account.configuring())
            label(dc,{x,scale(bottom-59),end-scale(144),scale(bottom-19)},candidateReady()?L"可以登录或注册了":L"检测通过后继续",detailFont,palette.muted);
    }
    void renderAccount(HDC dc){
        using zapaccountui::Page;
        const auto current=account.page;
        if(authForm()){renderAuth(dc);return;}
        if(current==Page::consent||current==Page::devices||current==Page::home){
            label(dc,{left,scale(13),right-scale(219),scale(58)},current==Page::devices?L"设备管理":L"账户与同步",titleFont,palette.ink);
            profileBanner(dc,false);
            const int y=scopeTop(),bottom=footerTop();
            label(dc,{left,scale(profileBottom()+3),right-scale(110),scale(y-2)},
                  current==Page::devices?L"同步设备":current==Page::home?L"同步范围":L"选择同步内容",bold,palette.ink);
            if(current==Page::consent){
                frame(dc,y-1,scopeEnd()+1,0);
                paintBlock(dc,{left,scale(bottom-11),right,scale(bottom-11)+1},palette.line);
                label(dc,{left,scale(bottom),right-scale(276),scale(bottom+40)},
                      L"已选择 "+std::to_wstring(account.selectionCount())+L" 项",normal,palette.muted);
                return;
            }
        }
        const bool back=current==Page::conflict||current==Page::copies;
        const auto title=current==Page::devices?L"设备管理":current==Page::conflict?L"解决同步冲突":
            current==Page::copies?L"冲突副本补码":current==Page::nativeLogin?L"登录账号":
            current==Page::registration?L"注册账号":current==Page::forgot?L"忘记密码":
            current==Page::password?L"验证本人":current==Page::consent?L"首次同步":L"账户与同步";
        if(current!=Page::devices&&current!=Page::home)label(dc,{left+(back?scale(47):0),scale(17),right,scale(67)},title,titleFont,palette.ink);
        auto rule=[&](int y){paintBlock(dc,{left,scale(y),right,scale(y)+1},palette.line);};
        auto card=[&](int y,int end,const wchar_t *icon){
            paintRounded(dc,{left,scale(y),right,scale(end)},scale(13),accountCardColor(),accountCardColor());
            auto color=accountAccent();
            paintRounded(dc,{left+scale(11),scale(y+16),left+scale(43),scale(y+48)},scale(32),color,color);
            label(dc,{left+scale(11),scale(y+16),left+scale(43),scale(y+48)},icon,bold,palette.onAccent,DT_CENTER);
        };
        auto profile=[&](){
            auto name=accountText(account.snapshot,"account");
            paintRounded(dc,{left,scale(72),left+scale(49),scale(121)},scale(49),palette.blue,palette.blue);
            label(dc,{left,scale(72),left+scale(49),scale(121)},name.empty()?L"云":name.substr(0,1),titleFont,palette.onAccent,DT_CENTER);
            rule(128);
        };
        switch(current){
        case Page::server:serverPanel(dc);break;
        case Page::forgot:
            frame(dc,69,374);
            if(account.snapshot.value("mailEnabled",false))
                paintRounded(dc,{left,scale(140),right,scale(182)},scale(14),palette.bg,GetFocus()==child(window,accountUsername)?palette.blue:palette.line);
            if(account.snapshot.value("mailEnabled",false))
                label(dc,{left,scale(115),right,scale(140)},L"用户名",normal,palette.ink);
            break;
        case Page::password:{
            const int x=contentLeft(),end=contentRight(),y=130+formExtra()/2;
            paintRounded(dc,{x-scale(8),scale(y),end+scale(8),scale(y+255)},scale(18),palette.bg,palette.line);
            paintRounded(dc,{x+scale(16),scale(y+114),end-scale(88),scale(y+156)},scale(12),palette.bg,GetFocus()==child(window,accountPassword)?palette.blue:palette.line);
            break;}
        case Page::switchPending:
            frame(dc,76,427);
            label(dc,{left,scale(124),right,scale(154)},L"切换前有待发资料",bold,palette.gold);break;
        case Page::login:{
            paintRounded(dc,{left,scale(80),right,scale(181)},scale(13),palette.pale,palette.pale);
            label(dc,{left+scale(17),scale(92),right-scale(145),scale(125)},L"在电脑和手机间同步",bold,palette.ink);
            label(dc,{left+scale(17),scale(120),right-scale(145),scale(145)},L"登录后，换台设备也能用熟悉的词库。",detailFont,palette.muted);
            int x=right-scale(144);
            paintRounded(dc,{x,scale(105),x+scale(70),scale(151)},scale(5),palette.pale,palette.blue);
            paintRounded(dc,{x-scale(6),scale(150),x+scale(76),scale(157)},scale(7),palette.blue,palette.blue);
            label(dc,{x,scale(108),x+scale(70),scale(146)},L"ϟ",titleFont,palette.blueText,DT_CENTER);
            paintRounded(dc,{x+scale(91),scale(121),x+scale(120),scale(158)},scale(5),palette.pale,palette.blue);
            label(dc,{x+scale(60),scale(88),x+scale(121),scale(117)},L"☁",bold,palette.blueText,DT_CENTER);
            label(dc,{left,scale(190),right,scale(223)},L"选择同步内容",bold,palette.ink);
            for(int i=0;i<4;++i)rule(225+48*i);
            label(dc,{right-scale(190),scale(326),right,scale(359)},L"不含临时剪贴板记录",detailFont,palette.muted,DT_RIGHT);
            break;}
        case Page::waiting:
            card(81,217,L"↗");break;
        case Page::home:{
            const int yBar=scopeEnd()+9;
            paintRounded(dc,{left,scale(yBar),right,scale(yBar+70)},scale(13),accountCardColor(),accountCardColor());
            if(account.state()=="syncing"){
                const int total=std::max(0,account.snapshot.value("total",0));
                const int done=std::clamp(account.snapshot.value("done",0),0,total);
                RECT bar{left+scale(15),scale(yBar+43),right-scale(15),scale(yBar+51)};
                paintRounded(dc,bar,scale(8),palette.line,palette.line);
                if(total&&done){bar.right=bar.left+MulDiv(bar.right-bar.left,done,total);paintRounded(dc,bar,scale(8),palette.blue,palette.blue);}
            }
            frame(dc,scopeTop(),scopeTop()+(account.native()?4:3)*scopePitch(),0);
            static const char *counts[]={"wordsCount","phrasesCount","favoritesCount","clipboardCount"};
            static const char *states[]={"wordsStatus","phrasesStatus","favoritesStatus","clipboardStatus"};
            for(size_t i=0;i<(account.native()?4u:3u);++i){
                const int y=scopeTop()+static_cast<int>(i)*scopePitch();
                if(i)rule(y);
                std::wstring info=account.enabled(i)?L"已开启":L"仅本机";
                if(account.snapshot.contains(counts[i])&&account.snapshot[counts[i]].is_number_integer())
                    info=std::to_wstring(std::max(0,account.snapshot.value(counts[i],0)))+L" 条";
                const auto category=accountText(account.snapshot,states[i]);
                if(!category.empty())info+=L" · "+category;
                else if(account.enabled(i)&&account.state()=="synced")info+=L" · 已同步";
                else if(account.enabled(i)&&account.state()=="syncing")info+=L" · 正在核对";
                else if(account.enabled(i)&&(account.state()=="offline"||account.state()=="conflict"||account.state()=="recovery"))info+=L" · 待处理";
                scopeLabel(dc,static_cast<int>(i),left+scale(15),scale(y),right-scale(78),scale(scopePitch()),info);
            }
            break;}
        case Page::devices:{
            auto rows=accountDeviceRows();
            if(account.firstSync())rows=Json::array();
            const int top=scopeTop();
            frame(dc,top,top+4*devicePitch(),0);
            if(rows.empty()){
                label(dc,{left,scale(top+62),right,scale(top+98)},account.firstSync()?L"开启同步后可管理设备":L"暂无可用设备信息",bold,palette.ink,DT_CENTER);
                label(dc,{left,scale(top+99),right,scale(top+129)},account.firstSync()?L"当前资料仅保存在本机。":L"请稍后刷新设备列表。",normal,palette.muted,DT_CENTER);
            }
            for(size_t i=0;i<4&&devicePage*4+i<rows.size();++i){
                const int y=top+static_cast<int>(i)*devicePitch();
                if(i)rule(y);
                auto &row=rows[devicePage*4+i];
                RECT tile{left+scale(13),scale(y+devicePitch()/2-18),left+scale(49),scale(y+devicePitch()/2+18)};
                paintRounded(dc,tile,scale(9),palette.pale,palette.pale);
                label(dc,tile,row.value("self",false)?L"\uE7F8":L"\uE772",icons,
                      row.value("revoked",false)?palette.muted:palette.blueText,DT_CENTER);
            }
            if(!rows.empty()&&account.state()!="error"&&account.state()!="offline"){
                auto feedback=accountText(account.snapshot,"message");
                label(dc,{left,scale(footerTop()),right,scale(footerTop()+37)},feedback.empty()?
                      L"撤销后设备停止同步，设备上的已有资料会保留。":feedback,detailFont,palette.muted);
            }
            break;}
        case Page::conflict:{
            card(81,153,L"!");
            auto c=account.conflict();if(!c.is_object())break;
            const int kind=c.value("kind",0);
            label(dc,{left,scale(162),right,scale(184)},kind==1?L"个人词库":kind==3?L"常用短语":L"收藏",bold,palette.ink);
            auto code=accountText(c,"code");if(!code.empty())label(dc,{left,scale(184),right,scale(208)},L"快捷码 / 拼音  "+code,detailFont,palette.muted);
            int middle=left+(right-left)/2;
            paintRounded(dc,{left,scale(209),middle-scale(5),scale(381)},scale(10),palette.bg,account.choice=="local"?palette.blue:palette.line);
            paintRounded(dc,{middle+scale(3),scale(209),right,scale(381)},scale(10),palette.bg,account.choice=="remote"?palette.blue:palette.line);
            label(dc,{left+scale(12),scale(249),middle-scale(12),scale(274)},accountText(c,"localTime"),detailFont,palette.muted);
            label(dc,{middle+scale(14),scale(249),right-scale(12),scale(274)},accountText(c,"remoteTime"),detailFont,palette.muted);
            label(dc,{left+scale(8),scale(430),right,scale(457)},account.keepBoth()?L"另一条将另存为副本。":L"有一端已删除，请明确选择保留或删除。",detailFont,palette.muted);rule(466);
            break;}
        case Page::recovery:
            profile();card(135,233,L"!");frame(dc,245,449);
            label(dc,{left,scale(261),left+scale(95),scale(297)},L"恢复文件",normal,palette.ink);
            paintRounded(dc,{left+scale(88),scale(257),right-scale(120),scale(301)},scale(9),palette.bg,palette.line);
            label(dc,{left,scale(323),left+scale(95),scale(362)},L"恢复码",normal,palette.ink);
            paintRounded(dc,{left+scale(88),scale(319),right-scale(77),scale(362)},scale(9),palette.bg,palette.line);
            label(dc,{left,scale(385),right,scale(434)},L"恢复前不会上传或覆盖资料，本机仍可正常输入。",detailFont,palette.muted);rule(466);break;
        case Page::copies:
            label(dc,{left,scale(78),right,scale(112)},L"为保留的副本补充快捷码后，可继续同步。",normal,palette.ink);
            paintRounded(dc,{left,scale(120),right,scale(289)},scale(10),palette.bg,palette.line);
            label(dc,{left,scale(293),right,scale(318)},L"快捷码",bold,palette.ink);
            paintRounded(dc,{left,scale(321),right,scale(369)},scale(10),palette.bg,palette.line);break;
        }
    }
    void renderSettings(HDC dc){
        if(settingsPage==updatePage){renderUpdate(dc);return;}
        if(settingsPage==accountPage){renderAccount(dc);return;}
        label(dc,{left,scale(17),right-scale(111),scale(67)},settingsTitles[settingsPage],titleFont,palette.ink);
        switch(settingsPage){
        case 0:frame(dc,65,291);frame(dc,302,495);break;
        case 1:frame(dc,267,500);break;
        case 2:frame(dc,67,268);frame(dc,274,403);frame(dc,409,497);break;
        case 3:frame(dc,67,297);frame(dc,305,495);break;
        case 4:frame(dc,143,387);break;
        }
        auto section=[&](int y,const wchar_t *captionText){
            label(dc,{left,scale(y),right,scale(y+34)},captionText,bold,palette.blueText);
            paintBlock(dc,{left,scale(y+34),right,scale(y+34)+1},palette.line);
        };
        auto rowText=[&](int y,const wchar_t *captionText,const wchar_t *help=L"",int reserve=176){
            const bool desc=*help!=L'\0';
            label(dc,{left,scale(y-(desc?8:0)),right-scale(reserve),scale(y+(desc?18:34))},
                  captionText,bold,palette.ink);
            if(desc)label(dc,{left,scale(y+19),right-scale(reserve),scale(y+43)},help,detailFont,palette.muted);
            if(y!=240&&y!=440&&y!=451&&y!=218&&y!=368&&y!=438&&y!=430&&y!=324)
                paintBlock(dc,{left,scale(y+47),right,scale(y+47)+1},palette.line);
        };
        auto value=[&](int y, const wchar_t *s){
            label(dc,{left+scale(201),scale(y),right,scale(y+34)},s,normal,palette.muted,DT_RIGHT);
        };
        switch(settingsPage){
        case 0:
            section(70,L"输入习惯");
            rowText(112,L"默认输入模式",L"",230);rowText(176,L"中文模式下的标点",L"",230);
            rowText(240,L"拼音方案");value(240,L"全拼");
            rowText(312,L"简拼与混拼",L"输入 nh 可以找到“你好”",117);
            rowText(376,L"拼音纠错",L"输入 nihso 时也能找到“你好”",117);
            rowText(440,L"模糊音",L"可逐组选取读音",162);
            break;
        case 1:
            drawAppearancePreview(dc);
            rowText(280,L"主题",L"",248);
            paintRounded(dc,{right-scale(65),scale(334),right,scale(374)},scale(8),palette.bg,palette.line);
            rowText(337,L"候选字号",L"跟随显示器缩放",240);
            rowText(394,settings.vertical?L"每页候选数":L"首行候选数");
            rowText(451,L"候选排列",L"",192);
            break;
        case 2:
            section(72,L"输入切换");
            rowText(112,L"切换中英文",L"",217);
            rowText(165,L"临时输入大写",L"",217);value(165,L"按住 Shift ＋ 字母");
            rowText(218,L"切换中英文标点",L"",217);
            section(273,L"候选操作");
            rowText(315,L"上一页 / 下一页",L"",250);value(315,L"− / = 或 PgUp / PgDn");
            rowText(368,L"展开 / 收起",L"",137);value(368,L"↓ / ↑");
            section(410,L"剪贴板");rowText(438,L"打开快捷浮窗",L"",217);
            break;
        case 3:
            section(72,L"输入学习");
            rowText(112,L"学习我的选词",L"记录普通输入框内明确选中并上屏的完整选词",110);
            rowText(176,L"密码和私密输入",L"识别到私密输入时，禁用学习、个人候选和快捷浮窗",115);
            value(176,L"始终保护");
            rowText(240,L"学习记录",L"清除学习词，保留手动词条",112);
            section(310,L"本地剪贴板");
            rowText(354,L"保存方式",L"只在点击「保存当前文本」时读取纯文本",108);value(354,L"手动保存");
            rowText(430,L"临时记录与收藏",L"临时记录保留 7 天，收藏独立保留",112);
            break;
        case 4:
            paintRounded(dc,{left-scale(12),scale(66),right+scale(12),scale(139)},scale(18),palette.pale,palette.pale);
            if(auto logo=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101)))
                DrawIconEx(dc,left,scale(78),logo,scale(48),scale(48),0,nullptr,DI_NORMAL);
            label(dc,{left+scale(64),scale(72),right,scale(109)},L"闪电输入法　·　Windows x64",bold,palette.ink);
            section(151,L"版本信息");
            rowText(200,L"本机已安装",L"",246);
            rowText(262,L"当前应用已加载",L"接入组件",246);
            rowText(324,L"运行中的输入服务",L"",246);
            paintRounded(dc,{left,scale(397),right,scale(486)},scale(12),palette.pale,palette.pale);
            break;
        }
    }
    void render(HDC dc,RECT area){
        paintBlock(dc,area,palette.bg);
        paintBlock(dc,{0,0,scale(199),height},palette.nav);
        paintBlock(dc,{scale(199),0,scale(199)+1,height},palette.line);
        paintBlock(dc,{scale(19),scale(294),scale(179),scale(294)+1},palette.line);
        if(settingsPage>=0){renderSettings(dc);return;}
        label(dc,{left,scale(17),right-scale(169),scale(67)},snippet?L"常用短语":clip?L"剪贴板":L"个人词库",titleFont,palette.ink);
        paintRounded(dc,{left,scale(78),right,scale(119)},scale(12),palette.bg,
                     GetFocus()==child(window,search)?palette.blue:palette.line);
        POINT center{left+scale(16),scale(97)};
        auto pen=CreatePen(PS_SOLID,scale(1),palette.muted);
        auto oldPen=SelectObject(dc,pen),oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        Ellipse(dc,center.x-scale(6),center.y-scale(6),center.x+scale(6),center.y+scale(6));
        MoveToEx(dc,center.x+scale(4),center.y+scale(4),nullptr);LineTo(dc,center.x+scale(9),center.y+scale(9));
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(pen);
        if(clip&&!favoritePage())label(dc,{left+scale(307),scale(128),right,scale(165)},L"临时记录保留 7 天",detailFont,palette.muted,DT_RIGHT);
        int cardBottom=firstY+std::max(scale(142),static_cast<int>(records.size())*rowHeight);
        cardBottom=std::min(cardBottom,height-scale(message.empty()?51:94));
        paintRounded(dc,{left-scale(3),scale(169),right+scale(3),cardBottom},scale(18),palette.bg,palette.line);
        auto width=right-left;
        if(!clip){
            label(dc,{left+scale(10),scale(173),right,scale(204)},snippet?L"短语":L"词条",detailFont,palette.muted);
            label(dc,{left+width*28/100,scale(173),right,scale(204)},snippet?L"快捷码":L"拼音",detailFont,palette.muted);
            label(dc,{left+width*55/100,scale(173),right,scale(204)},snippet?L"状态":L"来源",detailFont,palette.muted);
            label(dc,{right-scale(84),scale(173),right,scale(204)},L"操作",detailFont,palette.muted);
        }
        if(!ready||records.empty()){
            std::wstring statement=loading?L"正在读取…":!ready?L"无法读取本机资料":
                (!page().query.empty()||!page().id.empty())?L"没有匹配的记录":
                clip?(favoritePage()?L"还没有收藏。点星标可另存一份。":L"还没有记录。点击「保存当前文本」开始。"):
                snippet?L"还没有短语。点击「添加短语」开始。":L"还没有词条。点击「添加词条」开始。";
            label(dc,{left,firstY+scale(42),right,firstY+scale(92)},statement,normal,palette.muted,DT_CENTER);
        }
        for(size_t i=0;ready&&i<records.size()&&i<pageSize;++i){
            int y=firstY+static_cast<int>(i)*rowHeight;
            auto &row=records.at(i);
            if(selected(row,i))paintRounded(dc,{left,y,right,y+rowHeight},scale(9),palette.pale,palette.pale);
            if(i+1<records.size())paintBlock(dc,{left+scale(8),y+rowHeight-1,right-scale(8),y+rowHeight},palette.line);
            if(clip){
                label(dc,{left+scale(10),y+rowHeight/2,right-scale(140),y+rowHeight-scale(3)},
                      age(row.value("created",uint64_t{}),row.value("expires",uint64_t{})),detailFont,palette.muted);
            }else{
                auto spell=field(row,"spelling");
                if(spell.empty())spell=field(row,"code");
                label(dc,{left+width*28/100,y,left+width*54/100,y+rowHeight},spell,normal,palette.muted);
                label(dc,{left+width*55/100,y,right-scale(130),y+rowHeight},
                    snippet?(spell.empty()?L"待补码":L"已设置"):row.value("learned",false)?L"输入学习":L"手动添加",detailFont,palette.muted);
            }
        }
        paintBlock(dc,{left,height-scale(51),right,height-scale(50)},palette.line);
        auto footer=snippet?L"输入快捷码后选择所需短语":clip?(favoritePage()?L"收藏独立保存，长期保留":L"收藏会另存一份，长期保留"):
                     L"共 "+std::to_wstring(count)+L" 个词条";
        int end=right-scale(142);
        if(total>pageSize||page().part)end=right-scale(307);
        if(message.empty()&&!page().id.empty()){
            label(dc,{left+scale(108),height-scale(46),end,height-scale(7)},L"当前显示定位结果",detailFont,palette.muted);
        }else label(dc,{left,height-scale(46),end,height-scale(7)},footer,detailFont,palette.muted);
        if(!message.empty())paintRounded(dc,{left,height-scale(94),right,height-scale(55)},
                                          scale(10),palette.notice,palette.notice);
    }
    void paint(HWND hwnd){
        PAINTSTRUCT ps{};auto target=BeginPaint(hwnd,&ps);
        RECT area{};GetClientRect(hwnd,&area);
        auto dc=CreateCompatibleDC(target);
        auto bitmap=CreateCompatibleBitmap(target,area.right,area.bottom);
        auto use=dc&&bitmap?dc:target;
        auto old=use==dc?SelectObject(dc,bitmap):nullptr;
        if(hwnd==window)render(use,area);else renderDialog(use,area);
        if(old){BitBlt(target,0,0,area.right,area.bottom,dc,0,0,SRCCOPY);SelectObject(dc,old);}
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
        EndPaint(hwnd,&ps);
    }
    void layoutDialog(){
        if(!dialog)return;
        RECT area{};GetClientRect(dialog,&area);
        const int x=scale(24),y=area.bottom-scale(58);
        put(dialog,dlgCancel,area.right-scale(224),y,scale(87),scale(37));
        put(dialog,dlgSave,area.right-scale(127),y,scale(103),scale(37));
        put(dialog,dlgDuplicate,x,y,scale(138),scale(37),!duplicateId.empty());
        if(dialogEdit){
            put(dialog,dlgText,x+scale(71),scale(49),area.right-2*x-scale(79),
                dialogSnippet?scale(110):dialogWord?scale(28):area.bottom-scale(150));
            if(dialogWord)put(dialog,dlgCode,x+scale(71),scale(dialogSnippet?184:104),area.right-2*x-scale(79),scale(28));
        }
        for(int id:{dlgText,dlgCode,dlgSave,dlgCancel,dlgDuplicate})
            if(child(dialog,id))enable(dialog,id,!dialogSaving);
        InvalidateRect(dialog,nullptr,FALSE);
    }
    void renderDialog(HDC dc,RECT area){
        paintBlock(dc,area,palette.bg);
        int x=scale(24),end=area.right-x;
        if(dialogEdit){
            int textEnd=dialogSnippet?scale(166):dialogWord?scale(83):area.bottom-scale(94);
            paintRounded(dc,{x+scale(61),scale(42),end,textEnd},scale(14),palette.bg,
                GetFocus()==child(dialog,dlgText)?palette.blue:palette.line);
            label(dc,{x,scale(42),x+scale(61),scale(80)},dialogSnippet?L"短语":dialogWord?L"词条":L"文本",normal,palette.ink);
            if(dialogWord){
                int codeY=dialogSnippet?176:96;
                paintRounded(dc,{x+scale(61),scale(codeY),end,scale(codeY+42)},scale(14),palette.bg,GetFocus()==child(dialog,dlgCode)?palette.blue:palette.line);
                label(dc,{x,scale(codeY),x+scale(61),scale(codeY+42)},dialogSnippet?L"快捷码":L"拼音",normal,palette.ink);
            }
            auto note=dialogSaving?L"正在保存…":dialogNote.empty()&&dialogWord?
                (dialogSnippet?L"快捷码支持英文字母、数字和单引号。":L"请核对读音，音节之间用空格分隔。"):dialogNote;
            int y=area.bottom-scale(94);
            label(dc,{x,y,end,area.bottom-scale(68)},note,detailFont,
                dialogNote.empty()?palette.muted:palette.warning);
        }else{
            auto old=SelectObject(dc,normal);
            SetBkMode(dc,TRANSPARENT);SetTextColor(dc,palette.ink);
            RECT block{x,scale(25),end,area.bottom-scale(68)};
            DrawTextW(dc,dialogDetails.c_str(),static_cast<int>(dialogDetails.size()),&block,
                DT_NOPREFIX|DT_WORDBREAK|DT_EDITCONTROL);
            SelectObject(dc,old);
        }
        paintBlock(dc,{x,area.bottom-scale(67),end,area.bottom-scale(67)+1},palette.line);
    }
    void openDialog(){
        auto h=scale(dialogEdit?(dialogWord&&!dialogSnippet?244:344):190),w=scale(490);
        RECT wh{0,0,w,h};
        AdjustWindowRectExForDpi(&wh,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME|WS_EX_CONTROLPARENT,dpi);
        RECT owner{};GetWindowRect(window,&owner);
        w=wh.right-wh.left;h=wh.bottom-wh.top;
        dialog=CreateWindowExW(WS_EX_DLGMODALFRAME|WS_EX_CONTROLPARENT,dialogClass,dialogTitle.c_str(),
             WS_CAPTION|WS_SYSMENU,owner.left+(owner.right-owner.left-w)/2,
             owner.top+(owner.bottom-owner.top-h)/2,w,h,window,nullptr,GetModuleHandleW(nullptr),this);
        if(!dialog)throw std::runtime_error("management dialog");
        BOOL attribute=dark;
        DwmSetWindowAttribute(dialog,DWMWA_USE_IMMERSIVE_DARK_MODE,&attribute,sizeof(attribute));
        if(dialogEdit){
            input(dialog,dlgText,originalText,dialogWord&&!dialogSnippet?128:maxClipboard,!dialogWord||dialogSnippet);
            if(dialogWord)input(dialog,dlgCode,originalCode,128);
        }
        button(dialog,dlgCancel,L"取消");
        const bool revoke=dialogTitle==L"撤销设备授权？";
        const auto accept=dialogTitle.find(L"关闭")==0?L"确认关闭":dialogTitle.find(L"开启")==0?L"确认开启":L"确认";
        button(dialog,dlgSave,dialogEdit?L"保存":revoke?L"继续验证":accept);
        button(dialog,dlgDuplicate,L"查看已有词条");
        layoutDialog();
        EnableWindow(window,FALSE);ShowWindow(dialog,SW_SHOW);
        SetFocus(child(dialog,dialogEdit?dlgText:dlgCancel));
    }
    void openEdit(Json row){
        editing=std::move(row);
        dialogEdit=true;dialogSnippet=editing.is_null()?snippet:editing.value("kind","")=="snippet";
        dialogWord=dialogSnippet||editing.is_null()||editing.value("kind","")=="word";
        dialogSaving=false;dialogNote.clear();duplicateId.clear();confirm={};
        originalText=editing.is_null()?L"":field(editing,"text");
        originalCode=editing.is_null()?L"":field(editing,"spelling");
        if(!editing.is_null()&&originalCode.empty())originalCode=field(editing,"code");
        dialogTitle=dialogSnippet?(editing.is_null()?L"添加短语":L"编辑短语"):
            editing.is_null()?L"添加词条":dialogWord?L"编辑词条":L"编辑文本";
        openDialog();
    }
    void confirmDialog(std::wstring title,std::wstring details,std::function<void()> action){
        dialogEdit=false;dialogSnippet=false;dialogSaving=false;duplicateId.clear();dialogNote.clear();
        dialogTitle=std::move(title);dialogDetails=std::move(details);confirm=std::move(action);
        openDialog();
    }
    void closeDialog(bool check){
        if(!dialog||dialogSaving)return;
        if(check&&dialogEdit&&(windowText(child(dialog,dlgText),maxClipboard)!=originalText||
             (dialogWord&&windowText(child(dialog,dlgCode),128)!=originalCode))&&
           MessageBoxW(dialog,L"修改尚未保存。确定放弃此处修改？",L"放弃修改",
               MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
        if(historyDirty)PostMessageW(window,history::changed,0,0);
        HWND closing=dialog;
        dialog=nullptr;
        EnableWindow(window,TRUE);
        DestroyWindow(closing);
        SetActiveWindow(window);
        SetFocus(child(window,settingsPage==accountPage?settingsNav+accountPage:settingsPage>=0?settingsAction:search));
        editing=nullptr;originalText.clear();originalCode.clear();confirm={};
    }
    void commitDialog(){
        if(!dialog||dialogSaving)return;
        if(!dialogEdit){
            auto doIt=std::move(confirm);
            closeDialog(false);
            if(doIt)doIt();
            return;
        }
        auto value=windowText(child(dialog,dlgText),maxClipboard);
        auto code=dialogWord?windowText(child(dialog,dlgCode),128):L"";
        const bool validValue=std::any_of(value.begin(),value.end(),[](wchar_t c){return !iswspace(c);});
        if(!validValue||(dialogWord&&code.find_first_not_of(L" \r\t\n")==std::wstring::npos)){
            dialogNote=dialogSnippet?L"请填写短语和快捷码。":dialogWord?L"请填写词条和拼音。":L"请输入要保存的文本。";
            layoutDialog();return;
        }
        try{
            Json op={{"op",editing.is_null()?"add":"edit"},{"text",utf8(value)}};
            if(dialogWord)op["code"]=utf8(code);
            if(editing.is_null())op["kind"]=dialogSnippet?"snippet":"word";
            else{op["id"]=editing.at("id");op["rev"]=editing.at("rev");}
            dialogSaving=true;duplicateId.clear();layoutDialog();
            mutate(Task::edit,std::move(op),dialogSnippet?L"已保存短语。":dialogWord?L"已保存词条。":L"已更新这份文本。");
        }catch(...){
            dialogNote=L"无法保存当前字符，请检查后重试。";
            dialogSaving=false;layoutDialog();
        }
    }
    Json withRow(const char *op,const Json &row){
        return {{"op",op},{"id",row.at("id")},{"rev",row.at("rev")}};
    }
    void remove(const Json &row){
        auto query=withRow("delete",row);
        if(!clip&&!snippet){
            mutate(Task::mutation,std::move(query),L"已删除记录。");
            return;
        }
        auto summary=oneLine(field(row,"text"));
        std::wstring title=snippet?L"删除这条短语？":favoritePage()?L"删除这份收藏？":L"删除这条临时记录？";
        confirmDialog(title,L"「"+summary+L"」\n\n只删除当前所选的这份文本。",
            [this,query=std::move(query)]{mutate(Task::mutation,query,L"已删除这份文本。");});
    }
    void rowMenu(const Json &row,int index){
        auto handle=CreatePopupMenu();
        if(!handle)return;
        struct Menu { HMENU h; ~Menu(){DestroyMenu(h);} } guard{handle};
        if(clip||!row.value("learned",false))AppendMenuW(handle,MF_STRING,1,L"编辑");
        AppendMenuW(handle,MF_STRING,2,!clip&&row.value("learned",false)?L"删除学习记录":L"删除");
        RECT rect{};GetWindowRect(child(window,rowBase+index*3+2),&rect);
        auto choice=TrackPopupMenuEx(handle,TPM_RIGHTALIGN|TPM_TOPALIGN|TPM_RETURNCMD|TPM_NONOTIFY,
            rect.right,rect.bottom,window,nullptr);
        if(busy||!ready||index>=static_cast<int>(records.size())||records.at(index)!=row)return;
        if(choice==1){
            auto query=withRow("get",row);
            send(Task::get,[query=std::move(query),profile=libraryProfile]{return request(query,profile);});
        }else if(choice==2)remove(row);
    }
    void handleRow(int id){
        int index=(id-rowBase)/3;
        if(!ready||index>=static_cast<int>(records.size()))return;
        auto row=records.at(index);
        highlight=row.at("id").get<std::string>();
        switch((id-rowBase)%3){
        case 0:{
            if(favoritePage()||snippet)return;
            bool pin=!row.value("pinned",false);
            auto query=withRow("pin",row);query["pinned"]=pin;
            mutate(Task::mutation,std::move(query),pin?L"已置顶。":L"已取消置顶。");
            break;
        }
        case 1:{
            if(!clip||favoritePage())return;
            auto favorite=row.value("favorite","");
            if(!favorite.empty()){findId(std::move(favorite),true,2);return;}
            mutate(Task::mutation,withRow("favorite",row),L"已另存到收藏夹。");
            break;
        }
        case 2:rowMenu(row,index);layout();break;
        }
    }
    void command(HWND hwnd,int id,int notification){
        if(hwnd==dialog){
            // A confirmation destroys its own button and restores focus to the
            // TSF edit. Finish dispatching the button click first. Posting to
            // this dialog also discards the action if it has since closed.
            if(id==dlgSave&&notification==BN_CLICKED){
                if(dialogEdit)commitDialog();
                else if(!PostMessageW(hwnd,confirmMessage,0,0))
                    throw std::runtime_error("queue confirmation");
            }
            if(id==dlgCancel)closeDialog(true);
            if(id==dlgDuplicate&&!duplicateId.empty()){
                auto duplicate=duplicateId;
                closeDialog(false);findId(std::move(duplicate),false,0,snippet);
            }
            return;
        }
        if(settingsPage==updatePage&&busy&&updatePassive&&notification==BN_CLICKED){
            const auto ctrl=child(window,id);
            if(ctrl&&IsWindowEnabled(ctrl)&&IsWindowVisible(ctrl)&&
               (id==wordNav||id==clipNav||id==snippetNav||id==accountFooter||(id>=settingsNav&&id<settingsNav+settingsCount)||
                (id>=updateAction&&id<=updateNext)))deferredUpdateClick=id;
            return;
        }
        if(id>=settingsNav&&id<settingsNav+settingsCount&&notification==BN_CLICKED){
            openSettingsPage(id-settingsNav);return;
        }
        if(id>=accountFooter&&id<=accountEnd){accountCommand(id,notification);return;}
        if(id>=updateAction&&id<=updateNext){updateCommand(id,notification);return;}
        if(id>=settingsAction&&id<=374){settingsCommand(id,notification);return;}
        if(settingsPage>=0&&id!=wordNav&&id!=clipNav&&id!=snippetNav)return;
        if(id==search&&notification==EN_CHANGE&&!internal){
            page().query=windowText(child(window,search),256);page().part=0;page().id.clear();
            ready=false;
            if(busy)deferred=true;
            SetTimer(window,searchTimer,180,nullptr);layout();
            return;
        }
        if((busy&&!loading)||dialog)return;
        if(id==wordNav||id==clipNav||id==snippetNav){switchPage(id==clipNav,0,false,id==snippetNav);return;}
        if(id>=tab0&&id<=tab2){switchPage(clip,static_cast<size_t>(id-tab0),true,snippet);return;}
        if(busy)return;
        if(settingsPage<0&&!libraryProfile.empty()&&libraryProfile!=database()){
            setMessage(L"账号资料已切换，请重新操作。",true);refresh();return;
        }
        if(id>=rowBase&&id<rowBase+pageSize*3){handleRow(id);return;}
        switch(id){
        case primary:
            if(clip){
                pendingNotice=L"已保存当前文本。";
                auto sequence=GetClipboardSequenceNumber();
                send(Task::clipboard,[sequence,profile=libraryProfile]{return history::save(sequence,profile);});
            }else openEdit(nullptr);
            break;
        case retry:refresh();break;
        case previous:if(page().part){--page().part;refresh();}break;
        case next:if((page().part+1)*pageSize<total){++page().part;refresh();}break;
        case locate:
            if(!page().id.empty())switchPage(clip,page().tab,true,snippet);
            else switchPage(true,2,true);
            break;
        case undo:if(!undoToken.empty())mutate(Task::revert,{{"op","undo"},{"token",undoToken}},L"已撤销本次操作。");break;
        case clearRecords:{
            if(!ready||favoritePage()||snippet||(clip?localCount:learned)==0)break;
            std::wstring action=clip?L"清空 ":L"清除 ";
            std::wstring title=action+std::to_wstring(clip?localCount:learned)+(clip?L" 条临时记录？":L" 条学习记录？");
            auto details=clip?L"将移除本机临时记录，其中有 "+std::to_wstring(localPins)+L" 条已置顶。\n\n收藏与系统剪贴板会保留。此操作无法撤销。":
                L"将清除所有学习记录，包括已置顶的学习词。\n\n保留 "+std::to_wstring(count>=learned?count-learned:0)+L" 个手动词条。此操作不限于搜索结果。";
            auto query=Json{{"op",clip?"history_clear":"clear"},{"kind",clip?"clip":"word"},{"version",version}};
            auto success=clip?L"已清空临时记录，收藏仍在。":L"已清除 "+std::to_wstring(learned)+L" 条学习记录。";
            confirmDialog(std::move(title),std::move(details),[this,query,success=std::move(success)]{
                mutate(Task::clear,query,success);
            });
            break;
        }
        }
    }

    bool editingAccount()const{
        if(settingsPage!=accountPage)return false;
        if(!recoveryFile.empty()||authRequest||submitted)return true;
        for(int id:{accountUsername,accountEmail,accountPassword,accountRecoveryCode,accountCopyCode}){
            HWND ctrl=GetDlgItem(window,id);
            if(IsWindowVisible(ctrl)&&GetWindowTextLengthW(ctrl))return true;
        }
        return account.page==zapaccountui::Page::server&&
            SendDlgItemMessageW(window,accountServerAddress,EM_GETMODIFY,0,0)!=0;
    }
    void followEntry(){
        if(!pendingEntry)return;
        if(IsIconic(window))ShowWindow(window,SW_RESTORE);
        HWND front=GetLastActivePopup(window);
        if(dialog||!IsWindowEnabled(window)||editingAccount()||fontDragging||closeAfterDiscard||
           (activeNav==545&&fluent::publish&&!fluent::publish(window,-1,1,nullptr))){
            pendingEntry.reset();
            SetForegroundWindow(dialog?dialog:front);
            return;
        }
        // Settings reads own a copy of sessionInfo containing a borrowed handle.
        // Wait for completion before retiring that handle. Newest intent wins.
        if(busy||(settingsPage==accountPage&&((accountBusy&&!accountPassive)||candidateWorking())))return;
        auto request=std::move(pendingEntry);
        SetForegroundWindow(window);
        if(request->models){
            if(activeNav!=545)openSettingsPage(3,545);
            return;
        }
        if(request->general){
            if(settingsPage!=0)openSettingsPage(0);
            SetFocus(child(window,settingsNav));
            return;
        }
        entrySource.reset(request->source.h);
        request->source.h=nullptr;
        sessionInfo=std::move(request->info);
        if(sessionInfo.value("history",false)){openSettingsPage(3,541);return;}
        auto &target=pages[request->clipboard?1:0];
        target.query=std::move(request->query);
        target.id.clear();target.part=0;
        highlight.clear();setMessage(L"");
        switchPage(request->clipboard,0,true);
    }
    LRESULT handle(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        const bool main=hwnd==window;
        switch(msg){
        case zapset::recordedAssistant:
            if(main&&settingsPage==2&&GetPropW(hwnd,L"ZapIME.RecordShortcut")&&fluent::publish)
                fluent::publish(hwnd,-3,static_cast<int>(w),nullptr);
            return 0;
        case instance::activate:{
            if(!main||closeAfterDiscard||!GetPropW(hwnd,instance::ready))return 0;
            auto incoming=instance::receive(reinterpret_cast<HWND>(w));
            if(!incoming)return 0;
            // A delayed duplicate launch must not undo a subsequent user click.
            bool activateOnly=incoming->general&&settingsPage==0;
            if(!PostMessageW(window,activateOnly?focusOnly:focusRequest,0,0))return 0;
            if(activateOnly)pendingEntry.reset();
            else pendingEntry=std::move(incoming);
            return 1;
        }
        case focusOnly:
            if(main){
                if(IsIconic(window))ShowWindow(window,SW_RESTORE);
                SetForegroundWindow(GetLastActivePopup(window));
            }
            return 0;
        case focusRequest:if(main)followEntry();return 0;
        case fluent::update:if(main)publishView();return 0;
        case history::changed:
            if(main&&clipVisible()){
                if(w&&!highlight.empty())newHistory=true;
                if(dialog||busy){historyDirty=true;return 0;}
                historyDirty=false;
                refresh();
            }
            return 0;
        case WM_CREATE:if(main)create();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint(hwnd);return 0;
        case WM_ACTIVATE:
            if(main&&LOWORD(w)==WA_INACTIVE)maskPassword();
            break;
        case WM_SIZE:
            if(w!=SIZE_MINIMIZED){if(main)layout();else layoutDialog();}
            return 0;
        case WM_HSCROLL:
            if(main&&reinterpret_cast<HWND>(l)==child(window,333))sliderChanged(w);
            return 0;
        case WM_GETMINMAXINFO:
            if(main){
                auto info=reinterpret_cast<MINMAXINFO*>(l);
                info->ptMinTrackSize={scale(747),scale(578)};
                return 0;
            }
            break;
        case WM_DPICHANGED:{
            dpi=HIWORD(w);theme();
            auto rect=reinterpret_cast<const RECT*>(l);
            SetWindowPos(hwnd,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,
                         SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE:case WM_THEMECHANGED:
            if(main){theme();layout();layoutDialog();}
            return 0;
        case WM_COMMAND:command(hwnd,LOWORD(w),HIWORD(w));return 0;
        case WM_DRAWITEM:drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));return TRUE;
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:{
            auto dc=reinterpret_cast<HDC>(w);
            int id=GetDlgCtrlID(reinterpret_cast<HWND>(l));
            SetTextColor(dc,palette.ink);SetBkColor(dc,palette.bg);
            if(id==settingsStatus){
                SetTextColor(dc,settingsRetryable?palette.warning:palette.blueText);
                return reinterpret_cast<LRESULT>(brush);
            }
            if(id==374||id==373){
                SetBkColor(dc,palette.pale);SetDCBrushColor(dc,palette.pale);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id==updateTitle||id==updateDetail||id==updateProgress){
                auto bg=updateCardColor();SetBkColor(dc,bg);SetDCBrushColor(dc,bg);
                if(id==updateDetail)SetTextColor(dc,palette.muted);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id==updateChecked)SetTextColor(dc,updateCommandError?palette.warning:palette.muted);
            if(id>=accountStatus&&id<=accountName){
                const auto page=account.page;
                bool inCard=(page==zapaccountui::Page::login&&id==accountStatus)||
                    ((page==zapaccountui::Page::waiting||page==zapaccountui::Page::home||
                      page==zapaccountui::Page::conflict||page==zapaccountui::Page::recovery)&&
                     (id==accountStatus||id==accountMessage));
                if(id==accountStatus)SetTextColor(dc,accountAccent());
                if(id==accountMessage){
                    auto candidateForm=page==zapaccountui::Page::server||page==zapaccountui::Page::nativeLogin||
                        page==zapaccountui::Page::registration||page==zapaccountui::Page::forgot;
                    if(candidateForm&&account.candidateState()=="error"&&detectDraft)SetTextColor(dc,palette.warning);
                    else if(candidateForm&&candidateReady())SetTextColor(dc,dark?RGB(135,221,178):RGB(26,129,83));
                    else SetTextColor(dc,palette.muted);
                }
                if(inCard){auto bg=accountCardColor();SetBkColor(dc,bg);SetDCBrushColor(dc,bg);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));}
            }
            if(id==accountProgress){
                auto bg=accountCardColor();SetBkColor(dc,bg);SetDCBrushColor(dc,bg);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id>=accountRowInfo&&id<accountRowInfo+4)SetTextColor(dc,palette.muted);
            if(id==accountDisclosure){
                if(account.page==zapaccountui::Page::server&&account.signedIn()){
                    auto bg=dark?RGB(64,52,35):RGB(255,243,220);
                    SetBkColor(dc,bg);SetDCBrushColor(dc,bg);SetTextColor(dc,palette.gold);
                    return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
                }
                SetTextColor(dc,palette.muted);
            }
            if(id==updateHistoryResult0||id==updateHistoryResult1){
                auto value=windowText(reinterpret_cast<HWND>(l),280);
                if(value.find(L"失败")!=std::wstring::npos||value.find(L"回退")!=std::wstring::npos)
                    SetTextColor(dc,palette.gold);
                else if(value==L"正在使用")SetTextColor(dc,dark?RGB(137,220,180):RGB(24,122,91));
                else SetTextColor(dc,palette.muted);
            }
            if(id==status){
                SetTextColor(dc,warning?RGB(255,216,204):RGB(248,250,253));
                SetBkColor(dc,palette.notice);SetDCBrushColor(dc,palette.notice);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id>=summaryBase&&id<summaryBase+pageSize){
                size_t i=static_cast<size_t>(id-summaryBase);
                if(ready&&i<records.size()&&selected(records.at(i),i)){
                    SetBkColor(dc,palette.pale);SetDCBrushColor(dc,palette.pale);
                    return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
                }
            }
            return reinterpret_cast<LRESULT>(brush);
        }
        case WM_TIMER:
            if(main&&w==searchTimer){KillTimer(hwnd,searchTimer);refresh();}
            if(main&&w==expiryTimer&&settingsPage<0&&clip&&!dialog&&!busy&&ready)refresh();
            if(main&&w==updateTimer&&settingsPage==updatePage&&!dialog&&!busy)readUpdates(true);
            if(main&&w==accountTimer&&!dialog&&!accountBusy&&(account.modern()||account.state()!="unconfigured")&&
               (accountVisited||account.signedIn()||account.state()=="waiting"))accountRequest({{"op","status"}},true);
            return 0;
        case readyMessage:if(main){complete();if(historyDirty&&!busy&&!dialog)PostMessageW(window,history::changed,0,0);if(pendingEntry)PostMessageW(window,focusRequest,0,0);}return 0;
        case accountReadyMessage:if(main){completeAccount();if(pendingEntry)PostMessageW(window,focusRequest,0,0);}return 0;
        case confirmMessage:if(hwnd==dialog&&!dialogEdit)commitDialog();return 0;
        case WM_CLOSE:if(main){
                if(dialog)return 0;
                // The XAML island owns model drafts. Ask it before abandoning one.
                if(activeNav==545&&fluent::publish&&!fluent::publish(window,-1,0,nullptr))return 0;
                if(accountBusy&&!accountPassive)return 0;
                if(account.candidateState()=="signingIn"||account.candidateState()=="registering"||
                    account.candidateState()=="sendingReset")return 0;
                if(account.configuring()||account.candidateState()=="detecting"){
                    closeAfterDiscard=true;discardConfigure();return 0;
                }
                DestroyWindow(hwnd);
            }else closeDialog(true);return 0;
        case WM_DESTROY:
            if(main){
                if(fluent::publish)fluent::publish(nullptr,0,0,nullptr);
                RemovePropW(hwnd,instance::ready);
                clearRecovery();clearPassword();KillTimer(hwnd,searchTimer);KillTimer(hwnd,expiryTimer);KillTimer(hwnd,updateTimer);KillTimer(hwnd,accountTimer);PostQuitMessage(0);
            }
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);break;
        }
        return DefWindowProcW(hwnd,msg,w,l);
    }
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto *self=reinterpret_cast<Manager*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            auto *create=reinterpret_cast<const CREATESTRUCTW*>(l);
            self=static_cast<Manager*>(create->lpCreateParams);
            if(!create->hwndParent)self->window=hwnd;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->handle(hwnd,msg,w,l);}
        catch(...){
            if(msg==WM_CREATE)return -1;
            if(msg!=WM_PAINT&&msg!=WM_NCDESTROY)
                try{self->setMessage(L"操作未完成，请重试。",true);}catch(...){}
            return DefWindowProcW(hwnd,msg,w,l);
        }
    }
public:
    Manager(bool clipboard,const std::wstring &query,const Json &session):sessionInfo(session),clip(clipboard){
        page().query=query.substr(0,256);
        if(session.value("general",false))settingsPage=0;
        if(session.value("history",false)){journalNav=541;settingsPage=3;}
        if(session.value("models",false)){journalNav=545;settingsPage=3;}
    }
    static inline Manager *owner=nullptr;
    int start(){
        owner=this;
        fluent::dispatch=[](int id,const wchar_t *value){if(owner)owner->onFluent(id,value);};
        return fluent::launch([](fluent::Publish){return owner->run();});
    }
    ~Manager(){
        owner=nullptr;fluent::dispatch=nullptr;
        for(const char *key:{"code","password"})if(deferredAccount&&deferredAccount->contains(key)&&(*deferredAccount)[key].is_string()){
            auto &secret=(*deferredAccount)[key].get_ref<std::string&>();
            if(!secret.empty())SecureZeroMemory(secret.data(),secret.size());
        }
        accountWorker.reset();
        worker.reset();
        for(auto font:{normal,detailFont,bold,titleFont,icons})if(font)DeleteObject(font);
        if(brush)DeleteObject(brush);
    }
    int run(){
        for(auto name:{managerClass,dialogClass}){
            WNDCLASSEXW data{sizeof(data)};
            data.lpfnWndProc=proc;data.hInstance=GetModuleHandleW(nullptr);data.lpszClassName=name;
            data.hIcon=LoadIconW(data.hInstance,MAKEINTRESOURCEW(101));
            data.hIconSm=static_cast<HICON>(LoadImageW(data.hInstance,MAKEINTRESOURCEW(101),IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
            data.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            if(!RegisterClassExW(&data))return 1;
        }
        auto display=GetDpiForSystem();
        if(!CreateWindowExW(WS_EX_CONTROLPARENT,managerClass,L"闪电输入法",
            WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,
            MulDiv(1010,display,96),MulDiv(705,display,96),nullptr,nullptr,GetModuleHandleW(nullptr),this))return 1;
        if(!SetPropW(window,instance::ready,reinterpret_cast<HANDLE>(1))){DestroyWindow(window);return 1;}
        ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);
        SetFocus(child(window,settingsPage==0?settingsNav:search));
        MSG msg{};
        BOOL ok;
        while((ok=GetMessageW(&msg,nullptr,0,0))>0){
            if(dialog&&settingsPage==accountPage&&msg.message==WM_KEYDOWN&&msg.wParam==VK_ESCAPE){
                PostMessageW(dialog,WM_COMMAND,dlgCancel,0);continue;
            }
            bool islandKey=!dialog&&fluent::publish&&
                msg.message>=WM_KEYFIRST&&msg.message<=WM_KEYLAST&&msg.hwnd&&
                (GetParent(msg.hwnd)!=window||GetDlgCtrlID(msg.hwnd)<=0||GetDlgCtrlID(msg.hwnd)>accountEnd);
            if(islandKey){TranslateMessage(&msg);DispatchMessageW(&msg);continue;}
            if(!dialog&&settingsPage==accountPage&&authKey(msg))continue;
            if(!dialog&&settingsPage==accountPage&&msg.message==WM_KEYDOWN&&msg.wParam==VK_RETURN){
                auto focus=GetFocus();
                if(focus==child(window,accountServerAddress)||focus==child(window,accountUsername)||
                   focus==child(window,accountPassword)||focus==child(window,accountEmail)){
                    const int id=focus==child(window,accountServerAddress)?accountDetect:accountPrimary;
                    auto button=child(window,id);
                    if(button&&IsWindowVisible(button)&&IsWindowEnabled(button))
                        PostMessageW(window,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(button));
                    continue;
                }
            }
            // Leave text keys available to the active TSF service. Route
            // only the window's focus traversal through the dialog manager.
            if(msg.message==WM_KEYDOWN&&msg.wParam==VK_TAB&&IsDialogMessageW(dialog?dialog:window,&msg))continue;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        return ok<0?1:static_cast<int>(msg.wParam);
    }
};
}

int runManager(bool clipboard,const std::wstring &query,const Json &session,HANDLE handoff){
    if(FAILED(OleInitialize(nullptr)))return 1;
    struct Ole { ~Ole(){OleUninitialize();} } ole;
    try{
        instance::Gate gate;
        const int result=gate.enter(managerClass,handoff,session.value("models",false));
        if(result<=0)return result==0?0:1;
        return Manager(clipboard,query,session).start();
    }catch(...){return 1;}
}
}
