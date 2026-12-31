// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "Channel.h"
#include "ManagerRoute.h"
#include "SettingsMonitor.h"
#include "ClipboardHistory.h"
#include "CandidateBar.h"
#include "PersonalRows.h"
#include "Ranking.h"
#include "QuickClipboard.h"
#include "../common/zapime.h"
#include <shlobj.h>
#include <filesystem>
#include <memory>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <atomic>
#include <imm.h>
#include "GlobalQuick.h"
namespace zapassistant { int run(HWND root,HWND editor,ULONG_PTR ticket); }
#pragma comment(lib,"imm32.lib")
using namespace zapipc;
namespace fs=std::filesystem;

namespace {
// Only this thread owns the HWND, fonts, hit testing and pending click.
// The editor may be waiting for the engine while the compositor is busy.
struct Popup {
    HWND target;
    zapui::CandidateBar bar;
    std::unique_ptr<zapui::CandidateBar::Update> update;
    std::deque<Json> pending;
    HWND editor=nullptr;
    uint64_t epoch=0,generation=0;
    zaprank::Order order;
    std::string undo;
    zapui::QuickClipboard quick;
    explicit Popup(HWND sink):target(sink),bar(this,click),quick([this](Json event){notify(std::move(event));}){}
    void retire(){
        epoch=0;editor=nullptr;order={};undo.clear();pending.clear();bar.dismissMenu();
    }
    void notify(Json event){
        if(!epoch||!editor||update||pending.size()>=16)return;
        event["editor"]=reinterpret_cast<uintptr_t>(editor);
        event["epoch"]=epoch;event["generation"]=generation;
        pending.push_back(std::move(event));
        if(!PostMessageW(target,picked,0,0))pending.pop_back();
    }
    static void click(void *data,size_t index,uint64_t version,const std::wstring &){
        auto &s=*static_cast<Popup*>(data);
        if(s.generation==version)s.notify({{"kind","select"},{"index",s.order.original(index)}});
    }
    void finish(){
        if(update)update->finished=true;
        update.reset();
    }
};

class PopupQueue {
    using Task=std::function<void(Popup&)>;
    std::mutex lock;
    std::deque<Task> tasks;
    Handle wake{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    std::atomic<bool> closing{false};
    std::thread ui;
    void loop(Popup &popup){
        while(!closing){
            auto state=MsgWaitForMultipleObjectsEx(1,&wake.h,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(state!=WAIT_OBJECT_0&&state!=WAIT_OBJECT_0+1)throw std::runtime_error("popup wait");
            std::deque<Task> batch;
            {std::lock_guard<std::mutex> guard(lock);tasks.swap(batch);}
            for(auto &task:batch){
                if(closing)return;
                task(popup);
            }
            MSG msg;
            for(unsigned i=0;i<32&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i){
                if(msg.message==WM_QUIT)throw std::runtime_error("popup closed");
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
        }
    }
public:
    ~PopupQueue(){
        if(ui.joinable()){closing=true;SetEvent(wake.h);ui.join();}
    }
    bool start(HWND sink){
        if(!wake)return false;
        std::promise<bool> ready;
        auto result=ready.get_future();
        ui=std::thread([this,sink,p=std::move(ready)]()mutable{
            try{
                Popup popup(sink);
                bool ok=popup.bar.prepare(GetModuleHandleW(nullptr));
                p.set_value(ok);
                if(ok)loop(popup);
            }catch(...){ExitProcess(5);}
        });
        return result.get();
    }
    void post(Task t){
        {std::lock_guard<std::mutex> guard(lock);
         if(tasks.size()>=32)throw std::runtime_error("popup backlog");
         tasks.push_back(std::move(t));}
        if(!SetEvent(wake.h))throw std::runtime_error("popup wake");
    }
    // Queries are ordered after previous turns and renders. The TSF side
    // still bounds the whole request and retires an unresponsive service.
    template<class F> Json query(F fn){
        auto task=std::make_shared<std::packaged_task<Json(Popup&)>>(std::move(fn));
        auto answer=task->get_future();
        post([task](Popup &p){(*task)(p);});
        return answer.get();
    }
};

class Host {
    uint64_t engine=0;
    HWND target;
    DWORD owner;
    zapset::Monitor &settings;
    zapset::Settings active;
    // Only the engine thread owns this pointer. A queued render can be
    // superseded by the next edit, never across a click, turn or index query.
    std::shared_ptr<std::atomic<bool>> queuedFrame;
    std::atomic<size_t> firstPresented{0};
    std::atomic<bool> storageFailed{false};
    zapjournal::Method journalMethod=zapjournal::other;
    bool journalFirst=false;
    const std::string activation=std::to_string(GetCurrentProcessId())+"/"+std::to_string(GetTickCount64())+"/";
    PopupQueue ui;
    zaplib::LibraryWorker library; // joins before the UI thread
    zaplib::LibraryWorker journalWriter;
    zaplib::PersonalRows rows;
    zaplib::SelectionChain pieces;
    Json view,config,proposed=nullptr;
    uint64_t editorEpoch=0;
    zaprank::Worker ranking;
    std::shared_ptr<zaprank::Forecast> forecast;
    Json run(const Json &op){
        auto text=op.dump();
        auto buffer=zapime_request(engine,reinterpret_cast<const uint8_t*>(text.data()),text.size());
        struct Guard{ZapBuffer buffer;~Guard(){zapime_buffer_free(buffer);}} guard{buffer};
        return Json::parse(buffer.data,buffer.data+buffer.len);
    }
    void predict(const Json &in,bool afterSelection=false)noexcept{
        forecast.reset();
        try{
            const auto prefs=settings.snapshot();
            if(!prefs.learning||(afterSelection&&active.revision!=prefs.revision)||!view.value("code","").empty()||
               !in.contains("context")||!in.contains("editor"))return;
            auto window=reinterpret_cast<HWND>(in.at("editor").get<uintptr_t>());
            DWORD pid=0;
            if(GetWindowThreadProcessId(window,&pid)&&pid==owner)
                forecast=ranking.predict(window,prefs.revision,in.at("context").get<std::string>());
        }catch(...){}
    }
    Json process(Json op,bool personal){
        journalMethod=zapjournal::other;
        proposed=nullptr;
        if(op.at("op")!="select"||!personal||!active.learning||!rows.available||
           !pieces.continues(rows,active.revision))pieces={};
        // Freeze rendering, decoder and selection mapping for one composition.
        if(op.at("op")=="key"&&!configureIdle())return {{"error","windows_options_failed"}};
        Json chosen=nullptr;
        bool exact=false,whole=false,literalSingle=false;
        Json trial=nullptr;
        std::string previousCode;
        if(op.at("op")=="select"){
            const size_t index=op.at("index").get<size_t>();
            if(view.at("generation")!=op.at("generation")||index>=rows.entries.size()){
                pieces={};
                return {{"error","stale_generation"}};
            }
            auto &entry=rows.entries[index];
            if(personal&&(settings.journal()&zapjournal::statsBit)&&!entry.symbol&&!entry.snippet()){
                auto reading=entry.reading;
                if(reading.empty()&&entry.single)reading=rows.singles.value(entry.text,"");
                auto code=rows.code;
                if(!entry.complete&&!reading.empty()){
                    auto n=std::count_if(reading.begin(),reading.end(),[](char c){return c!=' ';});
                    if(n>0&&static_cast<size_t>(n)<code.size())code.resize(n);
                }
                journalMethod=zapjournal::spelling(code,reading);
                journalFirst=index==firstPresented.load();
            }
            if(entry.source==SIZE_MAX&&!entry.record.is_null()){
                if(!personal)return {{"error","private_session"}};
                auto check=library.bounded({{"op","get"},{"id",entry.record.at("id")},{"rev",entry.record.at("rev")}},25,rows.profile);
                if(!check.contains("row")||check.at("row").at("text")!=entry.text)
                    return {{"error","stale_record"}};
            }
            if(personal&&active.learning&&rows.available&&entry.customizable()){
                whole=!entry.reading.empty();
                previousCode=whole?entry.reading:rows.code;
                chosen=entry.text;
                literalSingle=entry.single&&rows.singles.value(entry.text,"")==rows.code;
                if(entry.trial())trial=entry.record;
                exact=(entry.exact||entry.single)&&entry.source!=SIZE_MAX;
            }
            if(entry.source==SIZE_MAX){
                if(!entry.symbol&&(!personal||entry.record.is_null()))return {{"error","invalid_mapping"}};
                view=run({{"op","reset"}});
                if(!view.contains("error"))view["commit"]=entry.text;
            }else{
                op["index"]=entry.source;
                view=run(op);
            }
            if(!view.contains("error")&&personal&&active.learning&&rows.available&&!entry.complete)
                pieces.append(rows,entry,view,active.revision);
            else if((!whole&&!literalSingle)||!trial.is_null()||view.contains("error"))pieces={};
        }else view=run(op);
        if(view.contains("error"))return view;
        if(chosen.is_string()&&view.at("commit")==chosen&&view.at("preedit")==""&&!previousCode.empty()&&!rows.profile.empty()){
            proposed={{"op","learn"},{"code",previousCode},{"text",chosen},{"exact",exact},
                      {"whole",whole},{"literalSingle",literalSingle},{"_profile",rows.profile.u8string()}};
            if(!trial.is_null()){
                proposed["trial"]=true;proposed["id"]=trial.at("id");proposed["rev"]=trial.at("rev");
            }
        }
        rows.project(view,personal,library,active.learning&&settings.snapshot().learning);
        view.erase("complete");
        if(!proposed.is_null()&&settings.snapshot().learning)view["predict"]=true;
        if(personal&&active.learning&&settings.snapshot().learning&&rows.available&&rows.rankablePrefix(true)>=2&&
           view.value("caret",SIZE_MAX)==view.value("code","").size())
            // The composition already supplies sentence context. Do not ask
            // the editor for surrounding text on this path.
            view[rows.sentenceCount?"sentence_rank":"rank"]=true;
#ifdef ZAP_BASELINE
        return view;
#else
        Json result=Json::object();
        for(auto key:{"code","generation","commit","preedit","candidates","caret","rank","predict"})
            if(view.contains(key))result[key]=view.at(key);
        return result;
#endif
    }
    void menuResult(uint64_t stamp,const std::wstring &label,const std::string &undo){
        ui.post([stamp,label,undo](Popup &p){
            if(p.epoch!=stamp||p.update)return;
            p.undo=undo;p.bar.menuResult(label,!undo.empty());
        });
    }
    void change(const Json &in){
        const auto stamp=in.at("epoch").get<uint64_t>();
        if(stamp!=editorEpoch||in.at("generation")!=view.at("generation"))return;
        auto name=in.at("name").get<std::string>();
        Json op=name=="undo"?Json{{"op","undo"},{"token",in.at("token")}}:
            rows.change(name,in.at("index").get<size_t>());
        if(op.is_null())return;
        if(rows.profile.empty())return;
        if(!library.post([this,stamp,name,op,profile=rows.profile]{
            auto answer=zaplib::request(op,profile);
            if(answer.contains("error"))menuResult(stamp,L"记录已变化或操作失败，请重新输入",{});
            else menuResult(stamp,name=="pin"?L"已置顶，下次输入生效":name=="unpin"?L"已取消置顶":
                            name=="delete"?L"已删除学习记录":L"已撤销",answer.value("token",""));
        }))menuResult(stamp,L"操作繁忙，请稍后重试",{});
    }
public:
    Host(HWND sink,DWORD pid,zapset::Monitor &monitor):target(sink),owner(pid),settings(monitor){}
    ~Host(){if(engine)zapime_close(engine);}
    bool configureIdle(){
        if(!view.value("code","").empty()||!proposed.is_null())return true;
        auto next=settings.snapshot();
        if(active.mixed!=next.mixed||active.correction!=next.correction||active.fuzzy!=next.fuzzy){
            auto state=run({{"op","windows_options"},{"mixed",next.mixed},
                            {"correction",next.correction},{"fuzzy",next.fuzzy}});
            if(state.contains("error"))return false;
            view=std::move(state);
        }
        active=next;
        return true;
    }
    bool open(const fs::path &dir){
        DWORD pid=0;
        if(!GetWindowThreadProcessId(target,&pid)||pid!=owner)return false;
        auto root=zaplib::root();
        config={{"resources",(dir/L"EngineResources").u8string()},{"data",(root/L"data").u8string()},
                {"cache",(root/L"cache").u8string()},{"private",true}};
        auto text=config.dump();
        engine=zapime_open(reinterpret_cast<const uint8_t*>(text.data()),text.size());
        if(!engine)return false;
        ranking.start((dir/L"EngineResources"/L"Ranking").u8string());
        view=run({{"op","view"}});
        return view.contains("generation")&&!view.contains("error")&&configureIdle()&&ui.start(target);
    }
    Json dispatch(const Json &in){
        auto action=in.at("action").get<std::string>();
        if(action=="confirmed"){
            const auto flags=settings.journal();
            if(!zapjournal::revision(flags)||in.at("rev")!=zapjournal::revision(flags)||
               in.at("generation")!=view.at("generation"))return false;
            zapjournal::Commit e;
            e.rev=zapjournal::revision(flags);e.app=settings.application();
            e.when=zapjournal::now();
            if((e.history=(flags&zapjournal::historyBit)!=0)){
                e.text=in.at("text").get<std::string>();
                e.scope=activation+std::to_string(e.rev)+"/"+std::to_string(in.at("field").get<uint64_t>());
            }
            if((e.stats=(flags&zapjournal::statsBit)!=0)){
                e.chars=in.at("chars").get<int>();e.elapsed=in.at("elapsed").get<int64_t>();
                if(in.value("selected",false)){e.method=journalMethod;e.first=journalFirst;}
            }
            journalMethod=zapjournal::other;
            if(!journalWriter.post([this,e=std::move(e)]{
                if(storageFailed.exchange(false))zapjournal::markFailure();
                else zapjournal::append(e);
            })){
                storageFailed=true;return false;
            }
            return true;
        }
        // No selection, learning, popup, or engine changes for an editor paste.
        if(action=="predict"){
            if(proposed.is_null()&&view.value("code","").empty())predict(in);
            return true;
        }
        ranking.cancel();
        if(queuedFrame){
            if(action=="engine"&&in.at("operation").at("op")=="key")
                queuedFrame->store(false);
            queuedFrame.reset();
        }
        if(action=="take")return ui.query([](Popup &p){
            if(p.pending.empty())return Json(nullptr);
            auto event=std::move(p.pending.front());p.pending.pop_front();return event;
        });
        if(action=="hide"){
            editorEpoch=0;
            ui.post([](Popup &p){p.retire();p.finish();p.bar.hide();p.quick.close();});return true;
        }
        if(action=="dismiss"){ui.post([](Popup &p){p.bar.dismissHint();});return true;}
        if(action=="closeMenu"){ui.post([](Popup &p){p.bar.dismissMenu();});return true;}
        if(action=="menu"){change(in);return true;}
        if(action=="manageNotice"){
            menuResult(editorEpoch,L"选词或按 Esc 取消组字后进入词库",{});return true;
        }
        if(action=="learn"){
            if(proposed.is_null()||in.at("generation")!=view.at("generation"))return false;
            auto ack=std::move(proposed);proposed=nullptr;
            if(pieces.settings==active.revision)pieces.combine(ack,in.value("context",""));
            pieces={};
            if(view.value("predict",false))predict(in,true);
            return library.post([ack,revision=active.revision]{zapset::learn(ack,revision);});
        }
        if(action=="quickKey"){
            ui.post([key=in.at("key").get<UINT>(),ascii=in.at("text").get<std::string>(),stamp=in.at("epoch").get<uint64_t>()](Popup &p){
                if(p.epoch==stamp)p.quick.key(key,ascii);
            });return true;
        }
        if(action=="turn"||action=="navigate"){
            bool turn=action=="turn";
            ui.post([turn,forward=in.at(turn?"forward":"down").get<bool>()](Popup &p){
                p.pending.clear();p.bar.dismissMenu();
                if(turn)p.bar.turn(forward);else p.bar.navigate(forward);
            });
            return true;
        }
        if(action=="highlight")return ui.query([](Popup &p){return p.order.original(p.bar.highlighted());});
        if(action=="index")return ui.query([i=in.at("local").get<size_t>()](Popup &p){return p.order.original(p.bar.index(i));});
        if(action=="engine"){
            auto &op=in.at("operation");
            const auto &name=op.at("op");
            if(name!="key"||!in.value("personal",false)||!view.value("code","").empty())forecast.reset();
            if(name!="view"&&name!="reset"&&name!="key"&&name!="command"&&name!="select"&&name!="caret")
                throw std::runtime_error("unsupported operation");
            if(name=="view")return view;
            editorEpoch=0;
            ui.post([](Popup &p){
                p.retire();
                if(!p.update)p.update=std::make_unique<zapui::CandidateBar::Update>(p.bar);
            });
            auto out=process(op,in.value("personal",false));
            if(out.contains("error"))ui.post([](Popup &p){p.update.reset();});
            return out;
        }
        auto prior=std::move(forecast);
        if(action!="show"&&action!="quick"&&action!="notice")throw std::runtime_error("invalid action");
        auto window=reinterpret_cast<HWND>(in.at("editor").get<uintptr_t>());
        DWORD pid=0;
        if(!GetWindowThreadProcessId(window,&pid)||pid!=owner)throw std::runtime_error("foreign editor");
        auto &r=in.at("rect");
        RECT rect{r.at(0).get<LONG>(),r.at(1).get<LONG>(),r.at(2).get<LONG>(),r.at(3).get<LONG>()};
        editorEpoch=in.at("epoch").get<uint64_t>();
        if(action=="quick"||action=="notice"){
            ui.post([window,rect,stamp=editorEpoch,notice=action=="notice",cfg=config,prefs=settings.snapshot(),
                     recovery=in.value("recovery",false),app=settings.application()](Popup &p){
                p.retire();p.finish();p.bar.hide();p.quick.close();
                p.editor=window;p.epoch=stamp;
                p.quick.configure(prefs.theme);
                if(notice)p.quick.message(window,rect,L"粘贴未确认，请检查原文");
                else if(recovery)p.quick.recover(window,rect,app);
                else p.quick.open(window,rect,cfg);
            });
            return true;
        }
        auto mode=in.at("mode").get<std::string>();
        std::vector<std::wstring> words;
        if(mode.empty()){
            if(view.at("generation")!=in.at("generation"))throw std::runtime_error("stale view");
            for(auto &word:view.at("candidates"))words.push_back(widen(word.get<std::string>()));
        }
        const bool sentence=mode.empty()&&rows.sentenceCount&&
                            view.value("caret",SIZE_MAX)==view.value("code","").size();
        const bool eligible=mode.empty()&&view.value(sentence?"sentence_rank":"rank",false)&&settings.snapshot().learning&&
                            (sentence||(in.contains("context")&&in.at("context").is_string()));
        const bool contextual=eligible&&(sentence||!in.at("context").get_ref<const std::string&>().empty());
        size_t count=eligible||sentence?std::min<size_t>(8,rows.rankablePrefix(contextual)):0;
        const bool learned=count&&rows.entries.front().evidence>0;
        if(learned&&!contextual)count=0;
        size_t initial=0;
        std::vector<std::wstring> tails;
        std::wstring prefix;
        if(count>=2){
            try{
                if(sentence){
                    if(!zaprank::sentenceTails(words,count,tails,prefix))count=0;
                    else initial=zaprank::firstFrame(tails,count,prefix,learned);
                }else if(rows.entries.front().single){
                    if(prior)initial=prior->pick(window,settings.snapshot().revision,
                        in.at("context").get_ref<const std::string&>(),words,count);
                }else initial=zaprank::firstFrame(words,count,widen(in.at("context").get_ref<const std::string&>()),learned);
            }catch(...){initial=0;count=0;}
        }
        if(mode.empty())queuedFrame=std::make_shared<std::atomic<bool>>(true);
        ui.post([presented=&firstPresented,current=queuedFrame,window,rect,entries=std::move(words),hint=widen(mode),flags=rows.flags(),initial,
                 prefs=mode.empty()?active:settings.snapshot(),
                 epoch=editorEpoch,version=in.at("generation").get<uint64_t>()](Popup &p)mutable{
            // Keep the old frame visible and unclickable until its replacement
            // is ready. The ordered edit, finish/hide and failure paths remain.
            if(current&&!current->load())return;
            p.retire();p.editor=window;p.epoch=epoch;p.generation=version;
            presented->store(initial);
            if(initial){
                zapui::changeLeader(entries,0,initial);
                if(flags.size()==entries.size())zapui::changeLeader(flags,0,initial);
                p.order.promoted=initial;
            }
            p.bar.configure(prefs.theme,prefs.font,prefs.count,prefs.vertical);
            p.bar.show(GetModuleHandleW(nullptr),window,rect,std::move(entries),version,std::move(hint));
            p.bar.setMenu([&p](std::string cmd,size_t index){
                Json event={{"kind",cmd},{"index",p.order.original(index)}};
                if(cmd=="undo")event["token"]=p.undo;
                p.notify(std::move(event));
            },std::move(flags));
            p.finish();
        });
        if(eligible&&count>=2&&(!rows.entries.front().single||!in.at("context").get_ref<const std::string&>().empty())){
            try{
                Json choices=Json::array();
                for(size_t i=0;i<count;++i)
                    choices.push_back(sentence?zaplib::utf8(tails[i]):rows.entries[i].text);
                ranking.submit(std::move(choices),sentence?zaplib::utf8(prefix):in.at("context").get<std::string>(),
                    [queue=&ui,monitor=&settings,presented=&firstPresented,window,stamp=editorEpoch,
                     version=view.at("generation").get<uint64_t>()](zaprank::Worker::Ticket live,size_t pick){
                        queue->post([live,monitor,presented,window,stamp,version,pick](Popup &p){
                            if(!live->load()||p.update||p.editor!=window||p.epoch!=stamp||
                               p.generation!=version||!p.pending.empty()||!monitor->snapshot().learning)return;
                            if(p.bar.promote(pick,p.order.promoted)){p.order.promoted=pick;presented->store(pick);}
                        });
                    },initial);
            }catch(...){} // The original generation is already visible or queued.
        }
        return true;
    }
};
}

int wmain(int argc,wchar_t **argv){
    try{
        const std::wstring mode=argc>1?argv[1]:L"";
        if((argc==4||argc==5)&&mode==L"--assistant"){
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            return zapassistant::run(reinterpret_cast<HWND>(std::stoull(argv[2])),
                reinterpret_cast<HWND>(std::stoull(argv[3])),argc==5?std::stoull(argv[4]):0);
        }
        if(argc==2&&mode==L"--models"){
            if(routeManager(false))return 0;
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            return zaplib::runManager(false,L"",{{"models",true},{"source",0}});
        }
        if(argc==2&&mode==L"--quick-key"){
            if(routeManager(true))return 2;
            ImmDisableIME(static_cast<DWORD>(-1));
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            return zapquick::run();
        }
        if(argc==2&&mode==L"--clipboard-history"){
            // Reject loose builds, stale paths and unverified hosts. Never route to a settings window.
            if(routeManager(true))return 2;
            ImmDisableIME(static_cast<DWORD>(-1));
            return zaplib::history::runBackground();
        }
        if(argc==2&&(mode==L"--settings"||mode==L"--settings-current")){
            if(routeManager(mode==L"--settings-current"))return 0;
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            return zaplib::runManager(false,L"",{{"general",true},{"source",0}});
        }
        if(argc==3&&(mode==L"--manage"||mode==L"--manage-current")){
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            Handle handoff(reinterpret_cast<HANDLE>(std::stoull(argv[2])));
            Mapping channel;channel.open(handoff.h);
            auto initial=channel.p->read();
            if(initial.at("query").get_ref<const std::string&>().size()>1024)return 2;
            Handle source(reinterpret_cast<HANDLE>(initial.at("source").get<uintptr_t>()));
            if(routeManager(mode==L"--manage-current",handoff.h,source.h))return 0;
            return zaplib::runManager(initial.at("clipboard").get<bool>(),widen(initial.at("query").get<std::string>()),initial,handoff.h);
        }
        if(argc!=5)return 2;
        // The worker owns only a non-activating popup, never an IME client.
        ImmDisableIME(static_cast<DWORD>(-1));
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        Handle mapping(reinterpret_cast<HANDLE>(std::stoull(argv[1])));
        Handle request(reinterpret_cast<HANDLE>(std::stoull(argv[2])));
        Handle reply(reinterpret_cast<HANDLE>(std::stoull(argv[3])));
        Handle stop(reinterpret_cast<HANDLE>(std::stoull(argv[4])));
        Mapping channel;channel.open(mapping.h);
        auto &frame=*channel.p;
        if(frame.version!=protocol)return 2;
        wchar_t path[32768]{};
        auto n=GetModuleFileNameW(nullptr,path,32768);
        if(!n||n>=32768)return 2;
        zapset::Monitor settings(frame);
        Host host(reinterpret_cast<HWND>(frame.target),frame.owner,settings);
        if(!host.open(fs::path(path).parent_path()))return 3;
        zapquick::ActiveBridge activeBridge(frame);
        frame.write({{"image",fs::path(path).filename().u8string()}});
        frame.ready=1;SetEvent(reply.h);
        HANDLE events[]={stop.h,request.h,settings.updated.h};
        uint32_t serial=0;
        for(;;){
            DWORD state=WaitForMultipleObjects(settings.updated?3:2,events,FALSE,INFINITE);
            // Prepare changed fuzzy rules while the editor is idle, before its next key.
            if(state==WAIT_OBJECT_0+2){host.configureIdle();continue;}
            if(state==WAIT_OBJECT_0)return 0;
            if(state!=WAIT_OBJECT_0+1||frame.sequence!=++serial)return 4;
            frame.phase=2;
            auto input=frame.read();
            frame.phase=input.at("action")=="engine"?6:5;
            frame.write(host.dispatch(input));
            frame.phase=3;
            if(!SetEvent(reply.h))return 4;
            frame.phase=1;
        }
    }catch(...){return 5;}
}
