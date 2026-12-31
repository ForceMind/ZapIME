// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "ClipboardHistory.h"
#include "Settings.h"
#ifndef ZAPIME_HISTORY_PROBE
#include "ManagerRoute.h"
#endif
#include <wtsapi32.h>
#include <limits>
#include <optional>
#include <thread>

namespace zaplib::history {
namespace {
constexpr wchar_t className[]=L"ZapIME.ClipboardHistory.v1";
constexpr wchar_t managerClass[]=L"ZapIME.LibraryManager";
constexpr wchar_t ownFormat[]=L"ZapIME.Clipboard.Written.v1";
constexpr size_t maxText=8192;
using zapipc::Handle;

bool isolated() noexcept {
#ifdef ZAPIME_HISTORY_PROBE
    // Only linked into the disposable hosted-runner probe, after its gates.
    return false;
#else
    return GetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",nullptr,0)!=0;
#endif
}

LUID logon(HANDLE process) {
    Handle token;
    TOKEN_STATISTICS info{};
    DWORD length=0;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token.h)||
       !GetTokenInformation(token.h,TokenStatistics,&info,sizeof(info),&length))
        throw std::runtime_error("clipboard logon");
    return info.AuthenticationId;
}

std::wstring key() {
    const auto id=logon(GetCurrentProcess());
    return L"Local\\ZapIME.ClipboardHistory.v1."+std::to_wstring(id.HighPart)+L"."+std::to_wstring(id.LowPart);
}

void notifyManager(const LUID own,bool recorded=false) noexcept {
    for(HWND window=nullptr;(window=FindWindowExW(nullptr,window,managerClass,nullptr));) {
        DWORD pid=0;
        if(!GetWindowThreadProcessId(window,&pid)||!pid)continue;
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        if(!process)continue;
        try {
            const auto peer=logon(process.h);
            if(own.HighPart==peer.HighPart&&own.LowPart==peer.LowPart)
                PostMessageW(window,changed,recorded,0);
        } catch(...) {}
    }
}

struct Consent {
    uint64_t revision=0;
    bool enabled=false;
};

fs::path settingsDirectory() {
    const auto base=root();
    safeLibraryDirectory(base);
    safeLibraryDirectory(base/L"windows");
    const auto dir=zapset::directory();
    safeLibraryDirectory(dir);
    return dir;
}

std::optional<Consent> consent() {
    const auto dir=settingsDirectory();
    Handle file(CreateFileW((dir/L"clipboard-history.json").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!file)return GetLastError()==ERROR_FILE_NOT_FOUND?std::optional<Consent>(Consent{}):std::nullopt;
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
       info.nFileSizeHigh||!info.nFileSizeLow||info.nFileSizeLow>128)return {};
    std::string bytes(info.nFileSizeLow,'\0');
    DWORD read=0;
    if(!ReadFile(file.h,bytes.data(),info.nFileSizeLow,&read,nullptr)||read!=info.nFileSizeLow)return {};
    auto value=Json::parse(bytes,nullptr,false);
    if(!value.is_object()||value.size()!=2||!value.contains("enabled")||!value["enabled"].is_boolean()||
       !value.contains("revision")||!value["revision"].is_number_unsigned()||value["revision"]==0)return {};
    return Consent{value["revision"].get<uint64_t>(),value["enabled"].get<bool>()};
}

struct Scope {
    fs::path profile;
    uint64_t consentRevision=0;
    uint64_t settingsRevision=0;
    DWORD routeVolume=0,routeHigh=0,routeLow=0;
    bool routePresent=false;

    bool operator==(const Scope &other)const {
        return profile==other.profile&&consentRevision==other.consentRevision&&settingsRevision==other.settingsRevision&&
            routePresent==other.routePresent&&routeVolume==other.routeVolume&&routeHigh==other.routeHigh&&routeLow==other.routeLow;
    }
};

