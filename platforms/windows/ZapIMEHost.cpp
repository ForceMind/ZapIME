// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "Channel.h"
#include "CandidateBar.h"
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
    Json selection=nullptr;
    HWND editor=nullptr;
    uint64_t epoch=0,generation=0;
    explicit Popup(HWND sink):target(sink),bar(this,click){}
    static void click(void *data,size_t index,uint64_t version,const std::wstring &){
        auto &s=*static_cast<Popup*>(data);
        if(s.update||!s.selection.is_null()||s.generation!=version)return;
        s.selection={{"index",index},{"generation",version},{"epoch",s.epoch},
                     {"editor",reinterpret_cast<uintptr_t>(s.editor)}};
        if(!PostMessageW(s.target,picked,0,0))s.selection=nullptr;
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
    PopupQueue ui;
    Json view;
    Json run(const Json &op){
        auto text=op.dump();
        auto buffer=zapime_request(engine,reinterpret_cast<const uint8_t*>(text.data()),text.size());
        struct Guard{ZapBuffer buffer;~Guard(){zapime_buffer_free(buffer);}} guard{buffer};
        return Json::parse(buffer.data,buffer.data+buffer.len);
    }
public:
    Host(HWND sink,DWORD pid):target(sink),owner(pid){}
    ~Host(){if(engine)zapime_close(engine);}
    bool open(const fs::path &dir){
        DWORD pid=0;
        if(!GetWindowThreadProcessId(target,&pid)||pid!=owner)return false;
        PWSTR data=nullptr;
        if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&data)))return false;
        fs::path root=fs::path(data)/L"ZapIME";CoTaskMemFree(data);
        Json config={{"resources",(dir/L"EngineResources").u8string()},{"data",(root/L"data").u8string()},
                     {"cache",(root/L"cache").u8string()},{"private",true}};
        auto text=config.dump();
        engine=zapime_open(reinterpret_cast<const uint8_t*>(text.data()),text.size());
        if(!engine)return false;
        view=run({{"op","view"}});
        return view.contains("generation")&&!view.contains("error")&&ui.start(target);
    }
    Json dispatch(const Json &in){
        auto action=in.at("action").get<std::string>();
        if(action=="take")return ui.query([](Popup &p){
            Json result=nullptr;result.swap(p.selection);return result;
        });
        if(action=="hide"){ui.post([](Popup &p){p.selection=nullptr;p.finish();p.bar.hide();});return true;}
        if(action=="dismiss"){ui.post([](Popup &p){p.bar.dismissHint();});return true;}
        if(action=="turn"){
            ui.post([forward=in.at("forward").get<bool>()](Popup &p){p.selection=nullptr;p.bar.turn(forward);});
            return true;
        }
        if(action=="navigate"){
            ui.post([down=in.at("down").get<bool>()](Popup &p){p.selection=nullptr;p.bar.navigate(down);});
            return true;
        }
        if(action=="highlight")return ui.query([](Popup &p){return p.bar.highlighted();});
        if(action=="index")return ui.query([i=in.at("local").get<size_t>()](Popup &p){return p.bar.index(i);});
        if(action=="engine"){
            auto &op=in.at("operation");
            const auto &name=op.at("op");
            if(name!="view"&&name!="reset"&&name!="key"&&name!="command"&&name!="select"&&name!="caret")
                throw std::runtime_error("unsupported operation");
            if(name=="view")return view;
            ui.post([](Popup &p){
                p.selection=nullptr;
                if(!p.update)p.update=std::make_unique<zapui::CandidateBar::Update>(p.bar);
            });
            view=run(op);
            if(view.contains("error")){ui.post([](Popup &p){p.update.reset();});return view;}
#ifdef ZAP_BASELINE
            return view;
#else
            // The second service build sends only the TSF edit projection.
            // UI-only state remains local to the engine.
            Json result=Json::object();
            for(auto key:{"code","generation","commit","preedit","candidates","caret"})
                if(view.contains(key))result[key]=view.at(key);
            return result;
#endif
        }
        if(action!="show")throw std::runtime_error("invalid action");
        auto window=reinterpret_cast<HWND>(in.at("editor").get<uintptr_t>());
        DWORD pid=0;
        if(!GetWindowThreadProcessId(window,&pid)||pid!=owner)throw std::runtime_error("foreign editor");
        auto &r=in.at("rect");
        RECT rect{r.at(0).get<LONG>(),r.at(1).get<LONG>(),r.at(2).get<LONG>(),r.at(3).get<LONG>()};
        auto mode=in.at("mode").get<std::string>();
        std::vector<std::wstring> words;
        if(mode.empty()){
            if(view.at("generation")!=in.at("generation"))throw std::runtime_error("stale view");
            for(auto &word:view.at("candidates"))words.push_back(widen(word.get<std::string>()));
        }
        ui.post([window,rect,entries=std::move(words),hint=widen(mode),
                 epoch=in.at("epoch").get<uint64_t>(),version=in.at("generation").get<uint64_t>()](Popup &p)mutable{
            p.editor=window;p.epoch=epoch;p.generation=version;p.selection=nullptr;
            p.bar.show(GetModuleHandleW(nullptr),window,rect,std::move(entries),version,std::move(hint));
            p.finish();
        });
        return true;
    }
};
}

int wmain(int argc,wchar_t **argv){
    if(argc!=5)return 2;
    try{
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
        Host host(reinterpret_cast<HWND>(frame.target),frame.owner);
        if(!host.open(fs::path(path).parent_path()))return 3;
        frame.write({{"image",fs::path(path).filename().u8string()}});
        frame.ready=1;SetEvent(reply.h);
        HANDLE events[]={stop.h,request.h};
        uint32_t serial=0;
        for(;;){
            DWORD state=WaitForMultipleObjects(2,events,FALSE,INFINITE);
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
