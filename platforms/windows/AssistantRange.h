// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AssistantBridge.h"
#include <msctf.h>
#include <wrl/client.h>
#include <memory>

namespace zapassistant {
using Microsoft::WRL::ComPtr;

// Separate from the IME's normal focus sink. Switching focus to our popup
// must not stop observation of edits in the original document.
class Changes final : public ITfTextEditSink {
    LONG refs=1;
public:
    bool changed=false;
    STDMETHODIMP QueryInterface(REFIID id,void **out) override{
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=IID_IUnknown&&id!=IID_ITfTextEditSink)return E_NOINTERFACE;
        *out=static_cast<ITfTextEditSink*>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override{auto n=--refs;if(!n)delete this;return n;}
    STDMETHODIMP OnEndEdit(ITfContext*,TfEditCookie,ITfEditRecord *record) override{
        ComPtr<IEnumTfRanges> changes;ComPtr<ITfRange> item;ULONG count=0;
        BOOL moved=FALSE;
        if(!record||record->GetSelectionStatus(&moved)!=S_OK||moved||
           record->GetTextAndPropertyUpdates(TF_GTP_INCL_TEXT,nullptr,0,&changes)!=S_OK||!changes||
           changes->Next(1,&item,&count)!=S_FALSE||count)changed=true;
        return S_OK;
    }
};

struct Range {
    HWND field=nullptr;
    ULONG_PTR ticket=0;
    ComPtr<ITfContext> context;
    ComPtr<ITfRange> range;
    ComPtr<ITfSource> source;
    ComPtr<Changes> changes;
    // A cloned live range can move with the text store when the editor
    // loses focus. ACP providers expose fixed, text-free UTF-16 offsets.
    LONG anchor=-1,length=0;
    static bool extent(ITfRange *span,LONG &start,LONG &size){
        ComPtr<ITfRangeACP> acp;
        return span&&span->QueryInterface(IID_PPV_ARGS(&acp))==S_OK&&acp&&
            acp->GetExtent(&start,&size)==S_OK&&start>=0&&size>=0&&size<=LONG_MAX-start;
    }
    DWORD cookie=TF_INVALID_COOKIE;
    ~Range(){if(source&&cookie!=TF_INVALID_COOKIE)source->UnadviseSink(cookie);}
    bool bind(HWND h,ITfContext *ctx,TfEditCookie edit,ITfRange *span,ULONG_PTR id){
        BOOL empty=FALSE;
        if(span->IsEmpty(edit,&empty)!=S_OK||span->Clone(&range)!=S_OK||!range||
           ctx->QueryInterface(IID_PPV_ARGS(&source))!=S_OK||!source)return false;
        LONG start=0,size=0;
        if(extent(span,start,size)){
            if((size==0)!=(empty!=FALSE))return false;
            anchor=start;length=size;
        }
        changes.Attach(new Changes);
        if(source->AdviseSink(IID_ITfTextEditSink,static_cast<ITfTextEditSink*>(changes.Get()),&cookie)!=S_OK)return false;
        field=h;context=ctx;ticket=id|(empty?0:1);
        return true;
    }
    bool same(ITfContext *ctx,TfEditCookie edit,ITfRange *selection,uintptr_t *why=nullptr)const{
        auto refuse=[&](uintptr_t code){if(why)*why=code;return false;};
        if(ctx!=context.Get()||field!=GetFocus())return refuse(51);
        if(changes->changed)return refuse(52);
        LONG start=0,end=0;
        if(anchor>=0){
            if(!extent(selection,start,end))return refuse(53);
            if(start!=anchor||end!=length)return refuse(54);
        }else if(selection->CompareStart(edit,range.Get(),TF_ANCHOR_START,&start)!=S_OK||start||
                 selection->CompareEnd(edit,range.Get(),TF_ANCHOR_END,&end)!=S_OK||end)return refuse(55);
        return !changes->changed&&field==GetFocus();
    }
    void unwatch(){
        auto hold=std::move(source);
        if(hold&&cookie!=TF_INVALID_COOKIE)hold->UnadviseSink(cookie);
        cookie=TF_INVALID_COOKIE;
    }
};
inline bool receive(HWND sender,Shared &shared,const zapipc::Session &session,DWORD &pid){
    pid=0;
    wchar_t type[80]{};
    if(!sender||!GetWindowThreadProcessId(sender,&pid)||!pid||!GetClassNameW(sender,type,80)||
       wcscmp(type,windowClass))return false;
    zapipc::Handle owner(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_DUP_HANDLE,FALSE,pid));
    if(!session.assistantPeer(owner.h))return false;
    auto handle=GetPropW(sender,channelName);
    return handle&&DuplicateHandle(owner.h,handle,GetCurrentProcess(),&shared.memory.h,
        FILE_MAP_READ|FILE_MAP_WRITE,FALSE,0)&&shared.map();
}
}