std::optional<Scope> scope(const Consent &option) {
    if(!option.enabled)return {};
    auto settings=zapset::load();
    if(settings.contains("error")||!settings.value("learning",false))return {};
    Scope result{};
    result.consentRevision=option.revision;
    result.settingsRevision=settings.at("revision").get<uint64_t>();
    const auto route=root()/L"windows"/L"account-route.txt";
    Handle file(CreateFileW(route.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(file) {
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(file.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)return {};
        result.routePresent=true;
        result.routeVolume=info.dwVolumeSerialNumber;
        result.routeHigh=info.nFileIndexHigh;
        result.routeLow=info.nFileIndexLow;
    } else if(GetLastError()!=ERROR_FILE_NOT_FOUND) {
        return {};
    }
    result.profile=database();
    return result;
}

bool sessionUnlocked() noexcept {
    LPWSTR raw=nullptr;
    DWORD size=0;
    if(!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,WTS_CURRENT_SESSION,WTSSessionInfoEx,&raw,&size))
        return false;
    auto info=reinterpret_cast<const WTSINFOEXW*>(raw);
    const bool allowed=size>=sizeof(WTSINFOEXW)&&info&&info->Level==1&&
        info->Data.WTSInfoExLevel1.SessionState==WTSActive&&
        info->Data.WTSInfoExLevel1.SessionFlags==WTS_SESSIONSTATE_UNLOCK;
    WTSFreeMemory(raw);
    return allowed;
}

bool inputDesktop() noexcept {
    auto current=GetThreadDesktop(GetCurrentThreadId());
    auto input=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    if(!input)return false;
    wchar_t expected[256]{},actual[256]{};
    DWORD bytes=0;
    const bool result=current&&GetUserObjectInformationW(current,UOI_NAME,expected,sizeof(expected),&bytes)&&
        GetUserObjectInformationW(input,UOI_NAME,actual,sizeof(actual),&bytes)&&
        wcscmp(expected,actual)==0;
    CloseDesktop(input);
    return result;
}

struct ClipboardLock {
    bool opened=false;
    explicit ClipboardLock(HWND owner=nullptr):opened(OpenClipboard(owner)!=FALSE){}
    ~ClipboardLock(){if(opened)CloseClipboard();}
};

bool clipboardFlagDeny(UINT format) noexcept {
    if(!IsClipboardFormatAvailable(format))return false;
    auto handle=GetClipboardData(format);
    if(!handle||GlobalSize(handle)<sizeof(DWORD))return true;
    auto value=static_cast<const DWORD*>(GlobalLock(handle));
    if(!value)return true;
    const bool denied=*value!=1;
    GlobalUnlock(handle);
    return denied;
}

const char *read(DWORD sequence,bool automatic,std::wstring &value) {
    ClipboardLock lock;
    if(!lock.opened)return "clipboard_busy";
    if(!sequence||GetClipboardSequenceNumber()!=sequence)return "clipboard_changed";
    auto exclude=RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    auto history=RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    auto cloud=RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    auto own=RegisterClipboardFormatW(ownFormat);
    if(!exclude||!history||!cloud||!own)return "clipboard_busy";
    if(!detail::sourceAllowed(IsClipboardFormatAvailable(exclude)!=FALSE,false,false,
       IsClipboardFormatAvailable(own)!=FALSE,automatic)||
       clipboardFlagDeny(history)||clipboardFlagDeny(cloud))return "sensitive";
    if(!IsClipboardFormatAvailable(CF_UNICODETEXT))return "clipboard_empty";
    auto handle=GetClipboardData(CF_UNICODETEXT);
    if(!handle)return "clipboard_busy";
    const auto available=std::min<size_t>(GlobalSize(handle)/sizeof(wchar_t),maxText+1);
    if(!available)return "clipboard_empty";
    auto buffer=static_cast<const wchar_t*>(GlobalLock(handle));
    if(!buffer)return "clipboard_busy";
    struct Unlock {HGLOBAL handle;~Unlock(){GlobalUnlock(handle);}} release{handle};
    const auto end=std::find(buffer,buffer+available,L'\0');
    if(end==buffer)return "clipboard_empty";
    if(end==buffer+available)return "too_long";
    value.assign(buffer,end);
    return nullptr;
}

struct GlobalMemory {
    HGLOBAL handle=nullptr;
    GlobalMemory(const void *source,SIZE_T bytes) {
        handle=GlobalAlloc(GMEM_MOVEABLE,bytes);
        if(!handle)return;
        auto data=GlobalLock(handle);
        if(!data){GlobalFree(handle);handle=nullptr;return;}
        memcpy(data,source,bytes);
        GlobalUnlock(handle);
    }
    ~GlobalMemory(){if(handle)GlobalFree(handle);}
    bool transfer(UINT format) noexcept {
        if(!handle||!SetClipboardData(format,handle))return false;
        handle=nullptr;
        return true;
    }
};

class Listener {
    HWND window=nullptr;
    HANDLE stop=nullptr;
#ifndef ZAPIME_HISTORY_PROBE
    fs::path installation;
#endif
    LUID auth{};
    Handle leader,active;
    bool leaderHeld=false,registered=false,subscribed=false,enabled=false;
    std::optional<Scope> current;
    detail::Sequence sequence;

    bool stopping()const noexcept{
        if(WaitForSingleObject(stop,0)!=WAIT_TIMEOUT)return true;
#ifndef ZAPIME_HISTORY_PROBE
        // Retire on upgrade even if the older host remains on disk.
        try{return !zapipc::sameName(zapipc::activeManagerDir(installation.parent_path()),installation);}
        catch(...){return true;}
#else
        return false;
#endif
    }

    void suspend() noexcept {
        if(subscribed)RemoveClipboardFormatListener(window);
        subscribed=false;
        current.reset();
        sequence.reset(0);
        if(active)ResetEvent(active.h);
    }

    void release() noexcept {
        suspend();
        if(registered)WTSUnRegisterSessionNotification(window);
        registered=false;
        active.reset();
        if(leaderHeld)ReleaseMutex(leader.h);
        leaderHeld=false;
    }

    void refresh() {
        const auto option=consent();
        enabled=option&&option->enabled;
        if(stopping()||!enabled) {
            if(leaderHeld){release();notifyManager(auth);}
            return;
        }
        if(!leaderHeld) {
            const DWORD result=WaitForSingleObject(leader.h,0);
            if(result!=WAIT_OBJECT_0&&result!=WAIT_ABANDONED)return;
            leaderHeld=true;
        }
        const auto next=scope(*option);
        if(!next||!sessionUnlocked()||!inputDesktop()) {
            const bool wasActive=subscribed;
            release();
            if(wasActive)notifyManager(auth);
            return;
        }
        if(!registered) {
            active.reset(CreateEventW(nullptr,TRUE,FALSE,(key()+L".active").c_str()));
            registered=active&&WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
            if(!registered){release();return;}
        }
        if(subscribed&&current&&*current==*next)return;
        suspend();
        if(!AddClipboardFormatListener(window)){release();return;}
        subscribed=true;
        sequence.reset(GetClipboardSequenceNumber());
        current=next;
        SetEvent(active.h);
        notifyManager(auth);
    }

    void capture() {
        refresh();
        if(!subscribed||!current||stopping())return;
        const DWORD observed=GetClipboardSequenceNumber();
        if(!sequence.consume(observed))return;
        const Scope expected=*current;
        std::wstring text;
        for(int attempt=0;;++attempt){
            const auto error=read(observed,true,text);
            if(!error)break;
            if(attempt>=3||strcmp(error,"clipboard_busy")!=0||
               WaitForSingleObject(stop,20)!=WAIT_TIMEOUT||GetClipboardSequenceNumber()!=observed)return;
            refresh();
            if(!subscribed||!current||!(*current==expected))return;
        }
        // Serialize the final check with opting out and switching learning off.
        // A delayed clipboard read holds neither the settings lock nor the editor.
        settingsDirectory();
        zapset::Writer gate;
        const auto option=consent();
        const auto next=option?scope(*option):std::nullopt;
        MSG transition{};
        if(stopping()||!next||!(*next==expected)||!sessionUnlocked()||!inputDesktop()||
           PeekMessageW(&transition,window,WM_WTSSESSION_CHANGE,WM_WTSSESSION_CHANGE,PM_NOREMOVE)||
           GetClipboardSequenceNumber()!=observed)return;
        auto result=request({{"op","history_add"},{"text",utf8(text)}},expected.profile);
        if(result.contains("id")&&!result.contains("error"))notifyManager(auth,true);
    }

    static LRESULT CALLBACK handle(HWND window,UINT message,WPARAM w,LPARAM l) {
        if(message==WM_NCCREATE) {
            auto create=reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto self=reinterpret_cast<Listener*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if(self)try {
            if(message==WM_CLIPBOARDUPDATE){self->capture();return 0;}
            if(message==WM_WTSSESSION_CHANGE){
                self->suspend();
                self->refresh();
                return 0;
            }
        } catch(...) {
            self->release();
            notifyManager(self->auth);
        }
        return DefWindowProcW(window,message,w,l);
    }

public:
#ifdef ZAPIME_HISTORY_PROBE
    explicit Listener(HANDLE done):stop(done),auth(logon(GetCurrentProcess())){}
#else
    Listener(HANDLE done,const fs::path &dir):stop(done),installation(dir),auth(logon(GetCurrentProcess())){}
#endif
    ~Listener(){
        const bool had=leaderHeld;
        release();
        if(window)DestroyWindow(window);
        if(had)notifyManager(auth);
    }

    void run() {
        leader.reset(CreateMutexW(nullptr,FALSE,key().c_str()));
        if(!leader)return;
        if(!GetClassInfoExW(GetModuleHandleW(nullptr),className,&classInfo)) {
            classInfo.cbSize=sizeof(classInfo);
            classInfo.hInstance=GetModuleHandleW(nullptr);
            classInfo.lpszClassName=className;
            classInfo.lpfnWndProc=handle;
            if(!RegisterClassExW(&classInfo)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
        }
        window=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,className,L"",WS_POPUP,
            0,0,0,0,nullptr,nullptr,GetModuleHandleW(nullptr),this);
        if(!window)return;
        struct SettingChanges {
            HANDLE watch=INVALID_HANDLE_VALUE;
            ~SettingChanges(){reset();}
            void reset(){
                if(watch!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(watch);
                watch=INVALID_HANDLE_VALUE;
            }
        } changes;
        changes.watch=FindFirstChangeNotificationW(settingsDirectory().c_str(),FALSE,FILE_NOTIFY_CHANGE_FILE_NAME);
        while(!stopping()) {
            try{refresh();}
            catch(...){release();}
#ifndef ZAPIME_HISTORY_PROBE
            if(!enabled||stopping())return;
#endif
            const bool watching=changes.watch!=INVALID_HANDLE_VALUE;
            HANDLE events[]={stop,changes.watch};
            const DWORD result=MsgWaitForMultipleObjectsEx(watching?2:1,events,
                enabled||!watching?500:INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(result==WAIT_OBJECT_0||result==WAIT_FAILED)return;
            if(watching&&result==WAIT_OBJECT_0+1&&!FindNextChangeNotification(changes.watch))changes.reset();
            MSG msg{};
            while(!stopping()&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

private:
    WNDCLASSEXW classInfo{sizeof(WNDCLASSEXW)};
};

} // namespace

bool availableDesktop() noexcept { return sessionUnlocked() && inputDesktop(); }

Json status() {
    try {
        auto stored=consent();
        if(!stored)return {{"enabled",false},{"active",false},{"error","storage"}};
        const bool enabled=stored->enabled;
        Handle event;
        if(enabled&&!isolated())event.reset(OpenEventW(SYNCHRONIZE,FALSE,(key()+L".active").c_str()));
        return {{"enabled",enabled},{"active",event&&WaitForSingleObject(event.h,0)==WAIT_OBJECT_0}};
    }catch(...){return {{"enabled",false},{"active",false},{"error","storage"}};}
}

#ifndef ZAPIME_HISTORY_PROBE
static fs::path ownImage(){
    std::wstring buf(32768,0);
    auto len=GetModuleFileNameW(nullptr,buf.data(),static_cast<DWORD>(buf.size()));
    if(!len||len>=buf.size())throw std::runtime_error("history module");
    buf.resize(len);
    return fs::path(buf);
}

static bool startBackground(){
    if(isolated())return true;
    if(zapipc::routeManager(true))return false;
    const auto image=ownImage();
    std::wstring command=L"\""+image.wstring()+L"\" --clipboard-history";
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(image.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                       nullptr,image.parent_path().c_str(),&startup,&pi))return false;
    Handle process(pi.hProcess),thread(pi.hThread);
    // Only the settings worker waits for startup. A locked desktop may not be subscribed.
    DWORD result=WaitForSingleObject(process.h,150);
    DWORD code=1;
    return result==WAIT_TIMEOUT||(result==WAIT_OBJECT_0&&GetExitCodeProcess(process.h,&code)&&code==0);
}

int runBackground(){
    if(isolated())return 2;
    const auto dir=ownImage().parent_path();
    const auto name=L"Local\\ZapIME.History."+dir.filename().wstring()+L".stop";
    // The lifetime gate stays owned even when the subscription is paused.
    Handle stop(CreateEventW(nullptr,TRUE,FALSE,name.c_str()));
    if(!stop)return 3;
    if(GetLastError()==ERROR_ALREADY_EXISTS)return 0;
    const auto option=consent();
    if(!option||!option->enabled)return 0;
    Listener(stop.h,dir).run();
    return 0;
}
#endif

Json enable(bool enabled) {
    try {
        {
            const auto dir=settingsDirectory();
            zapset::Writer gate;
            const auto stored=consent();
            if(!stored||stored->revision==std::numeric_limits<uint64_t>::max())return {{"error","storage"}};
            if(stored->enabled==enabled)return status();
            const auto path=dir/L"clipboard-history.json";
            const auto staging=dir/L"clipboard-history.pending.json";
            const auto next=Json{{"revision",stored->revision+1},{"enabled",enabled}}.dump();
            if(!DeleteFileW(staging.c_str())&&GetLastError()!=ERROR_FILE_NOT_FOUND)return {{"error","storage"}};
            Handle file(CreateFileW(staging.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
            DWORD written=0;
            if(!file||!WriteFile(file.h,next.data(),static_cast<DWORD>(next.size()),&written,nullptr)||
               written!=next.size()||!FlushFileBuffers(file.h))return {{"error","storage"}};
            file.reset();
            if(!MoveFileExW(staging.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                return {{"error","storage"}};
        }
#ifndef ZAPIME_HISTORY_PROBE
        if(enabled){
            bool started=false;
            try{started=startBackground();}catch(...){}
            if(!started){
                enable(false);
                return {{"error","storage"}};
            }
        }
#endif
        return status();
    }catch(...){return {{"error","storage"}};}
}

Json save(DWORD sequence,const fs::path &profile) {
    try {
        if(profile.empty()||database()!=profile)return {{"error","account_changed"}};
        std::wstring value;
        if(const char *error=read(sequence,false,value))return {{"error",error}};
        return request({{"op","history_add"},{"text",utf8(value)}},profile);
    }catch(...){return {{"error","storage"}};}
}

// Explicitly copying an answer is a new ordinary clipboard write. Unlike a
// history replay, it must respect the user's normal recording preference.
bool copyAnswer(HWND owner,const std::wstring &text){
    DWORD pid=0;
    if(!owner||!GetWindowThreadProcessId(owner,&pid)||pid!=GetCurrentProcessId()||
       text.empty()||text.find(L'\0')!=text.npos||text.size()>32768)return false;
    GlobalMemory value(text.c_str(),(text.size()+1)*sizeof(wchar_t));
    if(!value.handle)return false;
    ClipboardLock lock(owner);
    return lock.opened&&EmptyClipboard()&&value.transfer(CF_UNICODETEXT);
}

Json copy(HWND owner,const std::wstring &text) {
    DWORD pid=0;
    if(!owner||!GetWindowThreadProcessId(owner,&pid)||pid!=GetCurrentProcessId()||
       text.empty()||text.find(L'\0')!=text.npos||text.size()>maxText)return {{"error","invalid"}};
    const UINT format=RegisterClipboardFormatW(ownFormat);
    const BYTE marker=1;
    GlobalMemory sentinel(&marker,sizeof(marker)),value(text.c_str(),(text.size()+1)*sizeof(wchar_t));
    if(!format||!sentinel.handle||!value.handle)return {{"error","storage"}};
    ClipboardLock lock(owner);
    if(!lock.opened)return {{"error","clipboard_busy"}};
    if(!EmptyClipboard()||!sentinel.transfer(format)||!value.transfer(CF_UNICODETEXT))
        return {{"error","clipboard_busy"}};
    return {{"copied",true}};
}

#ifdef ZAPIME_HISTORY_PROBE
Monitor::Monitor() noexcept {
    if(isolated())return;
    stop.reset(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if(!stop)return;
    HANDLE duplicate=nullptr;
    auto current=GetCurrentProcess();
    if(!DuplicateHandle(current,stop.h,current,&duplicate,SYNCHRONIZE,FALSE,0))return;
    try {
        std::thread([duplicate] {
            // Keep the stop handle alive even if an external delayed-rendering
            // clipboard owner blocks while this process is closing the manager.
            Handle owned(duplicate);
            try{Listener(owned.h).run();}catch(...){}
        }).detach();
    }catch(...){CloseHandle(duplicate);}
}

Monitor::~Monitor(){if(stop)SetEvent(stop.h);}
#endif

} // namespace zaplib::history
