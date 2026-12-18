// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "Library.h"
#include "Settings.h"
#include "SettingsDialog.h"
#include "Version.h"
#include "UpdateClient.h"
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

namespace zaplib {
namespace {
constexpr UINT readyMessage=WM_APP+192;
constexpr UINT_PTR searchTimer=1, expiryTimer=2, updateTimer=3;
constexpr wchar_t managerClass[]=L"ZapIME.LibraryManager", dialogClass[]=L"ZapIME.LibraryDialog";
constexpr int wordNav=101, clipNav=102, primary=103, search=104, tab0=105, tab1=106, tab2=107;
constexpr int clearRecords=108, undo=109, retry=110, previous=111, next=112, status=113, locate=114;
constexpr int dlgText=201, dlgCode=202, dlgSave=203, dlgCancel=204, dlgDuplicate=205;
constexpr int settingsNav=301, settingsAction=310, settingsRetry=311, settingsStatus=312;
// Keep the existing About control ID 305. Update is displayed before About.
constexpr int updatePage=5, settingsCount=6;
constexpr const wchar_t *settingsTitles[]={L"常规",L"外观",L"快捷键",L"隐私",L"关于",L"更新"};
constexpr int updateAction=380, updateAutomatic=381, updateDownload=382, updateManage=383,
    updateBack=384, updateUninstall=385, updateTitle=386, updateDetail=387,
    updateInstalled=388, updateRunning=389, updateChecked=390, updateHistory0=391,
    updateHistory1=392, updateProgress=393, updatePrevious=394, updateNext=395,
    updateHistoryResult0=396,updateHistoryResult1=397,updateEnd=397;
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
    return {RGB(255,255,255),RGB(241,246,253),RGB(24,40,64),RGB(78,97,125),
        RGB(212,222,235),RGB(13,93,207),RGB(230,240,255),RGB(11,83,186),RGB(175,101,10),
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

// Read only after the user requests a save. Keep the lock around a bounded
// copy and release it before passing the text to the data store.
bool clipboardFlagDeny(const wchar_t *format){
    auto id=RegisterClipboardFormatW(format);
    if(!id)return true;
    if(!IsClipboardFormatAvailable(id))return false;
    auto handle=GetClipboardData(id);
    if(!handle||GlobalSize(handle)<sizeof(DWORD))return true;
    auto *value=static_cast<const DWORD*>(GlobalLock(handle));
    if(!value)return true;
    bool denied=*value!=1;
    GlobalUnlock(handle);
    return denied;
}
Json saveClipboard(DWORD sequence){
    std::wstring value;
    {
        if(!OpenClipboard(nullptr))return {{"error","clipboard_busy"}};
        struct Close { ~Close(){CloseClipboard();} } close;
        if(GetClipboardSequenceNumber()!=sequence)return {{"error","clipboard_changed"}};
        auto exclude=RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        if(!exclude||IsClipboardFormatAvailable(exclude)||
           clipboardFlagDeny(L"CanIncludeInClipboardHistory")||
           clipboardFlagDeny(L"CanUploadToCloudClipboard"))
            return {{"error","sensitive"}};
        if(!IsClipboardFormatAvailable(CF_UNICODETEXT))return {{"error","clipboard_empty"}};
        auto handle=GetClipboardData(CF_UNICODETEXT);
        if(!handle)return {{"error","clipboard_busy"}};
        auto available=GlobalSize(handle)/sizeof(wchar_t);
        auto *buffer=static_cast<const wchar_t*>(GlobalLock(handle));
        if(!buffer)return {{"error","clipboard_busy"}};
        struct Unlock { HGLOBAL handle; ~Unlock(){GlobalUnlock(handle);} } release{handle};
        const auto end=std::find(buffer,buffer+std::min<size_t>(available,maxClipboard+1),L'\0');
        if(end==buffer)return {{"error","clipboard_empty"}};
        if(end==buffer+std::min<size_t>(available,maxClipboard+1))return {{"error","too_long"}};
        value.assign(buffer,end);
    }
    try{return request({{"op","add"},{"kind","clip"},{"text",utf8(value)}});}
    catch(...){return {{"error","invalid"}};}
}

std::wstring issue(const Json &reply){
    auto error=reply.value("error","");
    if(error=="clipboard_empty")return L"剪贴板中没有可保存的纯文本。";
    if(error=="clipboard_busy")return L"暂时无法读取剪贴板，请重试。";
    if(error=="clipboard_changed")return L"剪贴板内容已变化，请重新复制后再保存。";
    if(error=="too_long")return L"文本过长，最多可保存 8192 个 UTF-16 单元。";
    if(error=="sensitive")return L"内容被标记为敏感或疑似验证码，未保存。";
    if(error=="duplicate")return L"相同内容已存在。";
    if(error=="stale")return L"记录已更新，请刷新后重试。";
    if(error=="expired")return L"这条临时记录已过期。";
    if(error=="invalid")return L"请检查填写内容或长度，再试一次。";
    if(error=="limit")return L"本机记录已达上限，请整理后重试。";
    return L"操作未完成，请重试。";
}

enum class Task { list, get, mutation, edit, clear, revert, clipboard, settingsRead, settingsSave, about,
                  updateRead, updateCommand };
struct Result { Task kind; Json value; };
class Worker {
    using Job=std::pair<Task,std::function<Json()>>;
    HWND target;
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
            PostMessageW(target,readyMessage,0,0);
        }
    }
public:
    explicit Worker(HWND hwnd):target(hwnd),thread([this]{run();}){}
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
    struct Page { std::wstring query; size_t tab=0,part=0; std::string id; };
    HWND window=nullptr,dialog=nullptr;
    int settingsPage=-1;
    bool settingsKnown=false,settingsBusy=false,settingsWriting=false,settingsRetryable=false;
    bool demoExpanded=false,fontDragging=false;
    int previewFont=20;
    zapset::Settings settings;
    std::optional<zapset::Settings> retryDraft;
    std::wstring settingsNotice;
    Json sessionInfo,versions=Json::object();
    Json updateInfo=Json::object();
    bool updateKnown=false,versionManagement=false,updateCommandError=false,updateLayoutPending=false,updatePassive=false;
    size_t historyPage=0;
    ULONGLONG updatePendingUntil=0;
    int deferredUpdateClick=0;
    std::unique_ptr<Worker> worker;
    std::array<Page,2> pages{};
    bool clip=false,loading=false,busy=false,ready=false,deferred=false,internal=false,dark=false;
    bool dialogEdit=false,dialogWord=false,dialogSaving=false,warning=false;
    std::wstring dialogTitle,dialogDetails,dialogNote,originalText,originalCode,message,pendingNotice;
    Json records=Json::array(),editing=nullptr;
    std::string undoToken,duplicateId,highlight;
    std::function<void()> confirm;
    uint64_t version=0;
    size_t total=0,count=0,pins=0,learned=0;
    unsigned dpi=96;
    HFONT normal=nullptr,detailFont=nullptr,bold=nullptr,titleFont=nullptr;
    HBRUSH brush=nullptr;
    Colors palette=colors(false);
    int left=0,right=0,height=0,firstY=0,rowHeight=0;
    int scale(int n) const{return MulDiv(n,static_cast<int>(dpi),96);}
    Page &page(){return pages[clip?1:0];}
    bool favoritePage(){return clip&&page().tab==2;}
    const char *kind(){return favoritePage()?"favorite":(clip?"clip":"word");}

