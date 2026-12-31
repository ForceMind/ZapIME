// SPDX-License-Identifier: GPL-3.0-only
// View model and commands for the WinUI settings and library pages. The existing settings,
// account and record controllers remain the owners of transactions and drafts.
    Json preview=nullptr,recording=Json::object();
    uint64_t secretEpoch=0,profileEpoch=0;
    size_t localCount=0,localPins=0;
    bool publishPending=false,newHistory=false,historyDirty=false;
    bool clipVisible()const{return settingsPage<0&&clip;}
    void publishLater(){
        if(window&&!publishPending&&fluent::publish){
            publishPending=PostMessageW(window,fluent::update,0,0)!=FALSE;
        }
    }
    void publishView(){
        publishPending=false;
        if(!fluent::publish||!IsWindow(window)||IsIconic(window))return;
        RECT area{};GetClientRect(window,&area);
        if(!area.right||!area.bottom)return;
        Json vm={{"nav",activeNav},{"busy",busy},{"settings",Json(settings)},
                 {"dark",dark},{"known",settingsKnown},{"notice",utf8(settingsNotice)},{"controls",Json::object()}};
        auto &controls=vm["controls"];
        for(int id=301;id<=accountEnd;++id){
            HWND item=child(window,id);
            if(!item||!(GetWindowLongPtrW(item,GWL_STYLE)&WS_VISIBLE))continue;
            bool checked=false;
            for(int i=0;i<4;++i)if(id==scopeId(i))
                checked=account.page==zapaccountui::Page::home?account.enabled(i):account.selection[i];
            if(id==accountShowPassword)checked=passwordShown;
            if(id==accountShowCode)checked=recoveryShown;
            if(id==accountLocal)checked=account.choice=="local";
            if(id==accountRemote)checked=account.choice=="remote";
            if(id==accountBoth)checked=account.choice=="both";
            controls[std::to_string(id)]={{"enabled",IsWindowEnabled(item)!=FALSE},{"checked",checked},
                {"text",id==accountPassword||id==accountRecoveryCode?"":utf8(windowText(item,maxClipboard*2))}};
        }
        auto name=accountText(account.snapshot,"displayName");
        if(name.empty())name=accountText(account.snapshot,"account");
        Json a={{"page",static_cast<int>(account.page)},{"state",account.state()},
            {"server",account.server()},{"candidate",account.candidate()},{"name",utf8(name)},
            {"signedIn",account.signedIn()},{"status",utf8(accountStatusText())},{"note",utf8(accountNote())},
            {"secretEpoch",secretEpoch},{"formIssue",formIssue},{"formNotice",utf8(formNotice)},{"done",account.snapshot.value("done",0)},
            {"total",account.snapshot.value("total",0)},{"busy",accountBusy&&!accountPassive}};
        if(authForm()){
            auto user=windowText(child(window,accountUsername),254);
            if(formIssue=="username"||((formTouched||!user.empty())&&(registration()?!zapaccountui::validUser(user):user.empty())))
                a["userError"]=formIssue=="username"?utf8(formNotice):"请核对用户名格式。";
            auto n=passwordSize.characters;
            if(formIssue=="credentials")a["passwordError"]=utf8(formNotice);
            else if(!passwordSize.allowed(registration())&&(n||formTouched)){
                if(registration()&&n<12)a["passwordError"]="还差 "+std::to_string(12-n)+" 个字符，至少需要 12 个。";
                else a["passwordError"]=n?"请核对密码长度或字符。":"请输入密码。";
            }
            if(showMail()&&(!zapaccountui::validMail(windowText(child(window,accountEmail),254))||formIssue=="email"))
                a["emailError"]=formIssue=="email"?utf8(formNotice):"请核对邮箱格式。";
        }
        vm["account"]=std::move(a);
        if(settingsPage==2){
            zapipc::Handle conflict(OpenEventW(SYNCHRONIZE,FALSE,zapset::shortcutConflict));
            vm["shortcutConflict"]=conflict&&WaitForSingleObject(conflict.h,0)==WAIT_OBJECT_0;
            zapipc::Handle assistant(OpenEventW(SYNCHRONIZE,FALSE,zapset::assistantConflict));
            vm["assistantConflict"]=assistant&&WaitForSingleObject(assistant.h,0)==WAIT_OBJECT_0;
            vm["assistantKey"]=zapset::assistantKey();
            vm["historyKey"]=historyKey;
        }
        if(settingsPage<0&&!clip){
            vm["library"]={{"profileEpoch",profileEpoch},{"rows",ready?records:Json::array()},
                {"tab",page().tab},{"query",utf8(page().query)},{"source",wordSource},{"loading",loading},
                {"message",utf8(message)},{"warning",warning},{"page",page().part},{"total",total},
                {"size",pageSize},{"ready",ready},{"learned",learned},{"highlight",highlight},
                {"undo",!undoToken.empty()},{"focused",!page().id.empty()}};
        }
        if(clipVisible()){
            vm["clip"]={{"profileEpoch",profileEpoch},{"history",recording},{"rows",ready?records:Json::array()},
                {"preview",ready?preview:Json(nullptr)},{"tab",page().tab},{"query",utf8(page().query)},
                {"message",utf8(message)},{"warning",warning},{"page",page().part},{"total",total},
                {"size",pageSize},{"new",newHistory},{"localCount",localCount},{"ready",ready},
                {"cloud",account.signedIn()&&account.enabled(3)}};
        }
        auto bytes=vm.dump(-1,' ',false,Json::error_handler_t::replace);
        if(!fluent::publish(window,area.right,area.bottom,bytes.c_str())){
            RemovePropW(window,L"ZapIME.FluentReady");
            ShowWindow(window,SW_HIDE);
            PostMessageW(window,WM_CLOSE,0,0);
        }
    }
    void toggleHistory(bool on){
        send(Task::historyToggle,[on]{return history::enable(on);});
    }
    void onFluent(int id,const wchar_t *value){
        if(!window)return;
        if(id<0){
            if(id==-activeNav)SetPropW(window,L"ZapIME.FluentReady",reinterpret_cast<HANDLE>(static_cast<uintptr_t>(activeNav)));
            return;
        }
        if(dialog||!IsWindowEnabled(window))return;
        if(id==547){
            if(value&&*value)SetPropW(window,L"ZapIME.RecordShortcut",reinterpret_cast<HANDLE>(1));
            else RemovePropW(window,L"ZapIME.RecordShortcut");
            return;
        }
        if(id==548&&settingsPage==2&&value){
            auto code=_wtoi(value);
            DWORD_PTR result=0;
            auto worker=FindWindowExW(HWND_MESSAGE,nullptr,zapset::assistantWorker,nullptr);
            zapipc::Handle process;
            if(!zapset::validChord(code))settingsNotice=L"组合键不可用，请重新录入。";
            else if(!worker||!instance::peer(worker,process,0)||
                !SendMessageTimeoutW(worker,zapset::assignAssistant,reinterpret_cast<WPARAM>(window),code,
                                     SMTO_ABORTIFHUNG|SMTO_BLOCK,1500,&result)||!result)
                settingsNotice=L"未确认快捷键已保存，请检查快捷键服务。";
            else settingsNotice=result==1?L"已保存":L"组合键被占用或无法保存，原快捷键已保留。";
            renderStatus(true);publishLater();return;
        }
        if(id==546&&activeNav==545){
            PostMessageW(window,WM_CLOSE,0,0);return;
        }
        if(id>=541&&id<=545){
            openSettingsPage(3,id);
            publishLater();return;
        }
        if(id==search||id==accountServerAddress||id==accountUsername||id==accountEmail||
            id==accountPassword||id==accountRecoveryCode||id==accountCopyCode){
            auto control=child(window,id);
            if(control&&IsWindowVisible(control)&&IsWindowEnabled(control)&&value)
                SetWindowTextW(control,value);
            publishLater();return;
        }
        if(id==510&&settingsPage==1&&value&&!busy){
            wchar_t *end=nullptr;
            const auto font=std::wcstol(value,&end,10);
            if(end&&!*end)applyFont(static_cast<int>(font));
            publishLater();return;
        }
        if(id>=520&&id<=522&&activeNav==wordNav&&(!busy||loading)){
            wordSource=id-520;switchPage(false,page().tab,true);return;
        }
        if(id>=523&&id<=525){
            if(settingsPage>=0||clip||!value||!ready||busy||database()!=libraryProfile)return;
            const auto key=utf8(value);
            for(size_t i=0;i<records.size();++i){
                auto row=records.at(i);
                if(row.at("id").get<std::string>()+":"+row.at("rev").dump()+":"+std::to_string(profileEpoch)!=key)continue;
                if(id==523&&!snippet)handleRow(rowBase+static_cast<int>(i)*3);
                if(id==524&&!row.value("learned",false)){
                    auto q=withRow("get",row);
                    send(Task::get,[q,profile=libraryProfile]{return request(q,profile);});
                }
                if(id==525)remove(row);
                break;
            }
            publishLater();return;
        }
        if(id<500){
            if(id==clipNav||id==previous||id==next||id==locate||(id>=tab0&&id<=tab2)){
                highlight.clear();newHistory=false;preview=nullptr;
                setMessage(L"");
            }
            if(id==primary&&(settingsPage>=0||busy))return;
            if(id>=accountPrimary&&id<=accountEnd){
                auto h=child(window,id);
                if(!h||!IsWindowVisible(h)||!IsWindowEnabled(h))return;
            }
            command(window,id,BN_CLICKED);publishLater();return;
        }
        if(!clipVisible()||busy)return;
        if(id==500){
            if(recording.value("enabled",false))toggleHistory(false);
            else confirmDialog(L"开启剪贴板自动记录？",
                L"登录 Windows 后自动启动，关闭设置或切换输入法仍记录新复制的纯文字。只保存在本机，7 天到期。\n\n会跳过带敏感标记的内容和疑似验证码，无法识别所有秘密。可随时关闭并清空。",
                [this]{toggleHistory(true);});
            return;
        }
        if(id==501){
            newHistory=false;highlight.clear();page().query.clear();setMessage(L"");
            switchPage(true,0,true);return;
        }
        if(!ready||database()!=libraryProfile){refresh();return;}
        if(id==502){
            if(!localCount)return;
            auto q=Json{{"op","history_clear"},{"version",version}};
            confirmDialog(L"清空 "+std::to_wstring(localCount)+L" 条本机临时记录？",
                L"包括 "+std::to_wstring(localPins)+L" 条置顶记录。收藏、云端副本和系统剪贴板会保留。此操作无法撤销。",
                [this,q]{mutate(Task::clear,q,L"已清空本机临时记录。");});
            return;
        }
        if(id==503){
            for(auto &row:records)if(row.at("id")==utf8(value)){
                highlight=row.value("id","");preview=nullptr;setMessage(L"");
                auto q=withRow("get",row);
                send(Task::preview,[profile=libraryProfile,q]{return request(q,profile);});
                break;
            }
            return;
        }
        if(!preview.is_object()||preview.value("id","")!=utf8(value))return;
        const auto row=preview;
        if(id==504){
            auto q=withRow("get",row);
            send(Task::copyText,[q,profile=libraryProfile,owner=window]{
                auto result=request(q,profile);
                if(!result.contains("row")||database()!=profile)return Json{{"error","stale"}};
                return history::copy(owner,wide(result.at("row").at("text").get<std::string>()));
            });
        }else if(id==505&&!favoritePage()){
            auto q=withRow("pin",row);q["pinned"]=!row.value("pinned",false);
            mutate(Task::mutation,q,row.value("pinned",false)?L"已取消置顶。":L"已置顶，到期时间不变。");
        }else if(id==506&&!favoritePage()){
            auto other=row.value("favorite","");
            if(!other.empty()){findId(other,true,2);return;}
            bool sync=account.signedIn()&&account.enabled(2);
            confirmDialog(L"另存一份长期收藏？",sync?
                L"收藏会同步到当前账户，授权管理员能够查看。原临时记录仍会到期。":
                L"副本长期保存在本机。日后开启收藏同步时会上传。原临时记录仍会到期。",
                [this,basis=account.snapshot,q=withRow("favorite",row)]{
                    if(!accountScopeUnchanged(basis)){setMessage(L"账户或同步范围已变化，请重试。",true);return;}
                    mutate(Task::mutation,q,L"已另存到收藏夹。");
                });
        }else if(id==507)remove(row);
        else if(id==508){
            auto q=withRow("get",row);
            send(Task::get,[q,profile=libraryProfile]{return request(q,profile);});
        }else if(id==509&&row.value("local",false)){
            if(!account.signedIn()||!account.enabled(3)){openAccount();return;}
            auto who=accountText(account.snapshot,"displayName");
            if(who.empty())who=accountText(account.snapshot,"account");
            confirmDialog(L"保存这一条到云剪贴板？",who+L"  ·  "+wide(account.server())+
                L"\n将另存这一条并同步。授权管理员可查看。其他自动记录仍留本机。",
                [this,basis=account.snapshot,q=withRow("cloud_copy",row)]{
                    if(!accountScopeUnchanged(basis)||!account.signedIn()||!account.enabled(3)){
                        setMessage(L"账户或同步范围已变化，请重新确认。",true);return;
                    }
                    mutate(Task::mutation,q,L"手动副本已保存。请在账户与同步查看同步结果。");
                });
        }
        publishLater();
    }
