// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Called only after the disposable profile probe's hosted-runner, empty
// language fixture and process-local activation checks. No remote debugging.
static void browserExercise(){
    auto scope=env(L"ZAPIME_TEST_LIBRARY_ID");
    require(scope.size()==32&&zaplib::root().parent_path().filename()==L"isolated","browser_scope");
    auto dir=fs::temp_directory_path()/(L"ZapIME-browser-"+scope);
    require(fs::create_directory(dir),"browser_directory");
    auto file=dir/L"input.html";
    std::ofstream page(file);
    page<<R"HTML(<!doctype html><meta charset=utf-8><title>ZapIME-loading</title>
    <textarea autofocus spellcheck="false" rows="6" cols="60"></textarea>
    <script>
    const box=document.querySelector("textarea");
    let composing=false;
    function report(){
      document.title=document.activeElement!==box?"ZapIME-blur":
        composing?"ZapIME-composing":box.value==="\u4f60\u597d"?"ZapIME-committed":
        box.value?"ZapIME-other":"ZapIME-ready";
    }
    box.oncompositionstart=()=>{composing=true;report()};
    box.oncompositionend=()=>{composing=false;report()};
    box.oninput=box.onfocus=box.onblur=report;
    window.onload=()=>{box.focus();report()};
    </script>)HTML";
    page.close();require(page.good(),"browser_fixture");
    const fs::path chrome=fs::path(env(L"ProgramFiles"))/L"Google/Chrome/Application/chrome.exe";
    require(fs::is_regular_file(chrome),"chrome_installation");
    auto command=L"\""+chrome.wstring()+L"\" --no-first-run --no-default-browser-check "
        L"--disable-background-networking --disable-sync --disable-background-mode --user-data-dir=\""+
        (dir/L"profile").wstring()+L"\" --app=\"file:///"+file.generic_wstring()+L"\"";
    STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
    require(CreateProcessW(chrome.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi),
            "browser_start");
    CloseHandle(pi.hThread);
    zapipc::Handle process(pi.hProcess);
    HWND window=nullptr;
    auto owns=[&](HWND h){
        DWORD pid=0;
        return h&&GetWindowThreadProcessId(h,&pid)&&pid==pi.dwProcessId&&
            WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;
    };
    auto titled=[&](HWND h,const wchar_t *state){
        wchar_t title[96]{};
        return owns(h)&&GetWindowTextW(h,title,96)>0&&wcsstr(title,state)!=nullptr;
    };
    auto wait=[](auto condition,DWORD limit){
        auto until=GetTickCount64()+limit;
        do{if(condition())return true;pumpFor(25);}while(GetTickCount64()<until);
        return condition();
    };
    auto close=[&]{
        if(owns(window))PostMessageW(window,WM_CLOSE,0,0);
        return wait([&]{return WaitForSingleObject(process.h,0)==WAIT_OBJECT_0;},4000);
    };
    try{
        require(wait([&]{
            for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,L"Chrome_WidgetWin_1",nullptr));){
                if(!owns(h)||!IsWindowVisible(h))continue;
                window=h;
                if(GetForegroundWindow()!=h)SetForegroundWindow(h);
                if(GetForegroundWindow()==h&&titled(h,L"ZapIME-ready"))return true;
            }
            return false;
        },12000),"browser_autofocus");
        auto stage=[&]{
            uintptr_t value=0;
            for(HWND h=nullptr;(h=FindWindowExW(HWND_MESSAGE,h,L"STATIC",nullptr));)
                if(owns(h))value=std::max(value,exercise::prop(h,L"ZapIME.Stage"));
            return value;
        };
        auto press=[&](WORD key,bool switching=false){
            require(window==GetForegroundWindow()&&titled(window,L"ZapIME-"),"browser_focus");
            INPUT keys[4]{};UINT n=0;
            auto add=[&](WORD vk,DWORD flags){
                auto &k=keys[n++];k.type=INPUT_KEYBOARD;k.ki.wVk=vk;k.ki.dwFlags=flags;
                k.ki.wScan=static_cast<WORD>(MapVirtualKeyW(vk,MAPVK_VK_TO_VSC));
            };
            if(switching)add(VK_LWIN,KEYEVENTF_EXTENDEDKEY);
            add(key,0);add(key,KEYEVENTF_KEYUP);
            if(switching)add(VK_LWIN,KEYEVENTF_EXTENDEDKEY|KEYEVENTF_KEYUP);
            require(SendInput(n,keys,sizeof(INPUT))==n,"browser_input");
        };
        // The shell may give the new foreground browser its previous input
        // source. Use ordinary switching only on this isolated app window.
        for(int i=0;i<4&&!wait([&]{return stage()!=0;},600);++i){
            require(titled(window,L"ZapIME-ready"),"browser_switch_target");
            press(VK_SPACE,true);pumpFor(500);
        }
        std::cout<<"browser_probe activation="<<stage()<<std::endl;
        require(stage()!=0&&titled(window,L"ZapIME-ready"),"browser_active_zapime");
        uintptr_t last=0;
        {
            std::optional<VisibilityTrace> trace;
            for(auto key:std::string("NIHAO")){
                press(static_cast<WORD>(key));
                pumpFor(125);
                auto popup=editorPopup(pi.dwProcessId);
                auto current=exercise::prop(popup,L"ZapIME.CandidateGeneration");
                std::cout<<"browser_probe stage="<<stage()<<" generation="<<current
                         <<" hides="<<(trace?trace->hides:0)<<std::endl;
                require(popup&&current>last,"browser_new_candidate_frame");
                if(!trace)trace.emplace(pi.dwProcessId);
                trace->check();last=current;
            }
            pumpFor(200);trace->check();
            require(titled(window,L"ZapIME-composing"),"browser_composition");
        }
        press('1');
        require(wait([&]{return titled(window,L"ZapIME-committed")&&!editorPopup(pi.dwProcessId);},2000),
                "browser_committed_value");
    }catch(...){
        std::cout<<"browser_probe closed_after_failure="<<close()<<std::endl;
        throw;
    }
    require(close(),"browser_exit");
    // Chrome's disposable profile remains in runner temp, outside artifacts.
    std::cout<<"PASS Chrome TSF candidate continuity, commit and exit\n";
}
