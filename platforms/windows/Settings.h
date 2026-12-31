// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"
#include <limits>

namespace zapset {
using Json=zapipc::Json;
using zapipc::Handle;
namespace fs=std::filesystem;

struct Settings {
    uint64_t revision=0;
    bool english=false,chineseMarks=true,mixed=true,correction=true,vertical=false,learning=true;
    int fuzzy=0,theme=0,font=20,count=5,shift=0,marks=0x100+VK_OEM_PERIOD,clip=0x300+VK_OEM_1;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Settings,revision,english,chineseMarks,mixed,correction,
                                   vertical,learning,fuzzy,theme,font,count,shift,marks,clip)
};

// Only routing and the prediction permission travel through the shared flag. An atomic load keeps
// OnTestKeyDown independent of disk, message pumps and the engine thread.
constexpr LONG64 allowPrediction=1LL<<26;
inline LONG64 routing(const Settings &s){
    return s.marks|(s.clip<<11)|(s.shift<<22)|(int(s.english)<<24)|(int(s.chineseMarks)<<25)|
           (s.learning?allowPrediction:0);
}
inline int chord(WPARAM vk){
    if(vk>255||GetKeyState(VK_LWIN)<0||GetKeyState(VK_RWIN)<0||GetKeyState(VK_RMENU)<0)return 0;
    return static_cast<int>(vk)|(GetKeyState(VK_CONTROL)<0?0x100:0)|
           (GetKeyState(VK_SHIFT)<0?0x200:0)|(GetKeyState(VK_MENU)<0?0x400:0);
}
inline bool validChord(int code){
    if(code<=0||code>0x7ff)return false;
    auto vk=code&255,mods=code>>8;
    // Do not consume text, AltGr, editing, shell, or IME switching keys.
    if(mods!=1&&mods!=3&&mods!=6)return false;
    if(mods==1&&std::string("ACVXYZSOPFNWT").find(static_cast<char>(vk))!=std::string::npos)return false;
    if(mods==3&&(vk=='T'||vk=='N'||vk=='P'||vk=='S'))return false;
    return (vk>='A'&&vk<='Z')||(vk>='0'&&vk<='9')||
           (vk>=VK_OEM_1&&vk<=VK_OEM_3)||(vk>=VK_OEM_4&&vk<=VK_OEM_7);
}
inline UINT modifiers(int code){
    return (code&0x100?MOD_CONTROL:0)|(code&0x200?MOD_SHIFT:0)|(code&0x400?MOD_ALT:0)|MOD_NOREPEAT;
}
inline bool available(int code){
    constexpr int probe=0x3832;
    if(!validChord(code)||!RegisterHotKey(nullptr,probe,modifiers(code),code&255))return false;
    UnregisterHotKey(nullptr,probe);
    return true;
}
inline constexpr wchar_t shortcutConflict[]=L"Local\\ZapIME.Quick.Conflict.v1";
inline std::wstring keyName(int code){
    std::wstring text;
    if(code&0x100)text+=L"Ctrl + ";
    if(code&0x400)text+=L"Alt + ";
    if(code&0x200)text+=L"Shift + ";
    int key=code&0xff;
    if(key>=VK_OEM_1&&key<=VK_OEM_3)return text+L";=,-./\x60"[key-VK_OEM_1];
    if(key>=VK_OEM_4&&key<=VK_OEM_7)return text+L"[\\]'"[key-VK_OEM_4];
    return text+static_cast<wchar_t>(key);
}
inline bool valid(const Settings &s){
    return s.fuzzy>=0&&s.fuzzy<64&&s.theme>=0&&s.theme<=2&&s.font>=14&&s.font<=32&&
        s.count>=3&&s.count<=9&&s.shift>=0&&s.shift<=2&&s.marks!=s.clip&&
        validChord(s.marks)&&validChord(s.clip);
}

