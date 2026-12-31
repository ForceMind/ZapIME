// SPDX-License-Identifier: GPL-3.0-only
// Synchronous TSF edit locks only. The caller has to restore the original
// focused field before either operation. No service or network calls here.
    std::shared_ptr<zapassistant::Range> assistant;
    zapassistant::Frame *exchangeFrame=nullptr;
    bool inAssistant=false;
    ULONG_PTR nextTicket=0;

    LRESULT assistantMessage(UINT msg,WPARAM w,LPARAM l){
        using namespace zapassistant;
        if(inAssistant)return 0;
        inAssistant=true;
        struct Reset{Service *s;~Reset(){s->inAssistant=false;s->exchangeFrame=nullptr;}} reset{this};
        const auto id=static_cast<ULONG_PTR>(l);
        if(msg==release){
            if(assistant&&assistant->ticket==id)assistant.reset();
            return 0;
        }
        auto editor=GetFocus();
        if(msg==capture){
            assistant.reset();
            if(!editor||editor!=reinterpret_cast<HWND>(w))return 0;
        }else if(!assistant||assistant->ticket!=id||assistant->field!=editor)return 0;
        if(secureMode||!safeWindow(editor)||recording())return msg==capture?denied:0;
        if(!session||!manager||composition||composing()||quick||!session->alive())return 0;
        ComPtr<ITfDocumentMgr> doc;ComPtr<ITfContext> ctx;
        if(manager->GetFocus(&doc)!=S_OK||!doc||doc->GetTop(&ctx)!=S_OK||!ctx)return 0;
        if(msg==capture){
            // Never return a pointer. The low bit records whether there is
            // a selection. Reserved 0/1 indicate unsupported/private fields.
            nextTicket=(nextTicket+2)&0x7ffffffe;
            if(!nextTicket)nextTicket=2;
            auto result=editNow(ctx.Get(),{{"op","assistantCapture"}},TF_ES_READ);
            if(result==E_ACCESSDENIED)return denied;
            if(result!=S_OK||!assistant)return 0;
            return static_cast<LRESULT>(assistant->ticket);
        }
        Shared parcel;
        auto sender=reinterpret_cast<HWND>(w);
        DWORD verified=0;
        if(!receive(sender,parcel,*session,verified))return 0;
        auto frame=parcel.frame;
        LONG op=InterlockedCompareExchange(&frame->state,idle,idle);
        if((op!=zapassistant::read&&op!=zapassistant::insert&&op!=webRead&&op!=webCheck&&op!=webInsert)||
           InterlockedCompareExchange(&frame->state,working,op)!=op)return 0;
        exchangeFrame=frame;
        const bool reading=op==zapassistant::read||op==webRead;
        auto result=editNow(ctx.Get(),{{"op","assistantTransfer"},{"ticket",id},{"action",op}},
                            reading||op==webCheck?TF_ES_READ:TF_ES_READWRITE);
        exchangeFrame=nullptr;
        InterlockedCompareExchange(&frame->state,result==S_OK?ok:changed,working);
        // Return foreground permission to the verified assistant only when
        // a read or a rejected operation is returning to that same window.
        if((reading||result!=S_OK)&&GetFocus()==editor&&
           GetForegroundWindow()==GetAncestor(editor,GA_ROOT)){
            DWORD owner=0;
            if(GetWindowThreadProcessId(sender,&owner)&&owner==verified)AllowSetForegroundWindow(owner);
        }
        if(result!=S_OK)assistant.reset();
        return 1;
    }
    HRESULT assistantEdit(TfEditCookie cookie,ITfContext *context,const Json &op){
        using namespace zapassistant;
        const bool probing=GetPropW(GetFocus(),L"ZapIME.ActivationProbe")!=nullptr;
        auto phase=[&](uintptr_t n){if(probing)traceStage(n);};
        phase(41);
        if(!inAssistant||composition||composing()||quick||!safeWindow(GetFocus()))return E_ABORT;
        TF_SELECTION selected{};ULONG n=0;
        if(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selected,&n)!=S_OK||n!=1)return E_ABORT;
        ComPtr<ITfRange> span;span.Attach(selected.range);
        if(!span||selected.style.fInterimChar)return E_ABORT;
        if(!canUseLibrary(cookie,context,span.Get(),true))
            return canUseLibrary(cookie,context,span.Get())?E_ABORT:E_ACCESSDENIED;
        if(op.at("op")=="assistantCapture"){
            auto lease=std::make_shared<Range>();
            if(!lease->bind(GetFocus(),context,cookie,span.Get(),nextTicket))return E_ABORT;
            assistant=std::move(lease);
            return S_OK;
        }
        auto lease=assistant;
        auto frame=exchangeFrame;
        phase(42);
        if(!lease||!frame||lease->ticket!=op.at("ticket"))return E_ABORT;
        uintptr_t reason=43;
        const auto action=op.at("action").get<LONG>();
        const bool web=action==webRead||action==webCheck||action==webInsert;
        auto matches=[&]{
            return web?lease->browserPosition(context,cookie,span.Get(),action==webInsert,reason):
                       lease->same(context,cookie,span.Get(),&reason);
        };
        if(!matches()||!safeWindow(lease->field)){
            phase(reason);return E_ABORT;
        }
        auto selectedSpan=web?lease->range.Get():span.Get();
        if(web&&!canUseLibrary(cookie,context,selectedSpan,true))return E_ABORT;
        if(action==webCheck){
            if(lease->appendChecked||!matches())return E_ABORT;
            lease->appendChecked=true;
            phase(62);return S_OK;
        }
        if(action==zapassistant::read||action==webRead){
            phase(56);
            if(!(lease->ticket&1))return E_ABORT;
            std::vector<WCHAR> selectedText(maxSelection+1);
            ULONG count=0;
            if(selectedSpan->GetText(cookie,0,selectedText.data(),maxSelection+1,&count)!=S_OK||!count)return E_ABORT;
            if(count>maxSelection){
                InterlockedExchange(&frame->state,tooLarge);return E_ABORT;
            }
            phase(57);
            if((lease->anchor>=0&&count!=static_cast<ULONG>(lease->length))||
               !matches()||!safeWindow(lease->field)||
               !canUseLibrary(cookie,context,selectedSpan,true)||wmemchr(selectedText.data(),0,count))return E_ABORT;
            memcpy(frame->text,selectedText.data(),count*sizeof(WCHAR));frame->size=count;
            SecureZeroMemory(selectedText.data(),count*sizeof(WCHAR));
            return S_OK;
        }
        phase(44);
        ULONG count=frame->size;
        if(!count||count>maxAnswer)return E_ABORT;
        std::wstring text(frame->text,count);
        if(text.find(L'\0')!=text.npos)return E_ABORT;
        // Collapse a clone, not the live selection. Consume before SetText,
        // even when the application cannot confirm its final caret.
        ComPtr<ITfRange> point;
        BOOL empty=FALSE;
        if(span->Clone(&point)!=S_OK||!point||point->Collapse(cookie,TF_ANCHOR_END)!=S_OK||
           point->IsEmpty(cookie,&empty)!=S_OK||!empty||!canUseLibrary(cookie,context,point.Get(),true)||
           !matches()||!safeWindow(lease->field)||assistant!=lease)return E_ABORT;
        phase(45);
        assistant.reset();lease->unwatch();
        if(!matches()||!safeWindow(lease->field))return E_ABORT;
        if(InterlockedCompareExchange(&frame->state,uncertain,working)!=working)return E_ABORT;
        phase(46);
        if(point->SetText(cookie,0,text.data(),static_cast<LONG>(count))!=S_OK)return E_FAIL;
        phase(47);
        std::vector<WCHAR> actual(count+1);ULONG written=0;
        if(point->GetText(cookie,0,actual.data(),count+1,&written)!=S_OK||written!=count||
           wmemcmp(actual.data(),text.data(),count)!=0||point->Collapse(cookie,TF_ANCHOR_END)!=S_OK)return E_FAIL;
        phase(48);
        TF_SELECTION caret{point.Get(),{TF_AE_NONE,FALSE}};
        if(context->SetSelection(cookie,1,&caret)!=S_OK||lease->field!=GetFocus())return E_FAIL;
        phase(49);
        InterlockedExchange(&frame->state,ok);
        return S_OK;
    }
