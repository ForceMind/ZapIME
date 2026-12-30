// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../ClipboardHistory.h"

inline void testHistory() {
    using zaplib::history::detail::Sequence;
    using zaplib::history::detail::sourceAllowed;

    Sequence clipboard;
    clipboard.reset(14);
    if(clipboard.consume(14)||clipboard.consume(0)||!clipboard.consume(15)||clipboard.consume(15))
        throw std::runtime_error("automatic history starts with the next clipboard update");
    clipboard.reset(22);
    if(clipboard.consume(22)||!clipboard.consume(23)||clipboard.consume(23))
        throw std::runtime_error("automatic history does not backfill after pause or ownership handoff");
    clipboard.reset(MAXDWORD);
    if(clipboard.consume(MAXDWORD)||clipboard.consume(0)||!clipboard.consume(1))
        throw std::runtime_error("automatic history accepts a wrapped clipboard sequence");

    for(bool automatic:{false,true}) {
        if(!sourceAllowed(false,false,false,false,automatic)||
           sourceAllowed(true,false,false,false,automatic)||
           sourceAllowed(false,true,false,false,automatic)||
           sourceAllowed(false,false,true,false,automatic))
            throw std::runtime_error("clipboard exclusion markers are respected");
    }
    if(sourceAllowed(false,false,false,true,true)||!sourceAllowed(false,false,false,true,false))
        throw std::runtime_error("automatic history excludes copies from the manager");
}