    HWND child(HWND parent,int id){return GetDlgItem(parent,id);}
    void put(HWND parent,int id,int x,int y,int w,int h,bool show=true){
        auto ctrl=child(parent,id);
        if(ctrl)SetWindowPos(ctrl,nullptr,x,y,std::max(0,w),std::max(0,h),
                              SWP_NOZORDER|SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
    }
    void caption(HWND parent,int id,const wchar_t *name){
        auto ctrl=child(parent,id);
        if(ctrl&&windowText(ctrl,280)!=name)SetWindowTextW(ctrl,name);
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
        if(msg==WM_NCDESTROY){
            RemoveWindowSubclass(hwnd,editProc,1);
            RemovePropW(hwnd,L"ZapIME.PrivateEdit");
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
        const HFONT old[]={normal,detailFont,bold,titleFont};
        auto font=[&](int size,int weight){
            return CreateFontW(-scale(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        };
        normal=font(16,FW_NORMAL);detailFont=font(14,FW_NORMAL);
        bold=font(17,FW_SEMIBOLD);titleFont=font(32,FW_BOLD);
        EnumChildWindows(window,setFont,reinterpret_cast<LPARAM>(normal));
        if(dialog)EnumChildWindows(dialog,setFont,reinterpret_cast<LPARAM>(normal));
        for(auto item:old)if(item)DeleteObject(item);
    }
    void setMessage(const std::wstring &value,bool fail=false){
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
            static_cast<UINT_PTR>(favoritePage()?3:clip?2:1)));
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
                if(auto item=child(window,id);item&&!shown[id-settingsAction])ShowWindow(item,SW_HIDE);
            }
        };
        layoutUpdate();
        if(settingsPage<0){
            hideOther();
            RemovePropW(window,L"ZapIME.SettingsPage");
            RemovePropW(window,L"ZapIME.SettingsReady");
            RemovePropW(window,L"ZapIME.VersionState");
            return;
        }
        SetPropW(window,L"ZapIME.SettingsPage",reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(settingsPage+1)));
        bool available=settingsPage==updatePage?updateKnown:settingsKnown&&!settingsBusy;
        if(available)SetPropW(window,L"ZapIME.SettingsReady",reinterpret_cast<HANDLE>(1));
        else RemovePropW(window,L"ZapIME.SettingsReady");
        if(settingsPage!=4)RemovePropW(window,L"ZapIME.VersionState");
        if(settingsPage==updatePage){hideOther();return;}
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
            place(324,102,312,102,available);place(325,102,376,102,available);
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
            caption(window,350,settings.shift==1?L"左 Shift　✎":settings.shift==2?L"右 Shift　✎":L"Shift　✎");
            caption(window,351,(zapset::keyName(settings.marks)+L"　✎").c_str());
            caption(window,352,(zapset::keyName(settings.clip)+L"　✎").c_str());
            place(350,208,112,208,available);place(351,208,218,208,available);place(352,208,438,208,available);
            break;
        case 3:
            caption(window,360,settings.learning?L"开启":L"关闭");
            place(360,102,112,102,available);place(361,104,240,104,!settingsBusy);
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
            put(window,373,left,scale(115),right-left,scale(34));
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
        beginSettings(Task::settingsRead,[]{return zapset::load();});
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
        beginSettings(Task::settingsSave,[draft]{return zapset::save(draft);});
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
            settingsKnown=true;retryDraft.reset();
            if(task==Task::settingsSave)settingsNotice=L"已保存";
            if(previousTheme!=settings.theme)theme();
        }
        if(task==Task::settingsRead&&settingsPage<0&&!ready){
            refresh();
        }else layout();
    }
    void openSettingsPage(int pageIndex){
        if(busy||dialog)return;
        settingsPage=pageIndex;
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
    void layout(){
        RECT area{};GetClientRect(window,&area);
        left=scale(223);right=area.right-scale(20);height=area.bottom;
        for(int i=0;i<settingsCount;++i){
            int row=i==4?5:i==5?4:i;
            put(window,settingsNav+i,scale(12),scale(22+45*row),scale(174),scale(39));
            enable(window,settingsNav+i,!busy);
        }
        put(window,wordNav,scale(12),scale(308),scale(174),scale(42));
        put(window,clipNav,scale(12),scale(355),scale(174),scale(42));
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
        caption(window,primary,clip?L"＋ 保存当前文本":L"＋ 添加词条");
        put(window,primary,right-scale(164),scale(22),scale(164),scale(40));
        enable(window,primary,!busy);
        enable(window,wordNav,!busy||loading);
        enable(window,clipNav,!busy||loading);
        put(window,search,left+scale(35),scale(88),right-left-scale(47),scale(25));
        SendMessageW(child(window,search),EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(
            clip?L"搜索已保存的文本":L"搜索词条或拼音"));
        static constexpr const wchar_t *wordTabs[]={L"全部词条",L"已置顶",L"最近使用"};
        static constexpr const wchar_t *clipTabs[]={L"临时记录",L"已置顶",L"收藏夹"};
        for(int i=0;i<3;++i){
            caption(window,tab0+i,(clip?clipTabs:wordTabs)[i]);
            put(window,tab0+i,left+i*scale(104),scale(128),scale(96),scale(37));
            enable(window,tab0+i,!busy||loading);
        }
        firstY=scale(clip?174:211);
        rowHeight=std::clamp((height-scale(message.empty()?52:94)-firstY)/pageSize,scale(33),scale(61));
        for(int i=0;i<pageSize;++i){
            const int y=firstY+i*rowHeight;
            bool visible=ready&&static_cast<size_t>(i)<records.size();
            // A visible native text control gives automation and accessibility
            // the same text that is drawn in the row.
            auto labelWidth=clip?right-left-scale(137):(right-left)*26/100;
            put(window,summaryBase+i,left+scale(10),y+(clip?scale(4):0),labelWidth,
                clip?rowHeight*55/100:rowHeight,visible);
            put(window,rowBase+i*3,right-scale(clip?126:87),y+(rowHeight-scale(32))/2,
                scale(34),scale(32),visible&&!favoritePage());
            put(window,rowBase+i*3+1,right-scale(87),y+(rowHeight-scale(32))/2,
                scale(34),scale(32),visible&&clip&&!favoritePage());
            put(window,rowBase+i*3+2,right-scale(46),y+(rowHeight-scale(32))/2,
                scale(36),scale(32),visible);
        }
        caption(window,clearRecords,clip?L"清空临时记录":L"清除学习记录");
        put(window,clearRecords,right-scale(128),height-scale(43),scale(128),scale(34),!favoritePage());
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
        button(window,wordNav,L"个人词库");button(window,clipNav,L"剪贴板");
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
        SetTimer(window,expiryTimer,30000,nullptr);
        SetTimer(window,updateTimer,1500,nullptr);
        readSettings();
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
        const char *filter=page().tab==1?"pinned":(!clip&&page().tab==2?"recent":"all");
        Json query={{"op","list"},{"kind",kind()},{"filter",filter},{"query",utf8(page().query)},
                    {"offset",page().part*pageSize},{"limit",pageSize}};
        if(!page().id.empty())query["id"]=page().id;
        send(Task::list,[query=std::move(query)]{return request(query);});
    }
    void switchPage(bool clipboard,size_t tab,bool forceTab=false){
        if(busy&&!loading)return;
        settingsPage=-1;
        clip=clipboard;
        if(forceTab){page().tab=tab;page().part=0;page().id.clear();}
        setQueryText(page().query);
        KillTimer(window,searchTimer);
        refresh();
    }
    void findId(std::string id,bool clipboard,size_t tab){
        clip=clipboard;page().tab=tab;page().part=0;page().query.clear();
        page().id=std::move(id);highlight=page().id;
        setQueryText(L"");
        refresh();
    }
    void mutate(Task action,Json query,std::wstring success){
        pendingNotice=std::move(success);
        send(action,[query=std::move(query)]{return request(query);});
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
        if(result->kind==Task::list){
            if(deferred){refresh();return;}
            if(failed){
                ready=false;records=Json::array();setMessage(L"读取本机资料失败，请重试。",true);
            }else{
                records=reply.at("rows");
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
                if(added&&!id.empty()){findId(std::move(id),false,0);return;}
                highlight=id;
            }
            if(result->kind==Task::clipboard){
                clip=true;page().tab=0;page().part=0;page().id.clear();page().query.clear();
                setQueryText(L"");
                highlight=reply.value("id","");
            }
            refresh();
        }
        layout();
    }
    void drawPin(HDC dc,RECT rect,COLORREF color,bool filled){
        auto cx=(rect.left+rect.right)/2,cy=(rect.top+rect.bottom)/2;
        const int a=scale(5),b=scale(8),c=scale(2);
        POINT top[]={{cx-a,cy-b},{cx+a,cy-b},{cx+c,cy-b+c},{cx+c,cy-c},
            {cx+a,cy+c},{cx+a,cy+c+1},{cx-a,cy+c+1},{cx-a,cy+c},{cx-c,cy-c},{cx-c,cy-b+c}};
        HBRUSH paint=filled?CreateSolidBrush(color):static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
        HPEN pen=CreatePen(PS_SOLID,scale(1),color);
        auto oldPen=SelectObject(dc,pen),oldBrush=SelectObject(dc,paint);
        Polygon(dc,top,ARRAYSIZE(top));
        MoveToEx(dc,cx,cy+c+1,nullptr);LineTo(dc,cx,cy+b+1);
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);
        DeleteObject(pen);if(filled)DeleteObject(paint);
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
        bool rounded=false,underline=false;
        const bool nav=id==clipNav||id==wordNav||(id>=settingsNav&&id<settingsNav+settingsCount);
        if(id==updateAutomatic||id==updateDownload){
            bool on=updateInfo.value(id==updateAutomatic?"automatic":"download",false);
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
            const bool current=id>=settingsNav?settingsPage==id-settingsNav:settingsPage<0&&(id==clipNav)==clip;
            bg=current?palette.pale:palette.nav;fg=current?palette.blueText:palette.muted;
            border=bg;rounded=current;
        }else if(settingsPage>=0&&picked(id)){
            bg=palette.blue;fg=palette.onAccent;border=bg;rounded=true;
        }else if(id==settingsAction||id==settingsRetry){
            fg=palette.blueText;border=palette.line;rounded=true;
        }else if(id==updateAction||id==updateManage||id==updateBack){
            fg=palette.blueText;border=palette.line;rounded=true;
        }else if(id==updateUninstall){
            fg=palette.warning;border=palette.line;rounded=true;
        }else if(id>=tab0&&id<=tab2){
            underline=static_cast<size_t>(id-tab0)==page().tab;
            fg=underline?palette.blueText:palette.muted;
        }else if(id>=rowBase&&id<rowBase+pageSize*3){
            const auto index=static_cast<size_t>((id-rowBase)/3);
            const auto slot=(id-rowBase)%3;
            if(!ready||index>=records.size())return;
            auto &row=records.at(index);
            paintBlock(draw.hDC,rect,selected(row,index)?palette.pale:palette.bg);
            if(pressed)paintRounded(draw.hDC,rect,scale(9),palette.pale,palette.line);
            if(slot==0){
                const bool pinned=row.value("pinned",false);
                drawPin(draw.hDC,rect,pinned?palette.blueText:palette.muted,pinned);
            }else{
                const bool starred=slot==1&&!row.value("favorite","").empty();
                label(draw.hDC,rect,slot==1?(starred?L"★":L"☆"):L"…",bold,
                      starred?palette.gold:palette.muted,DT_CENTER);
            }
            if(draw.itemState&ODS_FOCUS){InflateRect(&rect,-2,-2);DrawFocusRect(draw.hDC,&rect);}
            return;
        }else if(id==primary||id==dlgSave){
            auto destructive=id==dlgSave&&!dialogEdit;
            bg=disabled?palette.pale:(destructive?palette.warning:palette.blue);
            fg=disabled?palette.muted:palette.onAccent;border=bg;rounded=true;
        }else if(id==clearRecords||id==undo||id==locate||id==dlgDuplicate){
            fg=palette.blueText;
            if(id==undo||(id==locate&&!message.empty())){bg=palette.notice;fg=RGB(175,210,255);}
        }else{border=palette.line;rounded=true;}
        if(disabled)fg=palette.muted;
        paintBlock(draw.hDC,rect,nav?palette.nav:
                       (id==undo||(id==locate&&!message.empty()))?palette.notice:palette.bg);
        if(pressed){bg=palette.pale;fg=palette.blueText;}
        if(rounded||pressed)paintRounded(draw.hDC,rect,scale(13),bg,border);
        else paintBlock(draw.hDC,rect,bg);
        if(underline)paintBlock(draw.hDC,{rect.left+scale(8),rect.bottom-scale(3),
                rect.right-scale(8),rect.bottom},palette.blue);
        if(nav&&id>=settingsNav){
            static const wchar_t *icons[]={L"≡",L"▣",L"⌨",L"◇",L"ⓘ",L"↻"};
            auto iconBox=rect;iconBox.right=rect.left+scale(48);
            label(draw.hDC,iconBox,icons[id-settingsNav],bold,fg,DT_CENTER);
            rect.left+=scale(49);
            label(draw.hDC,rect,windowText(draw.hwndItem,200),bold,fg);
        }else if(nav){
            auto cx=rect.left+scale(27),cy=(rect.top+rect.bottom)/2;
            if(id==wordNav){
                paintRounded(draw.hDC,{cx-scale(11),cy-scale(7),cx+scale(11),cy+scale(8)},scale(4),bg,fg);
                paintBlock(draw.hDC,{cx,cy-scale(7),cx+scale(1),cy+scale(8)},fg);
            }else{
                paintRounded(draw.hDC,{cx-scale(9),cy-scale(8),cx+scale(9),cy+scale(9)},scale(4),bg,fg);
                paintRounded(draw.hDC,{cx-scale(5),cy-scale(11),cx+scale(5),cy-scale(5)},scale(3),bg,fg);
                paintBlock(draw.hDC,{cx-scale(4),cy+scale(2),cx+scale(4),cy+scale(3)},fg);
            }
            rect.left+=scale(49);
            label(draw.hDC,rect,windowText(draw.hwndItem,200),bold,fg);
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
    void renderSettings(HDC dc){
        if(settingsPage==updatePage){renderUpdate(dc);return;}
        label(dc,{left,scale(17),right-scale(111),scale(67)},settingsTitles[settingsPage],titleFont,palette.ink);
        auto section=[&](int y,const wchar_t *captionText){
            label(dc,{left,scale(y),right,scale(y+34)},captionText,bold,palette.blueText);
            paintBlock(dc,{left,scale(y+34),right,scale(y+34)+1},palette.line);
        };
        auto rowText=[&](int y,const wchar_t *captionText,const wchar_t *help=L"",int reserve=176){
            const bool desc=*help!=L'\0';
            label(dc,{left,scale(y-(desc?8:0)),right-scale(reserve),scale(y+(desc?18:34))},
                  captionText,bold,palette.ink);
            if(desc)label(dc,{left,scale(y+19),right-scale(reserve),scale(y+43)},help,detailFont,palette.muted);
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
            section(278,L"拼音输入");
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
            section(407,L"剪贴板");rowText(438,L"打开快捷浮窗",L"",217);
            break;
        case 3:
            section(72,L"输入学习");
            rowText(112,L"学习我的选词",L"记录普通输入框内明确选中并上屏的完整选词",110);
            rowText(176,L"密码和私密输入",L"识别到私密输入时，禁用学习、个人候选和快捷浮窗",115);
            value(176,L"始终保护");
            rowText(240,L"学习记录",L"清除学习词，保留手动词条",112);
            section(302,L"本地剪贴板");
            rowText(354,L"保存方式",L"只在点击「保存当前文本」时读取纯文本",108);value(354,L"手动保存");
            rowText(430,L"临时记录与收藏",L"临时记录保留 7 天，收藏独立保留",112);
            break;
        case 4:
            label(dc,{left,scale(69),right,scale(113)},L"闪电输入法　·　Windows x64",bold,palette.ink);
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
        paintRounded(dc,{scale(25),height-scale(34),scale(38),height-scale(23)},scale(3),palette.nav,palette.muted);
        paintRounded(dc,{scale(27),height-scale(40),scale(36),height-scale(32)},scale(7),palette.nav,palette.muted);
        label(dc,{scale(47),height-scale(50),scale(192),height-scale(14)},L"仅保存在本机",detailFont,palette.muted);
        paintBlock(dc,{scale(19),scale(294),scale(179),scale(294)+1},palette.line);
        if(settingsPage>=0){renderSettings(dc);return;}
        label(dc,{left,scale(17),right-scale(169),scale(67)},clip?L"剪贴板":L"个人词库",titleFont,palette.ink);
        paintRounded(dc,{left,scale(78),right,scale(119)},scale(12),palette.bg,
                     GetFocus()==child(window,search)?palette.blue:palette.line);
        POINT center{left+scale(16),scale(97)};
        auto pen=CreatePen(PS_SOLID,scale(1),palette.muted);
        auto oldPen=SelectObject(dc,pen),oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        Ellipse(dc,center.x-scale(6),center.y-scale(6),center.x+scale(6),center.y+scale(6));
        MoveToEx(dc,center.x+scale(4),center.y+scale(4),nullptr);LineTo(dc,center.x+scale(9),center.y+scale(9));
        SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(pen);
        if(clip)label(dc,{left+scale(307),scale(128),right,scale(165)},L"临时记录保留 7 天",detailFont,palette.muted,DT_RIGHT);
        paintBlock(dc,{left,scale(165),right,scale(165)+1},palette.line);
        auto width=right-left;
        if(!clip){
            label(dc,{left+scale(10),scale(173),right,scale(204)},L"词条",detailFont,palette.muted);
            label(dc,{left+width*28/100,scale(173),right,scale(204)},L"拼音",detailFont,palette.muted);
            label(dc,{left+width*62/100,scale(173),right,scale(204)},L"来源",detailFont,palette.muted);
            label(dc,{right-scale(84),scale(173),right,scale(204)},L"操作",detailFont,palette.muted);
        }
        if(!ready||records.empty()){
            std::wstring statement=loading?L"正在读取…":!ready?L"无法读取本机资料":
                (!page().query.empty()||!page().id.empty())?L"没有匹配的记录":
                clip?(favoritePage()?L"还没有收藏。点星标可另存一份。":L"还没有记录。点击「保存当前文本」开始。"):
                L"还没有词条。点击「添加词条」开始。";
            label(dc,{left,firstY+scale(42),right,firstY+scale(92)},statement,normal,palette.muted,DT_CENTER);
        }
        for(size_t i=0;ready&&i<records.size()&&i<pageSize;++i){
            int y=firstY+static_cast<int>(i)*rowHeight;
            auto &row=records.at(i);
            if(selected(row,i))paintRounded(dc,{left,y,right,y+rowHeight},scale(9),palette.pale,palette.pale);
            paintBlock(dc,{left,y+rowHeight-1,right,y+rowHeight},palette.line);
            if(clip){
                label(dc,{left+scale(10),y+rowHeight/2,right-scale(140),y+rowHeight-scale(3)},
                      age(row.value("created",uint64_t{}),row.value("expires",uint64_t{})),detailFont,palette.muted);
            }else{
                auto spell=field(row,"spelling");
                if(spell.empty())spell=field(row,"code");
                label(dc,{left+width*28/100,y,left+width*60/100,y+rowHeight},spell,normal,palette.muted);
                label(dc,{left+width*62/100,y,right-scale(90),y+rowHeight},
                    row.value("learned",false)?L"输入学习":L"手动添加",detailFont,palette.muted);
            }
        }
        paintBlock(dc,{left,height-scale(51),right,height-scale(50)},palette.line);
        auto footer=clip?(favoritePage()?L"收藏独立保存，长期保留":L"收藏会另存一份，长期保留"):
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
                dialogWord?scale(28):area.bottom-scale(150));
            if(dialogWord)put(dialog,dlgCode,x+scale(71),scale(104),area.right-2*x-scale(79),scale(28));
        }
        for(int id:{dlgText,dlgCode,dlgSave,dlgCancel,dlgDuplicate})
            if(child(dialog,id))enable(dialog,id,!dialogSaving);
        InvalidateRect(dialog,nullptr,FALSE);
    }
    void renderDialog(HDC dc,RECT area){
        paintBlock(dc,area,palette.bg);
        int x=scale(24),end=area.right-x;
        if(dialogEdit){
            int textEnd=dialogWord?scale(83):area.bottom-scale(94);
            paintRounded(dc,{x+scale(61),scale(42),end,textEnd},scale(9),palette.bg,palette.line);
            label(dc,{x,scale(42),x+scale(61),scale(80)},dialogWord?L"词条":L"文本",normal,palette.ink);
            if(dialogWord){
                paintRounded(dc,{x+scale(61),scale(96),end,scale(138)},scale(9),palette.bg,palette.line);
                label(dc,{x,scale(96),x+scale(61),scale(138)},L"拼音",normal,palette.ink);
            }
            auto note=dialogSaving?L"正在保存…":dialogNote.empty()&&dialogWord?
                L"请核对读音，音节之间用空格分隔。":dialogNote;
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
        auto h=scale(dialogEdit?(dialogWord?244:344):190),w=scale(490);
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
            input(dialog,dlgText,originalText,dialogWord?128:maxClipboard,!dialogWord);
            if(dialogWord)input(dialog,dlgCode,originalCode,128);
        }
        button(dialog,dlgCancel,L"取消");
        button(dialog,dlgSave,dialogEdit?L"保存":L"确认");
        button(dialog,dlgDuplicate,L"查看已有词条");
        layoutDialog();
        EnableWindow(window,FALSE);ShowWindow(dialog,SW_SHOW);
        SetFocus(child(dialog,dialogEdit?dlgText:dlgCancel));
    }
    void openEdit(Json row){
        editing=std::move(row);
        dialogEdit=true;dialogWord=editing.is_null()||editing.value("kind","")=="word";
        dialogSaving=false;dialogNote.clear();duplicateId.clear();confirm={};
        originalText=editing.is_null()?L"":field(editing,"text");
        originalCode=editing.is_null()?L"":field(editing,"spelling");
        if(!editing.is_null()&&originalCode.empty())originalCode=field(editing,"code");
        dialogTitle=editing.is_null()?L"添加词条":dialogWord?L"编辑词条":L"编辑文本";
        openDialog();
    }
    void confirmDialog(std::wstring title,std::wstring details,std::function<void()> action){
        dialogEdit=false;dialogSaving=false;duplicateId.clear();dialogNote.clear();
        dialogTitle=std::move(title);dialogDetails=std::move(details);confirm=std::move(action);
        openDialog();
    }
    void closeDialog(bool check){
        if(!dialog||dialogSaving)return;
        if(check&&dialogEdit&&(windowText(child(dialog,dlgText),maxClipboard)!=originalText||
             (dialogWord&&windowText(child(dialog,dlgCode),128)!=originalCode))&&
           MessageBoxW(dialog,L"修改尚未保存。确定放弃此处修改？",L"放弃修改",
               MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
        HWND closing=dialog;
        dialog=nullptr;
        EnableWindow(window,TRUE);
        DestroyWindow(closing);
        SetActiveWindow(window);
        SetFocus(child(window,settingsPage>=0?settingsAction:search));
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
            dialogNote=dialogWord?L"请填写词条和拼音。":L"请输入要保存的文本。";
            layoutDialog();return;
        }
        try{
            Json op={{"op",editing.is_null()?"add":"edit"},{"text",utf8(value)}};
            if(dialogWord)op["code"]=utf8(code);
            if(editing.is_null())op["kind"]="word";
            else{op["id"]=editing.at("id");op["rev"]=editing.at("rev");}
            dialogSaving=true;duplicateId.clear();layoutDialog();
            mutate(Task::edit,std::move(op),dialogWord?L"已保存词条。":L"已更新这份文本。");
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
        if(!clip){
            mutate(Task::mutation,std::move(query),L"已删除记录。");
            return;
        }
        auto summary=oneLine(field(row,"text"));
        std::wstring title=favoritePage()?L"删除这份收藏？":L"删除这条临时记录？";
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
            send(Task::get,[query=std::move(query)]{return request(query);});
        }else if(choice==2)remove(row);
    }
    void handleRow(int id){
        int index=(id-rowBase)/3;
        if(!ready||index>=static_cast<int>(records.size()))return;
        auto row=records.at(index);
        highlight=row.at("id").get<std::string>();
        switch((id-rowBase)%3){
        case 0:{
            if(favoritePage())return;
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
            if(id==dlgSave)commitDialog();
            if(id==dlgCancel)closeDialog(true);
            if(id==dlgDuplicate&&!duplicateId.empty()){
                auto duplicate=duplicateId;
                closeDialog(false);findId(std::move(duplicate),false,0);
            }
            return;
        }
        if(settingsPage==updatePage&&busy&&updatePassive&&notification==BN_CLICKED){
            const auto ctrl=child(window,id);
            if(ctrl&&IsWindowEnabled(ctrl)&&IsWindowVisible(ctrl)&&
               (id==wordNav||id==clipNav||(id>=settingsNav&&id<settingsNav+settingsCount)||
                (id>=updateAction&&id<=updateNext)))deferredUpdateClick=id;
            return;
        }
        if(id>=settingsNav&&id<settingsNav+settingsCount&&notification==BN_CLICKED){
            openSettingsPage(id-settingsNav);return;
        }
        if(id>=updateAction&&id<=updateNext){updateCommand(id,notification);return;}
        if(id>=settingsAction&&id<=374){settingsCommand(id,notification);return;}
        if(settingsPage>=0&&id!=wordNav&&id!=clipNav)return;
        if(id==search&&notification==EN_CHANGE&&!internal){
            page().query=windowText(child(window,search),256);page().part=0;page().id.clear();
            ready=false;
            if(busy)deferred=true;
            SetTimer(window,searchTimer,180,nullptr);layout();
            return;
        }
        if((busy&&!loading)||dialog)return;
        if(id==wordNav||id==clipNav){switchPage(id==clipNav,0);return;}
        if(id>=tab0&&id<=tab2){switchPage(clip,static_cast<size_t>(id-tab0),true);return;}
        if(busy)return;
        if(id>=rowBase&&id<rowBase+pageSize*3){handleRow(id);return;}
        switch(id){
        case primary:
            if(clip){
                pendingNotice=L"已保存当前文本。";
                auto sequence=GetClipboardSequenceNumber();
                send(Task::clipboard,[sequence]{return saveClipboard(sequence);});
            }else openEdit(nullptr);
            break;
        case retry:refresh();break;
        case previous:if(page().part){--page().part;refresh();}break;
        case next:if((page().part+1)*pageSize<total){++page().part;refresh();}break;
        case locate:
            if(!page().id.empty())switchPage(clip,page().tab,true);
            else switchPage(true,2,true);
            break;
        case undo:if(!undoToken.empty())mutate(Task::revert,{{"op","undo"},{"token",undoToken}},L"已撤销本次操作。");break;
        case clearRecords:{
            if(!ready||favoritePage()||(clip?count:learned)==0)break;
            std::wstring action=clip?L"清空 ":L"清除 ";
            std::wstring title=action+std::to_wstring(clip?count:learned)+(clip?L" 条临时记录？":L" 条学习记录？");
            auto details=clip?L"将移除全部临时记录，其中有 "+std::to_wstring(pins)+L" 条已置顶。\n\n收藏与系统剪贴板会保留。此操作无法撤销。":
                L"将清除所有学习记录，包括已置顶的学习词。\n\n保留 "+std::to_wstring(count>=learned?count-learned:0)+L" 个手动词条。此操作不限于搜索结果。";
            auto query=Json{{"op","clear"},{"kind",clip?"clip":"word"},{"version",version}};
            auto success=clip?L"已清空临时记录，收藏仍在。":L"已清除 "+std::to_wstring(learned)+L" 条学习记录。";
            confirmDialog(std::move(title),std::move(details),[this,query,success=std::move(success)]{
                mutate(Task::clear,query,success);
            });
            break;
        }
        }
    }

    LRESULT handle(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        const bool main=hwnd==window;
        switch(msg){
        case WM_CREATE:if(main)create();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint(hwnd);return 0;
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
            if(id==374){
                SetBkColor(dc,palette.pale);SetDCBrushColor(dc,palette.pale);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id==updateTitle||id==updateDetail||id==updateProgress){
                auto bg=updateCardColor();SetBkColor(dc,bg);SetDCBrushColor(dc,bg);
                if(id==updateDetail)SetTextColor(dc,palette.muted);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if(id==updateChecked)SetTextColor(dc,updateCommandError?palette.warning:palette.muted);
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
            return 0;
        case readyMessage:if(main)complete();return 0;
        case WM_CLOSE:if(main){if(!dialog)DestroyWindow(hwnd);}else closeDialog(true);return 0;
        case WM_DESTROY:
            if(main){KillTimer(hwnd,searchTimer);KillTimer(hwnd,expiryTimer);KillTimer(hwnd,updateTimer);PostQuitMessage(0);}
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
    }
    ~Manager(){
        worker.reset();
        for(auto font:{normal,detailFont,bold,titleFont})if(font)DeleteObject(font);
        if(brush)DeleteObject(brush);
    }
    int run(){
        for(auto name:{managerClass,dialogClass}){
            WNDCLASSEXW data{sizeof(data)};
            data.lpfnWndProc=proc;data.hInstance=GetModuleHandleW(nullptr);data.lpszClassName=name;
            data.hIcon=LoadIconW(nullptr,IDI_APPLICATION);data.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            if(!RegisterClassExW(&data))return 1;
        }
        auto display=GetDpiForSystem();
        if(!CreateWindowExW(WS_EX_CONTROLPARENT,managerClass,L"闪电输入法",
            WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,
            MulDiv(1010,display,96),MulDiv(705,display,96),nullptr,nullptr,GetModuleHandleW(nullptr),this))return 1;
        ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);
        SetFocus(child(window,settingsPage==0?settingsNav:search));
        MSG msg{};
        BOOL ok;
        while((ok=GetMessageW(&msg,nullptr,0,0))>0){
            // Leave text keys available to the active TSF service. Route
            // only the window's focus traversal through the dialog manager.
            if(msg.message==WM_KEYDOWN&&msg.wParam==VK_TAB&&IsDialogMessageW(dialog?dialog:window,&msg))continue;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        return ok<0?1:static_cast<int>(msg.wParam);
    }
};
}

int runManager(bool clipboard,const std::wstring &query,const Json &session){
    if(FAILED(OleInitialize(nullptr)))return 1;
    struct Ole { ~Ole(){OleUninitialize();} } ole;
    try{return Manager(clipboard,query,session).run();}catch(...){return 1;}
}
}
