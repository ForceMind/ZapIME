// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Settings.h"
#include <array>
#include <vector>
#include <string_view>
#include <chrono>

// This store is per Windows user, never in the account/library or sync queue.
namespace zapjournal {
using Json=zapipc::Json;
using Tick=int64_t;
constexpr Tick minute=60000,hour=minute*60,day=hour*24;
constexpr LONG64 historyBit=1LL<<27,statsBit=1LL<<28;
constexpr uint32_t maxRevision=(1u<<23)-1;
constexpr int defaultKey=0x300+'H';
inline unsigned revision(LONG64 route){return static_cast<unsigned>(route>>40);}
inline int shortcut(LONG64 route){return static_cast<int>((route>>29)&0x7ff);}
inline Tick now(){
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
inline constexpr wchar_t conflictName[]=L"Local\\ZapIME.Recover.Conflict.v1";
struct Policy {
    unsigned rev=1;
    bool history=false,stats=false;
    int hours=24,key=defaultKey;
    std::vector<std::string> excluded;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Policy,rev,history,stats,hours,key,excluded)
    bool allows(const std::string &app)const;
    LONG64 flags(const std::string &app)const;
};
enum Method { other=-1,full,initials,mixed };
struct Commit {
    unsigned rev=0;
    Tick when=0,elapsed=0;
    std::string app,scope,text;
    int chars=0,method=other;
    bool first=false,history=false,stats=false;
};
std::string application(DWORD pid) noexcept;
Policy readPolicy();
LONG64 routing(const std::string &app) noexcept;
Method spelling(std::string_view typed,std::string_view reading);
bool append(const Commit &event) noexcept;
void markFailure() noexcept;
Json request(const Json &op,Tick at=now()) noexcept;
void expire() noexcept;
}
