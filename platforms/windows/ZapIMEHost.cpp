// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "Channel.h"
#include "CandidateBar.h"
#include "../common/zapime.h"
#include <shlobj.h>
#include <filesystem>
#include <memory>
#include <imm.h>
#pragma comment(lib,"imm32.lib")
using namespace zapipc;
namespace fs=std::filesystem;

namespace {
class Host {
    uint64_t engine=0;
    HWND target;
    DWORD owner;
    zapui::CandidateBar bar;
    std::unique_ptr<zapui::CandidateBar::Update> update;
    Json view,selection=nullptr;
    HWND editor=nullptr;
    uint64_t epoch=0;
    static void click(void *data,size_t index,uint64_t generation,const std::wstring &){
        auto &s=*static_cast<Host*>(data);
        if(s.update||!s.selection.is_null()||s.view.at("generation")!=generation)return;
        s.selection={{"index",index},{"generation",generation},{"epoch",s.epoch},
                     {"editor",reinterpret_cast<uintptr_t>(s.editor)}};
        // This message is only a wakeup. The TSF side obtains the actual
        // outstanding click through the private channel, once.
        if(!PostMessageW(s.target,picked,0,0))s.selection=nullptr;
    }
    Json run(const Json &op){
        auto text=op.dump();
        auto buffer=zapime_request(engine,reinterpret_cast<const uint8_t*>(text.data()),text.size());
        struct Guard{ZapBuffer buffer;~Guard(){zapime_buffer_free(buffer);}} guard{buffer};
        return Json::parse(buffer.data,buffer.data+buffer.len);
    }
    void finish(){
        if(update)update->finished=true;
        update.reset();
    }
public:
    Host(HWND sink,DWORD pid):target(sink),owner(pid),bar(this,click){}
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
        return view.contains("generation")&&!view.contains("error")&&bar.prepare(GetModuleHandleW(nullptr));
    }
    Json dispatch(const Json &in){
        auto action=in.at("action").get<std::string>();
        if(action=="take"){
            Json result=nullptr;
            result.swap(selection);
            return result;
        }
        if(action=="hide"){selection=nullptr;finish();bar.hide();return true;}
        if(action=="dismiss"){bar.dismissHint();return true;}
        if(action=="turn"){selection=nullptr;bar.turn(in.at("forward").get<bool>());return true;}
        if(action=="navigate"){selection=nullptr;bar.navigate(in.at("down").get<bool>());return true;}
        if(action=="highlight")return bar.highlighted();
        if(action=="index")return bar.index(in.at("local").get<size_t>());
        if(action=="engine"){
            selection=nullptr;
            auto &op=in.at("operation");
            const auto &name=op.at("op");
            if(name!="view"&&name!="reset"&&name!="key"&&name!="command"&&name!="select"&&name!="caret")
                throw std::runtime_error("unsupported operation");
            if(name=="view")return view;
            update=std::make_unique<zapui::CandidateBar::Update>(bar);
            view=run(op);
            if(view.contains("error")){update.reset();return view;}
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
        editor=window;epoch=in.at("epoch").get<uint64_t>();selection=nullptr;
        bar.show(GetModuleHandleW(nullptr),editor,rect,std::move(words),
                 in.at("generation").get<uint64_t>(),widen(mode));
        finish();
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
            DWORD state=MsgWaitForMultipleObjectsEx(2,events,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(state==WAIT_OBJECT_0)return 0;
            if(state==WAIT_OBJECT_0+1){
                if(frame.sequence!=++serial)return 4;
                auto input=frame.read();
                frame.phase=2;
                // Never wait in the editor for a popup to paint. Its first
                // CreateWindow can itself require the editor to pump messages.
                // Take a private copy before releasing the single request slot.
                if(input.at("action")=="show"){
                    frame.phase=5;
                    frame.write(true);
                    if(!SetEvent(reply.h))return 4;
                    host.dispatch(input);
                }else{
                    if(input.at("action")=="engine")frame.phase=6;
                    frame.write(host.dispatch(input));
                    if(!SetEvent(reply.h))return 4;
                }
                frame.phase=3;
            }else if(state!=WAIT_OBJECT_0+2)return 4;
            MSG msg;
            frame.phase=4;
            for(unsigned i=0;i<32&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i){
                if(msg.message==WM_QUIT)return 0;
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
            frame.phase=1;
        }
    }catch(...){return 5;}
}