inline fs::path directory(){
    static const auto root=zaplib::root()/L"windows"/L"settings";
    fs::create_directories(root);
    return root;
}
// Keep the strict input.json schema readable by already loaded input hosts.
inline constexpr int defaultAssistant=0x300+'J';
inline constexpr auto assistantWorker=L"ZapIME.Assistant.Key";
inline constexpr auto assistantConflict=L"Local\\ZapIME.Assistant.KeyConflict";
inline constexpr UINT assignAssistant=WM_APP+287;
inline constexpr UINT recordedAssistant=WM_APP+288;
inline int assistantKey()noexcept{
    try{
        auto path=directory()/L"assistant.key";
        Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
            OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!file)return GetLastError()==ERROR_FILE_NOT_FOUND?defaultAssistant:0;
        BY_HANDLE_FILE_INFORMATION info{};
        int code=0;DWORD size=0;
        if(!GetFileInformationByHandle(file.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
           info.nFileSizeHigh||info.nFileSizeLow!=sizeof(code)||
           !ReadFile(file.h,&code,sizeof(code),&size,nullptr)||size!=sizeof(code)||!validChord(code))return 0;
        return code;
    }catch(...){return 0;}
}
inline bool writeAssistantKey(int code)noexcept try{
    if(!validChord(code))return false;
    auto path=directory()/L"assistant.key",tmp=directory()/L"assistant.pending";
    if(!DeleteFileW(tmp.c_str())&&GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    Handle file(CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    DWORD n=0;
    if(!file||!WriteFile(file.h,&code,sizeof(code),&n,nullptr)||n!=sizeof(code)||!FlushFileBuffers(file.h))return false;
    file.reset();
    return MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
}catch(...){return false;}
inline Json error(const char *name="storage"){return {{"error",name}};}
inline Json load()noexcept{
    try{
        auto path=directory()/L"input.json";
        Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
                                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!file)return GetLastError()==ERROR_FILE_NOT_FOUND?Json(Settings{}):error();
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(file.h,&info)||info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
           info.nFileSizeHigh||!info.nFileSizeLow||info.nFileSizeLow>4096)return error();
        std::string bytes(info.nFileSizeLow,'\0');DWORD read=0;
        if(!ReadFile(file.h,bytes.data(),info.nFileSizeLow,&read,nullptr)||read!=bytes.size())return error();
        auto value=Json::parse(bytes);
        if(!value.at("revision").is_number_unsigned())return error();
        for(auto field:{"fuzzy","theme","font","count","shift","marks","clip"}){
            auto &v=value.at(field);
            if(!v.is_number_unsigned()||v.get<uint64_t>()>2047)return error();
        }
        auto settings=value.get<Settings>();
        if(!valid(settings)||Json(settings)!=value||!settings.revision)return error();
        return value;
    }catch(...){return error();}
}

// Writers and final learning acknowledgments share one cross-process lock.
// Readers see only complete generations through a same-directory replacement.
class Writer {
    Handle file;
public:
    Writer(){
        auto path=directory()/L"write.lock";
        for(int i=0;i<40;++i){
            file.reset(CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file)return;
            if(GetLastError()!=ERROR_SHARING_VIOLATION)break;
            Sleep(5);
        }
        throw std::runtime_error("settings busy");
    }
};
inline Json save(const Settings &draft)noexcept{
    try{
        if(!valid(draft)||draft.revision==UINT64_MAX)return error("invalid");
        Writer guard;
        auto prior=load();
        if(prior.contains("error"))return prior;
        if(prior.at("revision")!=draft.revision)return error("stale");
        Settings next=draft;++next.revision;
        auto bytes=Json(next).dump();
        auto path=directory()/L"input.json";
        auto tmp=directory()/L"pending.json";
        // Only our reserved staging file can remain from an interrupted write.
        if(!DeleteFileW(tmp.c_str())&&GetLastError()!=ERROR_FILE_NOT_FOUND)return error();
        Handle output(CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        DWORD written=0;
        if(!output||!WriteFile(output.h,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)||
           written!=bytes.size()||!FlushFileBuffers(output.h))return error();
        output.reset();
        if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return error();
        auto actual=load();
        return actual==Json(next)?actual:error("uncertain");
    }catch(...){return error();}
}
inline bool learn(const Json &request,uint64_t expected){
    try{
        Writer guard;
        auto current=load();
        if(current.contains("error")||current.at("revision")!=expected||!current.at("learning").get<bool>())
            return false;
        auto op=request;
        auto profile=fs::u8path(op.value("_profile",""));
        if(profile.empty())return false;
        op.erase("_profile");
        return !zaplib::request(op,profile).contains("error");
    }catch(...){return false;}
}
}
