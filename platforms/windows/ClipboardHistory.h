// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Library.h"

namespace zaplib::history {

constexpr UINT changed=WM_APP+198;
bool availableDesktop() noexcept;

// Call from a manager worker. Only enable() changes the opt-in.
Json status();
Json enable(bool enabled);
Json save(DWORD sequence,const fs::path &profile);
Json copy(HWND owner,const std::wstring &text);
bool copyAnswer(HWND owner,const std::wstring &text);

#ifdef ZAPIME_HISTORY_PROBE
class Monitor {
    zapipc::Handle stop;
public:
    Monitor() noexcept;
    ~Monitor();
};

#else
int runBackground();
#endif

namespace detail {
// The Win32 listener advances this cursor from update messages only. Refreshing
// eligibility or handing off the listener starts from the existing clipboard.
class Sequence {
    DWORD seen=0;
public:
    void reset(DWORD baseline) noexcept{seen=baseline;}
    bool consume(DWORD next) noexcept{
        if(!next||next==seen)return false;
        seen=next;
        return true;
    }
};

inline bool sourceAllowed(bool explicitlyExcluded,bool historyDenied,
                          bool cloudDenied,bool ownCopy,bool automatic) noexcept{
    return !explicitlyExcluded&&!historyDenied&&!cloudDenied&&(!automatic||!ownCopy);
}
}
}
