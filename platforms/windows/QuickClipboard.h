// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ClipboardHistory.h"
#include "InputReceipt.h"
#include <set>
#include <ctime>
#include <wtsapi32.h>

#include "CandidateBar.h"
#include "Library.h"
#include "../common/zapime.h"
#include <windowsx.h>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <iterator>
#include <thread>
#include <utility>

namespace zapui {

class QuickClipboard {
    using Json = zapipc::Json;

    enum class State { closed, list, message };
    enum class Job { list, preview, paste, search, change, groups, resolve, verify };
    enum Hit { none = -1, searchBox, clearSearch, mode, manage, dismiss, paste, retry, firstTab, firstRow = 10, pinQuick=21, starQuick, saveStar, cancelStar, firstCandidate = 30 };

    struct Work {
        Job type;
        uint64_t session;
        uint64_t request;
        Json input;
        Json config;
    };
    struct Result {
        Job type;
        uint64_t session;
        uint64_t request;
        Json value;
    };
    struct Key {
        UINT vk;
        std::string ascii;
    };
    struct Entry {
        std::string id;
        uint64_t revision;
        uint64_t expires;
        std::wstring text;
        bool pinned;
        bool favorite;
    };

    class Worker {
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Work> queue;
        std::deque<Result> results;
        std::thread thread;
        bool stopping = false;
        uint64_t generation = 0;

        static Json engineRequest(uint64_t handle, const Json &op) {
            const auto request = op.dump();
            const auto reply = zapime_request(handle, reinterpret_cast<const uint8_t *>(request.data()), request.size());
            struct Release { ZapBuffer buffer; ~Release() { zapime_buffer_free(buffer); } } release{reply};
            if(!reply.data || !reply.len) return {{"error", "search_engine"}};
            return Json::parse(reply.data, reply.data + reply.len);
        }

        void run() {
            uint64_t engine = 0, engineSession = 0;
            for(;;) {
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait(lock, [&] { return stopping || !queue.empty() || (engine && engineSession != generation); });
                if(stopping) break;
                if(engine && engineSession != generation) {
                    lock.unlock();
                    zapime_close(engine);
                    engine = 0;
                    continue;
                }
                auto job = std::move(queue.front());
                queue.pop_front();
                lock.unlock();

                Json value;
                try {
                    if(job.type==Job::groups||job.type==Job::resolve||job.type==Job::verify){
                        value=zapjournal::request(job.input);
                    }else if(job.type == Job::search) {
                        if(!engine) {
                            engineSession = job.session;
                            job.config["private"] = true;
                            auto bytes = job.config.dump();
                            engine = zapime_open(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
                        }
                        value = engine ? engineRequest(engine, job.input) : Json{{"error", "search_engine"}};
                    } else {
                        const auto expected=job.config.is_string()?zaplib::fs::u8path(job.config.get<std::string>()):zaplib::fs::path{};
                        value=zaplib::request(std::move(job.input),expected,true);
                    }
                } catch(...) {
                    value = {{"error", "storage"}};
                }

                lock.lock();
                if(job.session == generation) {
                    if(job.type == Job::list) {
                        auto previous = std::find_if(results.begin(),results.end(),
                            [](const Result &result) { return result.type == Job::list; });
                        if(previous != results.end()) results.erase(previous);
                    }
                    results.push_back({job.type, job.session, job.request, std::move(value)});
                }
            }
            if(engine) zapime_close(engine);
        }

    public:
        ~Worker() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                stopping = true;
                queue.clear();
            }
            ready.notify_one();
            if(thread.joinable()) thread.join();
        }

        void reset(uint64_t next) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                generation = next;
                queue.clear();
                results.clear();
            }
            ready.notify_one();
        }

        bool post(Work item) {
            std::lock_guard<std::mutex> lock(mutex);
            if(item.session != generation || queue.size() >= 8) return false;
            if(!thread.joinable()) thread = std::thread([this] { run(); });
            if(item.type == Job::list || item.type == Job::preview) {
                for(auto &pending : queue) {
                    if(pending.type == item.type) {
                        pending = std::move(item);
                        ready.notify_one();
                        return true;
                    }
                }
            }
            queue.push_back(std::move(item));
            ready.notify_one();
            return true;
        }

        std::deque<Result> take() {
            std::lock_guard<std::mutex> lock(mutex);
            std::deque<Result> out;
            out.swap(results);
            return out;
        }
    };

    static constexpr int pageSize = 24;
    static constexpr int visibleRows = 6;
    static constexpr int visibleChoices = 3;
    static constexpr UINT timer = 1;
    static constexpr wchar_t className[] = L"ZapIME.QuickClipboard";

    HWND window = nullptr;
    HWND editor = nullptr;
    RECT board{};
    RECT editorRect{};
    State state = State::closed;
    uint64_t session = 0, latestList = 0;
    uint64_t messageUntil = 0;
    int theme = 0;
    bool night = false, chinese = true, searchBroken = false;
    UINT dpi = 96;
    int width = 0, height = 0, margin = 0;
    unsigned tab = 0;
    std::wstring query, reading, status;
    size_t readingCaret = 0;
    std::vector<std::wstring> candidates;
    uint64_t candidateGeneration = 0;
    size_t choice = 0;
    std::vector<Entry> entries;
    int selected = -1, first = 0, offset = 0, total = 0, pressed = none, hovered = none;
    bool searchBusy = false, listBusy = false, pasteBusy = false, listError = false;
    bool selectOnLoad = false, standalone = false, shiftAlone = false, watchingLock = false;
    bool confirmAfterPreview = false, askStar = false;
    std::string changeLabel, keepId;
    std::wstring preview;
    bool previewBusy = false, previewFailed = false;
    uint64_t selection = 0, firstClick = 0;
    int scroll = 0, maxScroll = 0;
    void loadPreview() {
        confirmAfterPreview = askStar = false;
        ++selection;
        preview.clear();
        scroll = maxScroll = 0;
        previewBusy = previewFailed = false;
        if(selected < 0) return;
        const auto &entry = entries.at(selected);
        previewBusy = worker.post({Job::preview,session,selection,
           {{"op","get"},{"id",entry.id},{"rev",entry.revision}},profile});
        previewFailed = !previewBusy;
    }
    void onPreview(const Result &result) {
        if(result.request != selection || selected < 0) return;
        previewBusy = false;
        if(result.value.value("error","")=="account_changed"){finish({{"kind","close"}});return;}
        const auto &entry = entries.at(selected);
        auto row = result.value.find("row");
        if(row == result.value.end() || row->value("id","") != entry.id ||
           row->value<uint64_t>("rev",0) != entry.revision || !active(entry)) {
            status = L"记录已变化，请重新选择";
            requestList(0,false,true);
            return;
        }
        preview = zaplib::wide(row->at("text").get<std::string>());
        if(std::exchange(confirmAfterPreview,false))confirm();
    }
    std::string fallbackAscii, pendingSuffix, pendingId;
    uint64_t pendingRevision = 0;
    std::deque<Key> keys;
    Json config;
    std::string profile;
    Font title, normal, detailFont;
    Worker worker;
    std::function<void(Json)> notify;
    std::function<bool()> originValid;

    int s(int value) const { return px(value, dpi); }
    static uint64_t nowMs() {
        FILETIME time;
        GetSystemTimeAsFileTime(&time);
        ULARGE_INTEGER value{};
        value.LowPart = time.dwLowDateTime;
        value.HighPart = time.dwHighDateTime;
        constexpr uint64_t offset = 116444736000000000ULL;
        return value.QuadPart > offset ? (value.QuadPart - offset) / 10000 : 0;
    }
    static bool active(const Entry &entry) { return !entry.expires || entry.expires > nowMs(); }
    static void eraseCharacter(std::wstring &text) {
        if(text.empty()) return;
        const bool surrogate = IS_LOW_SURROGATE(text.back());
        text.pop_back();
        if(surrogate && !text.empty() && IS_HIGH_SURROGATE(text.back())) text.pop_back();
    }

    bool focused() const {
        GUITHREADINFO info{sizeof(info)};
        if(standalone && window && IsWindowVisible(window) && state == State::list)
            return IsWindow(editor) && GetForegroundWindow() == window && GetFocus() == window;
        return editor && IsWindow(editor) && GetGUIThreadInfo(0, &info) && info.hwndFocus == editor
            && GetForegroundWindow() == GetAncestor(editor, GA_ROOT);
    }
    bool sameTarget() const {
        RECT actual{};
        return focused() && GetWindowRect(editor, &actual) && EqualRect(&actual, &editorRect);
    }
    void finish(Json result) {
        close();
        notify(std::move(result));
    }
    void forgetResults() {
        entries.clear();
        total = 0;
        selected = -1;
        loadPreview();
        first = 0;
    }
    void requestList(int start = 0, bool autoSelect = true, bool preserveStatus = false) {
        if(!preserveStatus) status.clear();
        pressed = none;
        offset = start;
        forgetResults();
        listBusy = true;
        listError = false;
        selectOnLoad = autoSelect;
        const auto request = ++latestList;
        const char *kind = tab == 2 ? "favorite" : "clip";
        const char *filter = tab == 1 ? "pinned" : "all";
        if(!worker.post({Job::list, session, request, {{"op","list"}, {"kind",kind},
                         {"filter",filter}, {"query",zaplib::utf8(query)}, {"offset",start}, {"limit",pageSize}}, profile})) {
            listBusy = false;
            listError = true;
        }
    }
    void engine(Json op, std::string suffix = {}) {
        fallbackAscii = op.value("text", std::string{});
        pendingSuffix = std::move(suffix);
        if(!worker.post({Job::search, session, 0, std::move(op), config})) {
            status = L"搜索暂时繁忙，请重试";
            fallbackAscii.clear();
            pendingSuffix.clear();
            return;
        }
        searchBusy = true;
    }
    void append(const std::wstring &text) {
        if(query.size() + text.size() > 256) {
            status = L"搜索文字过长";
            return;
        }
        query += text;
        requestList();
    }
    void changeTab(unsigned index) {
        if(index == tab || !reading.empty()) return;
        tab = index;
        requestList();
    }
    void clearQuery() {
        query.clear();
        if(!reading.empty()) engine({{"op","reset"}});
        requestList();
    }

    void confirm() {
        if(searchBusy || listBusy || pasteBusy || askStar || !reading.empty() || selected < 0) return;
        if(!sameTarget()) {
            finish({{"kind","close"}});
            return;
        }
        if(previewBusy){confirmAfterPreview=true;return;}
        if(previewFailed||preview.empty())return;
        const auto &entry = entries[static_cast<size_t>(selected)];
        if(!active(entry)) {
            status = L"记录已过期，请重新选择";
            requestList(0, false, true);
            return;
        }
        pasteBusy = worker.post({Job::paste, session, 0, {{"op","get"}, {"id",entry.id}, {"rev",entry.revision}}, profile});
        if(pasteBusy) {
            pendingId = entry.id;
            pendingRevision = entry.revision;
        } else status = L"读取暂时繁忙，请重试";
    }
    void changeEntry(bool star) {
        if(tab==2 || selected<0 || !reading.empty() || preview.empty() || !sameTarget())return;
        const auto &entry=entries.at(selected);
        if(star && entry.favorite){changeTab(2);return;}
        if(star && !askStar){askStar=true;return;}
        askStar=false;
        if(!active(entry)){requestList(0,false);return;}
        Json op={{"op",star?"favorite":"pin"},{"id",entry.id},{"rev",entry.revision}};
        if(!star)op["pinned"]=!entry.pinned;
        pasteBusy=worker.post({Job::change,session,selection,std::move(op),profile});
        if(pasteBusy){
            changeLabel=star?"favorite":(entry.pinned?"unpin":"pin");
            keepId=entry.id;
        }else status=L"暂时繁忙，请重试";
    }
    void onChange(const Result &result){
        pasteBusy=false;
        if(result.value.value("error","")=="account_changed"){finish({{"kind","close"}});return;}
        const auto action=std::exchange(changeLabel,{});
        if(result.value.contains("error")){
            keepId.clear();status=L"记录不可用，请重新选择";
        }else status=action=="favorite"?L"已另存到收藏":action=="pin"?L"已置顶，到期时间不变":L"已取消置顶";
        requestList(offset,false,true);
    }
    void selectChoice(size_t index) {
        if(index >= candidates.size()) return;
        engine({{"op","select"}, {"index",index}, {"generation",candidateGeneration}});
    }
    void moveSelection(int amount) {
        if(listBusy || entries.empty()) return;
        auto next = selected < 0 ? (amount > 0 ? 0 : static_cast<int>(entries.size()) - 1) : selected + amount;
        if(next >= static_cast<int>(entries.size()) && offset + static_cast<int>(entries.size()) < total) {
            requestList(offset + pageSize);
            return;
        }
        if(next < 0 && offset > 0) {
            requestList(std::max(0, offset - pageSize), false);
            first = pageSize - visibleRows;
            return;
        }
        selected = std::clamp(next, 0, static_cast<int>(entries.size()) - 1);
        loadPreview();
        if(selected < first) first = selected;
        if(selected >= first + visibleRows) first = selected - visibleRows + 1;
    }
    void input(const Key &key) {
        if(askStar){
            if(key.vk==VK_ESCAPE)askStar=false;
            else if(key.vk==VK_RETURN)changeEntry(true);
            return;
        }
        if(key.vk == VK_ESCAPE) {
            if(reading.empty()) finish({{"kind","close"}});
            else engine({{"op","reset"}});
            return;
        }
        if(pasteBusy || confirmAfterPreview) return;

        if(!reading.empty()) {
            if(key.vk == VK_RETURN) {
                engine({{"op","command"}, {"name","CommitRaw"}});
            } else if(key.vk == VK_SPACE && !candidates.empty()) {
                selectChoice(choice);
            } else if(key.vk == VK_UP || key.vk == VK_DOWN || key.vk == VK_PRIOR || key.vk == VK_NEXT) {
                if(!candidates.empty()) {
                    if(key.vk == VK_UP || key.vk == VK_PRIOR) choice = choice ? choice - 1 : 0;
                    else choice = std::min(choice + 1, candidates.size() - 1);
                }
            } else if(key.vk == VK_BACK || key.vk == VK_DELETE || key.vk == VK_LEFT ||
                      key.vk == VK_RIGHT || key.vk == VK_HOME || key.vk == VK_END) {
                const char *name = key.vk == VK_BACK ? "Backspace" :
                    key.vk == VK_DELETE ? "DeleteForward" : key.vk == VK_LEFT ? "MoveLeft" :
                    key.vk == VK_RIGHT ? "MoveRight" : key.vk == VK_HOME ? "MoveHome" : "MoveEnd";
                engine({{"op","command"}, {"name",name}});
            } else if(key.ascii.size() == 1 && key.ascii[0] >= '1' && key.ascii[0] <= '3') {
                const size_t base = choice / visibleChoices * visibleChoices;
                selectChoice(base + static_cast<size_t>(key.ascii[0] - '1'));
            } else if(key.ascii.size() == 1 && ((key.ascii[0] >= 'a' && key.ascii[0] <= 'z') || key.ascii == "'")) {
                if(reading.size() < 48) engine({{"op","key"}, {"text",key.ascii}});
            } else if(key.vk != VK_SHIFT && key.ascii.size() == 1 && key.ascii[0] >= ' ' && key.ascii[0] <= '~') {
                engine({{"op","command"}, {"name","CommitRaw"}}, key.ascii);
            }
            return;
        }
        switch(key.vk) {
        case VK_SHIFT: if(!searchBroken) chinese = !chinese; return;
        case VK_RETURN: confirm(); return;
        case VK_UP: moveSelection(-1); return;
        case VK_DOWN: moveSelection(1); return;
        case VK_PRIOR: moveSelection(-visibleRows); return;
        case VK_NEXT: moveSelection(visibleRows); return;
        case VK_TAB: changeTab((tab + 1) % 3); return;
        case VK_BACK:
            if(!query.empty()) {
                eraseCharacter(query);
                requestList();
            }
            return;
        default: break;
        }
        if(key.ascii.size() != 1 || key.ascii[0] < ' ' || key.ascii[0] > '~') return;
        if(chinese && !searchBroken && key.ascii[0] >= 'a' && key.ascii[0] <= 'z') {
            engine({{"op","key"}, {"text",key.ascii}});
        } else {
            append(zaplib::wide(key.ascii));
        }
    }
    void drainKeys() {
        while(state == State::list && !searchBusy && !keys.empty()) {
            auto next = std::move(keys.front());
            keys.pop_front();
            input(next);
        }
    }
    void onList(const Result &result) {
        if(result.request != latestList) return;
        pressed = none;
        listBusy = false;
        listError = result.value.contains("error");
        if(listError){if(result.value.value("error","")=="account_changed")finish({{"kind","close"}});return;}
        profile=result.value.value("_profile","");
        if(profile.empty()){finish({{"kind","close"}});return;}
        const auto &rows = result.value.at("rows");
        total = result.value.at("total").get<int>();
        for(const auto &row : rows) {
            Entry entry{
                row.at("id").get<std::string>(), row.at("rev").get<uint64_t>(), row.at("expires").get<uint64_t>(),
                zaplib::wide(row.at("text").get<std::string>()), row.at("pinned").get<bool>(),
                row.at("kind") == "favorite" || !row.at("favorite").get<std::string>().empty()
            };
            if(active(entry)) entries.push_back(std::move(entry));
            if(entries.size() >= pageSize) break;
        }
        if(entries.empty() && offset != 0) {
            requestList(0, false);
            return;
        }
        if(!keepId.empty()){
            for(size_t i=0;i<entries.size();++i)if(entries[i].id==keepId)selected=static_cast<int>(i);
            first=std::max(0,selected-visibleRows+1);
            keepId.clear();
        }else if(!entries.empty() && (selectOnLoad || first > 0)) {
            selected = std::min(first + (first ? visibleRows - 1 : 0), static_cast<int>(entries.size()) - 1);
        }
        loadPreview();
        first = std::clamp(first, 0, std::max(0, static_cast<int>(entries.size()) - visibleRows));
    }
    void onSearch(const Json &value) {
        searchBusy = false;
        if(value.contains("error")) {
            std::wstring rescued = reading;
            auto trailing = std::exchange(fallbackAscii, {}) + std::exchange(pendingSuffix, {});
            reading.clear();
            readingCaret = 0;
            candidates.clear();
            if(!trailing.empty()) rescued += zaplib::wide(trailing);
            if(!rescued.empty()) append(rescued);
            searchBroken = true;
            chinese = false;
            status = L"中文搜索暂不可用，已切换英文";
            return;
        }
        const auto *committed = value.at("commit").get_ptr<const std::string *>();
        if(committed && !committed->empty()) {
            auto text = zaplib::wide(*committed);
            if(!pendingSuffix.empty()) text += zaplib::wide(pendingSuffix);
            append(text);
        }
        fallbackAscii.clear();
        pendingSuffix.clear();
        reading = zaplib::wide(value.at("preedit").get<std::string>());
        readingCaret = value.at("code") == value.at("preedit")
            ? std::min(value.value<size_t>("caret",reading.size()),reading.size()) : reading.size();
        candidates.clear();
        auto &rows = value.at("candidates");
        for(const auto &item : rows) {
            candidates.push_back(zaplib::wide(item.get<std::string>()));
            if(candidates.size() == 40) break;
        }
        choice = 0;
        candidateGeneration = value.at("generation").get<uint64_t>();
    }
    void onPaste(const Json &value) {
        pasteBusy = false;
        if(value.value("error","")=="account_changed"){finish({{"kind","close"}});return;}
        auto row = value.find("row");
        if(row == value.end() || row->value("id",std::string{}) != pendingId ||
           row->value<uint64_t>("rev",0) != pendingRevision) {
            status = L"记录不可用，请重新选择";
            requestList(0, false, true);
            return;
        }
        const auto expires = row->at("expires").get<uint64_t>();
        if(expires && expires <= nowMs()) {
            status = L"记录已过期，请重新选择";
            requestList(0, false, true);
            return;
        }
        if(!sameTarget()) {
            finish({{"kind","close"}});
            return;
        }
        if(!zaplib::history::availableDesktop()||zaplib::wide(row->at("text").get<std::string>())!=preview){
            finish({{"kind","close"}});return;
        }
        // Recheck before asking Windows to reactivate a native edit. Restoring
        // focus can itself change a selection, so the host checks again afterwards.
        if(standalone&&(!originValid||!originValid())){finish({{"kind","changed"}});return;}
        finish({{"kind","paste"}, {"id",row->at("id")}, {"rev",row->at("rev")},
                {"text",row->at("text")}, {"expires",expires}});
    }

#include "QuickRecovery.inc"
    void tick() {
        if(!sameTarget()) {
            if(state == State::list) finish({{"kind","close"}});
            else close();
            return;
        }
        if(state == State::message) {
            if(GetTickCount64() >= messageUntil) close();
            return;
        }
        if(state != State::list) return;
        bool updated = false;
        for(const auto &result : worker.take()) {
            if(result.session != session || state != State::list) continue;
            updated = true;
            switch(result.type) {
            case Job::list: onList(result); break;
            case Job::preview: onPreview(result); break;
            case Job::change: onChange(result); break;
            case Job::search: onSearch(result.value); break;
            case Job::paste: onPaste(result.value); break;
            case Job::groups: onGroups(result);break;
            case Job::resolve: resolved(result);break;
            case Job::verify:
                if(result.request==latestList&&(result.value.contains("error")||result.value.value("paused",true)||
                   result.value.at("policy").at("rev")!=restore.rev))finish({{"kind","close"}});
                break;
            }
        }
        if(state != State::list) return;
        if(!listBusy && !pasteBusy && std::any_of(entries.begin(), entries.end(), [](const Entry &item) { return !active(item); })) {
            status = L"记录已过期，请重新选择";
            requestList(0, false, true);
            updated = true;
        }
        checkRecovery();
        drainKeys();
        if(updated && state == State::list) draw();
    }

    RECT rect(int x, int y, int w, int h) const { return {s(x),s(y),s(x+w),s(y+h)}; }
    RECT local() const { return {0,0,width,height}; }
    int dipWidth() const { return MulDiv(width,96,static_cast<int>(dpi)); }
    int split() const { return dipWidth()*46/100; }
    RECT control(int id) const {
        const int w = dipWidth();
        switch(id) {
        case searchBox: return rect(55,10,w-190,39);
        case clearSearch: return rect(w-206,12,28,35);
        case mode: return rect(w-175,14,32,30);
        case manage: return rect(w-119,10,62,33);
        case dismiss: return rect(w-51,10,35,33);
        case paste: return rect(w-132,394,116,36);
        case pinQuick: return rect(w-94,64,34,32);
        case starQuick: return rect(w-54,64,34,32);
        case saveStar: return rect(w-126,265,104,35);
        case cancelStar: return rect(w-211,265,75,35);
        case retry: return rect(15,184,w-30,38);
        default: break;
        }
        const int cellWidth = (split()-24)/3;
        if(id >= firstTab && id < firstTab + 3) return rect(12+(id-firstTab)*cellWidth,62,cellWidth-3,32);
        if(id >= firstRow && id < firstRow + visibleRows) return rect(12,104+(id-firstRow)*45,split()-24,42);
        if(id >= firstCandidate && id < firstCandidate + visibleChoices) {
            const int cell = (w-38) / visibleChoices;
            return rect(16+(id-firstCandidate)*cell,141,cell-4,38);
        }
        return {};
    }
    static void fill(HDC dc, const RECT &bounds, COLORREF color) {
        HBRUSH brush = CreateSolidBrush(color);
        if(brush) {
            FillRect(dc, &bounds, brush);
            DeleteObject(brush);
        }
    }
    void rounding(HDC dc, const RECT &bounds, COLORREF bg, COLORREF border, int radius = 7) const {
        auto brush = CreateSolidBrush(bg);
        auto pen = CreatePen(PS_SOLID,1,border);
        if(brush && pen) {
            auto oldBrush = SelectObject(dc,brush);
            auto oldPen = SelectObject(dc,pen);
            RoundRect(dc,bounds.left,bounds.top,bounds.right,bounds.bottom,s(radius)*2,s(radius)*2);
            SelectObject(dc,oldPen);
            SelectObject(dc,oldBrush);
        }
        if(brush) DeleteObject(brush);
        if(pen) DeleteObject(pen);
    }
    static void label(HDC dc, RECT bounds, const std::wstring &text, HFONT font,
                      COLORREF color, UINT align = DT_LEFT) {
        auto old = SelectObject(dc,font);
        SetTextColor(dc,color);
        DrawTextW(dc,text.c_str(),static_cast<int>(text.size()),&bounds,
                  DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
        SelectObject(dc,old);
    }
    void segment(HDC dc, int x1, int y1, int x2, int y2, COLORREF color, int weight = 1) const {
        auto pen = CreatePen(PS_SOLID,s(weight),color);
        if(!pen) return;
        auto old = SelectObject(dc,pen);
        MoveToEx(dc,s(x1),s(y1),nullptr);
        LineTo(dc,s(x2),s(y2));
        SelectObject(dc,old);
        DeleteObject(pen);
    }
    void searchIcon(HDC dc, COLORREF color) const {
        auto pen = CreatePen(PS_SOLID,s(2),color);
        if(!pen) return;
        auto old = SelectObject(dc,pen);
        auto brush = SelectObject(dc,GetStockObject(NULL_BRUSH));
        Ellipse(dc,s(27),s(63),s(42),s(78));
        SelectObject(dc,brush);
        SelectObject(dc,old);
        DeleteObject(pen);
        segment(dc,40,76,46,82,color,2);
    }
    void bolt(HDC dc, COLORREF color) const {
        POINT points[]{{s(27),s(15)},{s(40),s(15)},{s(32),s(25)},{s(39),s(25)},
                       {s(22),s(40)},{s(27),s(28)},{s(19),s(28)}};
        auto brush = CreateSolidBrush(color);
        if(!brush) return;
        auto old = SelectObject(dc,brush);
        auto pen = SelectObject(dc,GetStockObject(NULL_PEN));
        Polygon(dc,points,static_cast<int>(std::size(points)));
        SelectObject(dc,pen);
        SelectObject(dc,old);
        DeleteObject(brush);
    }
    void pin(HDC dc, int x, int y, COLORREF color) const {
        POINT points[]{{s(x-5),s(y-8)},{s(x+5),s(y-8)},{s(x+3),s(y-5)},{s(x+3),s(y)},
                       {s(x+7),s(y+3)},{s(x-7),s(y+3)},{s(x-3),s(y)},{s(x-3),s(y-5)}};
        auto brush = CreateSolidBrush(color);
        if(!brush) return;
        auto old = SelectObject(dc,brush);
        auto pen = SelectObject(dc,GetStockObject(NULL_PEN));
        Polygon(dc,points,static_cast<int>(std::size(points)));
        SelectObject(dc,pen);
        SelectObject(dc,old);
        DeleteObject(brush);
        segment(dc,x,y+3,x,y+9,color,2);
    }
    std::wstring expiryLabel(uint64_t expires) const {
        if(!expires) return L"长期收藏";
        const auto now = nowMs();
        if(expires <= now) return L"已过期";
        constexpr uint64_t day = 86400000;
        const auto remaining = expires - now;
        return remaining < day ? L"今天到期" : std::to_wstring((remaining + day - 1) / day) + L" 天后过期";
    }
    static std::wstring oneLine(std::wstring text) {
        for(auto &ch : text) {
            if(ch < L' ') ch = L' ';
        }
        return text;
    }
    void present(HDC dc) {
        const auto palette = colors(night);
        SetBkMode(dc, TRANSPARENT);
        fill(dc, local(), palette.bg);
        if(recovering()){presentRecovery(dc);return;}
        if(state == State::message) {
            bolt(dc,palette.accent);
            label(dc,rect(48,0,dipWidth()-65,53),status,normal.value,palette.fg);
            return;
        }
        const int w = dipWidth();
        bolt(dc,palette.accent);

        if(hovered == manage) rounding(dc,control(manage),palette.hover,palette.hover);
        label(dc,control(manage),L"管理",normal.value,palette.accent,DT_CENTER);
        if(hovered == dismiss) rounding(dc,control(dismiss),palette.hover,palette.hover);
        segment(dc,w-40,21,w-29,32,palette.number,2);
        segment(dc,w-29,21,w-40,32,palette.number,2);

        rounding(dc,control(searchBox),night ? RGB(32,34,39) : RGB(246,249,255),palette.accent);
        const int before = SaveDC(dc);
        SetViewportOrgEx(dc,s(40),-s(43),nullptr);
        searchIcon(dc,palette.number);
        RestoreDC(dc,before);
        const bool placeholder = query.empty() && reading.empty();
        auto searchText = placeholder ? L"搜索已保存的文本" : query + reading;
        RECT search = rect(96,10,w-305,39);
        if(!placeholder) {
            auto old = SelectObject(dc,normal.value);
            const auto caret = query.size() + readingCaret;
            size_t removed = 0;
            SIZE cursor{};
            const int maxWidth = search.right - search.left - s(6);
            while(removed < caret && GetTextExtentPoint32W(dc,searchText.c_str()+removed,
                  static_cast<int>(caret-removed),&cursor) && cursor.cx >= maxWidth) {
                removed += IS_HIGH_SURROGATE(searchText[removed]) ? 2 : 1;
            }
            if(!reading.empty()) {
                const auto start = query.size() > removed ? query.size()-removed : 0;
                SIZE from{}, to{};
                GetTextExtentPoint32W(dc,searchText.c_str()+removed,static_cast<int>(start),&from);
                GetTextExtentPoint32W(dc,searchText.c_str()+removed,static_cast<int>(searchText.size()-removed),&to);
                to.cx = std::min(to.cx,static_cast<LONG>(maxWidth));
                if(to.cx > from.cx) fill(dc,{search.left+from.cx,s(40),search.left+to.cx,s(41)},palette.accent);
            }
            searchText.erase(0,removed);
            SelectObject(dc,old);
            const int x = MulDiv(static_cast<int>(search.left + cursor.cx),96,static_cast<int>(dpi));
            segment(dc,x+2,21,x+2,36,palette.accent,2);
        }
        label(dc,search,searchText,normal.value,placeholder?palette.number:palette.fg);
        if(!placeholder) {
            segment(dc,w-197,24,w-187,34,palette.number);
            segment(dc,w-187,24,w-197,34,palette.number);
        }
        rounding(dc,control(mode),palette.button,palette.button);
        label(dc,control(mode),chinese ? L"中" : L"英",detailFont.value,palette.accent,DT_CENTER);
        const wchar_t *names[]{L"最近",L"置顶",L"收藏"};
        for(int i=0; i<3; ++i) {
            if(i==static_cast<int>(tab))rounding(dc,control(firstTab+i),palette.hover,palette.hover);
            label(dc,control(firstTab+i),names[i],normal.value,i == static_cast<int>(tab) ? palette.accent : palette.fg,DT_CENTER);
        }
        fill(dc,rect(15,55,w-30,1),palette.border);


        if(!reading.empty()) {
            const size_t base = choice/visibleChoices*visibleChoices;
            for(int i=0; i<visibleChoices && base+static_cast<size_t>(i)<candidates.size(); ++i) {
                const auto index = base+static_cast<size_t>(i);
                const auto bounds = control(firstCandidate+i);
                const bool picked = index == choice;
                rounding(dc,bounds,picked ? palette.hot : palette.inactive,picked ? palette.accent : palette.border);
                label(dc,bounds,std::to_wstring(i+1)+L" "+candidates[index],normal.value,
                      palette.fg,DT_CENTER);
            }
            label(dc,rect(16,193,w-32,30),candidates.empty() ? L"回车以拼音搜索" : L"空格或数字选词 · 回车以拼音搜索",
                  detailFont.value,palette.number,DT_CENTER);
        } else if(listBusy || listError || entries.empty()) {
            const wchar_t *empty = query.empty() ? L"还没有已保存的文本" : L"没有匹配的记录，可清空搜索";
            label(dc,control(retry),listBusy ? L"正在读取" : listError ? L"读取失败 · 点击重试" : empty,
                  normal.value,listError?palette.accent:palette.number,DT_CENTER);
            if(entries.empty() && !listError && !listBusy && query.empty()) {
                label(dc,rect(15,205,w-30,32),L"可在管理页保存当前剪贴板文本",detailFont.value,palette.number,DT_CENTER);
            }
        } else {
            for(int i=0; i<visibleRows && first+i<static_cast<int>(entries.size()); ++i) {
                const int row = first+i;
                const auto &entry = entries[static_cast<size_t>(row)];
                auto bounds = control(firstRow+i);
                if(row == selected || hovered == firstRow+i) {
                    rounding(dc,bounds,row == selected ? palette.hover : palette.inactive,
                                    row == selected ? palette.hover : palette.inactive);
                }
                const int y = 104 + i*45;
                if(entry.pinned) pin(dc,30,y+19,palette.accent);
                else label(dc,rect(19,y,22,42),entry.favorite ? L"★" : L"▤",normal.value,
                           entry.favorite ? palette.accent : palette.number,DT_CENTER);
                label(dc,rect(49,y,split()-74,42),oneLine(entry.text),normal.value,
                      row == selected ? palette.accent : palette.fg);
            }
            const int x = split()+20, span = w-x-22;
            fill(dc,rect(split(),71,1,292),palette.border);
            label(dc,rect(x,64,span-70,30),L"纯文本",normal.value,palette.number);
            if(selected>=0 && tab!=2 && !preview.empty() && !askStar){
                auto &item=entries.at(selected);
                if(hovered==pinQuick||item.pinned)rounding(dc,control(pinQuick),palette.hover,palette.hover);
                pin(dc,w-77,79,item.pinned?palette.accent:palette.number);
                if(hovered==starQuick)rounding(dc,control(starQuick),palette.hover,palette.hover);
                label(dc,control(starQuick),item.favorite?L"★":L"☆",title.value,
                      item.favorite?palette.accent:palette.number,DT_CENTER);
            }
            if(askStar){
                label(dc,rect(x,115,span,32),L"另存为长期收藏？",normal.value,palette.fg);
                label(dc,rect(x,158,span,30),L"开启收藏同步时会上传此副本，",detailFont.value,palette.number);
                label(dc,rect(x,189,span,30),L"授权管理员可查看。",detailFont.value,palette.number);
                rounding(dc,control(saveStar),palette.accent,palette.accent);
                label(dc,control(saveStar),L"确认收藏",normal.value,palette.selected,DT_CENTER);
                label(dc,control(cancelStar),L"取消",normal.value,palette.fg,DT_CENTER);
            }else if(selected >= 0) {
                auto &entry = entries.at(selected);
                auto box = rect(x,110,span-6,212);
                auto measure = box;
                const auto saved = SaveDC(dc);
                SelectObject(dc,normal.value);
                SetTextColor(dc,palette.fg);
                const UINT flags = DT_WORDBREAK|DT_NOPREFIX|DT_EDITCONTROL|DT_EXPANDTABS;
                const auto &text = previewFailed ? std::wstring(L"点击记录重新加载") :
                                   previewBusy ? std::wstring(L"正在读取…") : preview;
                DrawTextW(dc,text.c_str(),-1,&measure,flags|DT_CALCRECT);
                maxScroll = std::max(0L,measure.bottom-box.bottom);
                IntersectClipRect(dc,box.left,box.top,box.right,box.bottom);
                box.top -= scroll;
                box.bottom += maxScroll - scroll + s(26);
                DrawTextW(dc,text.c_str(),-1,&box,flags);
                RestoreDC(dc,saved);
                if(maxScroll > 0) {
                    const int thumb = std::max(18,212*s(212)/(s(212)+maxScroll));
                    fill(dc,rect(w-16,110+(212-thumb)*scroll/maxScroll,3,thumb),palette.border);
                }
                label(dc,rect(x,336,span,30),expiryLabel(entry.expires) +
                      (entry.pinned ? L"   ·   已置顶" : L"") + (entry.favorite ? L"   ·   已收藏" : L""),
                      detailFont.value,palette.number);
            } else label(dc,rect(x,156,span,64),L"选择一条记录查看全文",normal.value,palette.number,DT_CENTER);
        }
        fill(dc,rect(15,380,w-30,1),palette.border);
        std::wstring footer = status.empty() ? L"↑ ↓ 选择    Tab 切换    双击粘贴    Esc 关闭" : status;
        if(status.empty() && total > visibleRows) {
            const int index = selected >= 0 ? selected : first;
            footer += L"  ·  " + std::to_wstring(offset+index+1) + L" / " + std::to_wstring(total);
        }
        if(askStar)footer=L"Enter 确认收藏    Esc 取消";
        else if(!changeLabel.empty())footer=L"正在保存…";
        else if(pasteBusy || confirmAfterPreview) footer = L"正在核对记录";
        label(dc,rect(17,394,w-155,36),footer,detailFont.value,palette.number);
        const bool canPaste = !askStar && selected >= 0 && !preview.empty() && !previewBusy && reading.empty() && !searchBusy && !listBusy && !pasteBusy;
        rounding(dc,control(paste),canPaste ? palette.accent : palette.disabled,canPaste ? palette.accent : palette.disabled);
        label(dc,control(paste),L"粘贴  ↵",normal.value,canPaste?palette.selected:palette.number,DT_CENTER);
    }
    void properties() {
        DWORD pid = 0;
        GetWindowThreadProcessId(editor,&pid);
        auto prop = [&](const wchar_t *name, uintptr_t value) {
            if(value) SetPropW(window,name,reinterpret_cast<HANDLE>(value));
            else RemovePropW(window,name);
        };
        prop(L"ZapIME.EditorPID",state == State::closed ? 0 : pid);
        prop(L"ZapIME.RecoveryReady",state==State::list&&recovering()&&!restore.rows.empty()&&!listBusy);
        prop(L"ZapIME.RecoveryMarked",state==State::list&&recovering()?restore.chosen.size():0);
        prop(L"ZapIME.ClipboardRows",state == State::list ? entries.size()+1 : 0);
        prop(L"ZapIME.ClipboardComposing",state == State::list && !reading.empty());
        prop(L"ZapIME.ClipboardReady",state == State::list && !listBusy && !listError && !searchBusy);
        prop(L"ZapIME.ClipboardPreview",state == State::list && !preview.empty() && !previewBusy);
        prop(L"ZapIME.ClipboardSelected",state != State::list || selected < 0 ? 0 : static_cast<uintptr_t>(selected)+1);
        prop(L"ZapIME.ClipboardSearchLength",state == State::list ? query.size() : 0);
    }
    void draw() {
        if(!window || state == State::closed) return;
        DpiScope scope;
        const auto palette = colors(night);
        CandidateFrame frame(width,height,margin);
        auto dc = frame.canvas();
        if(!dc) throw std::runtime_error("clipboard surface");
        present(dc);
        frame.finish(width,height,margin,static_cast<float>(s(13)),dpi/100.f,palette.border,palette.bg,night);
        POINT dest{board.left-margin,board.top-margin}, source{};
        SIZE size{width+2*margin,height+2*margin};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        if(!UpdateLayeredWindow(window,nullptr,&dest,&size,dc,&source,0,&blend,ULW_ALPHA))
            throw std::runtime_error("clipboard surface");
        properties();
        if(!IsWindowVisible(window)) {
            if(standalone && state == State::list) {
                ShowWindow(window,SW_SHOW);
                SetForegroundWindow(window);
                SetFocus(window);
                if(!focused()) finish({{"kind","close"}});
            } else ShowWindow(window,SW_SHOWNOACTIVATE);
        }
    }
    int hit(POINT point) const {
        point.x -= margin;
        point.y -= margin;
        if(state != State::list) return none;
        if(recovering())return hitRecovery(point);
        if(askStar){
            for(int id : {cancelStar,saveStar,dismiss}){
                auto bounds=control(id);if(PtInRect(&bounds,point))return id;
            }
            return none;
        }
        if(selected>=0&&tab!=2&&reading.empty()&&!preview.empty()){
            for(int id : {pinQuick,starQuick}){
                auto bounds=control(id);if(PtInRect(&bounds,point))return id;
            }
        }
        for(int id : {clearSearch,mode,searchBox,manage,dismiss,paste}) {
            if(id == clearSearch && query.empty() && reading.empty()) continue;
            auto bounds = control(id);
            if(PtInRect(&bounds,point)) return id;
        }
        for(int i=0; i<3; ++i) {
            auto bounds = control(firstTab+i);
            if(PtInRect(&bounds,point)) return firstTab+i;
        }
        if(listError) {
            auto bounds = control(retry);
            if(PtInRect(&bounds,point)) return retry;
        }
        if(!reading.empty()) {
            const size_t base = choice/visibleChoices*visibleChoices;
            for(int i=0; i<visibleChoices && base+static_cast<size_t>(i)<candidates.size(); ++i) {
                auto bounds = control(firstCandidate+i);
                if(PtInRect(&bounds,point)) return firstCandidate+i;
            }
            return none;
        }
        for(int i=0; i<visibleRows && first+i<static_cast<int>(entries.size()); ++i) {
            auto bounds = control(firstRow+i);
            if(PtInRect(&bounds,point)) return firstRow+i;
        }
        return none;
    }
    void activate(int item) {
        if(!sameTarget()) {
            finish({{"kind","close"}});
            return;
        }
        if(recovering()){partAction(item);return;}
        if(item == dismiss) {
            finish({{"kind","close"}});
            return;
        }
        if(item == manage) {
            finish({{"kind","manageClip"}});
            return;
        }
        if(searchBusy || pasteBusy || confirmAfterPreview || !sameTarget()) return;
        switch(item) {
        case clearSearch: clearQuery(); break;
        case mode: if(reading.empty() && !searchBroken) chinese = !chinese; break;
        case paste: confirm(); break;
        case pinQuick: changeEntry(false); break;
        case starQuick: case saveStar: changeEntry(true); break;
        case cancelStar: askStar=false; break;
        case retry: requestList(); break;
        case firstTab: case firstTab+1: case firstTab+2: changeTab(static_cast<unsigned>(item-firstTab)); break;
        default:
            if(item >= firstCandidate) selectChoice(choice/visibleChoices*visibleChoices + static_cast<size_t>(item-firstCandidate));
            else if(item >= firstRow) {
                const int row = first + item - firstRow;
                if(row != selected || previewFailed) { selected = row; loadPreview(); }
                firstClick = selection;
            }
            break;
        }
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch(msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_KEYUP:
            if(standalone && wp == VK_SHIFT && std::exchange(shiftAlone,false)) key(VK_SHIFT,{});
            return 0;
        case WM_KEYDOWN: {
            if(!standalone || state != State::list) break;
            if(wp == VK_SHIFT) {
                if(!(lp & (1LL<<30))) shiftAlone = true;
                return 0;
            }
            shiftAlone = false;
            if((GetKeyState(VK_CONTROL)|GetKeyState(VK_MENU)|GetKeyState(VK_LWIN)|GetKeyState(VK_RWIN))&0x8000) return 0;
            BYTE keysNow[256]{};
            WCHAR chars[4]{};
            std::string ascii;
            if(GetKeyboardState(keysNow) && ToUnicode(static_cast<UINT>(wp),(lp>>16)&255,keysNow,chars,4,4)==1 &&
               chars[0]>=32 && chars[0]<127) ascii.assign(1,static_cast<char>(chars[0]));
            key(static_cast<UINT>(wp),ascii);
            return 0;
        }
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            return state == State::list && PtInRect(&board,pt) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0};
            TrackMouseEvent(&tracking);
            const auto item = hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            if(hovered != item) {
                hovered = item;
                if(pressed != item) pressed = none;
                draw();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            pressed = hovered = none;
            draw();
            return 0;
        case WM_LBUTTONDBLCLK: {
            pressed = none;
            if(recovering())return 0;
            const auto item = hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            if(item >= firstRow && item < firstRow+visibleRows && firstClick == selection &&
               first + item-firstRow == selected && !searchBusy && !pasteBusy) confirm();
            draw();
            return 0;
        }
        case WM_LBUTTONDOWN:
            firstClick = 0;
            pressed = hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            return 0;
        case WM_LBUTTONUP: {
            const auto item = hit({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            if(std::exchange(pressed,none) == item && item != none) activate(item);
            draw();
            return 0;
        }
        case WM_MOUSEWHEEL:
            if(recovering()){
                restore.scroll=std::clamp(restore.scroll+(GET_WHEEL_DELTA_WPARAM(wp)>0?-1:1)*s(64),0,restore.limit);
                draw();return 0;
            }
            if(state == State::list && !askStar && reading.empty() && !pasteBusy && !confirmAfterPreview && !searchBusy) {
                const int step = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
                if(GET_X_LPARAM(lp) - board.left > s(split())) scroll = std::clamp(scroll + step*s(48),0,maxScroll);
                else moveSelection(step);
                draw();
            }
            return 0;
        case WM_TIMER:
            if(wp == timer) tick();
            return 0;
        case WM_WTSSESSION_CHANGE:
            if(wp!=WTS_SESSION_LOCK && wp!=WTS_CONSOLE_DISCONNECT && wp!=WTS_REMOTE_DISCONNECT &&
               wp!=WTS_SESSION_LOGOFF)return 0;
            [[fallthrough]];
        case WM_DISPLAYCHANGE: case WM_DPICHANGED:
            if(state == State::list) finish({{"kind","close"}});
            else close();
            return 0;
        case WM_SETTINGCHANGE: case WM_THEMECHANGED:
            night = theme ? theme == 2 : darkMode();
            draw();
            return 0;
        case WM_CLOSE:
            if(state == State::list) finish({{"kind","close"}});
            else close();
            return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if(msg == WM_NCCREATE) {
            auto *self = static_cast<QuickClipboard *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        auto self = reinterpret_cast<QuickClipboard *>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(!self || self->window != hwnd) return DefWindowProcW(hwnd,msg,wp,lp);
        try {
            return self->handle(msg,wp,lp);
        } catch(...) {
            const auto activeList = self->state == State::list;
            self->close();
            if(activeList) {
                try { self->notify({{"kind","close"}}); } catch(...) {}
            }
            return 0;
        }
    }

    bool show(HWND target, RECT anchor, State type) {
        DpiScope scope;
        editor = target;
        if(!focused() || !GetWindowRect(editor,&editorRect)) return false;
        const auto monitor = MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if(!monitor || !GetMonitorInfoW(monitor,&info)) return false;
        UINT unused = 0;
        if(FAILED(GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&dpi,&unused)) || !dpi) {
            dpi = GetDpiForWindow(target);
            if(!dpi) dpi = 96;
        }
        margin = s(16);
        const RECT work = info.rcWork;
        const int maxWidth = work.right-work.left-2*margin;
        const int wanted = std::min(s(type == State::list ? 760 : 350),maxWidth);
        if(wanted < s(type == State::list ? 450 : 270)) return false;
        width = wanted;
        height = s(type == State::list ? 444 : 53);
        RECT inner = work;
        InflateRect(&inner,-margin,-margin);
        board = place(anchor,inner,width,height,s(6));
        if(IsRectEmpty(&board)) {
            if(height > inner.bottom-inner.top) return false;
            LONG x = std::clamp(anchor.left,inner.left,inner.right-width);
            LONG y = std::clamp(anchor.bottom+s(6),inner.top,inner.bottom-height);
            board = {x,y,x+width,y+height};
        }
        if(!window) {
            HINSTANCE instance = GetModuleHandleW(nullptr);
            WNDCLASSW cls{};
            cls.style = CS_DBLCLKS;
            cls.lpfnWndProc = proc;
            cls.hInstance = instance;
            cls.hCursor = LoadCursorW(nullptr,IDC_ARROW);
            cls.lpszClassName = className;
            if(!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
            window = CreateWindowExW(WS_EX_LAYERED|WS_EX_TOPMOST|(standalone ? 0 : WS_EX_NOACTIVATE)|WS_EX_TOOLWINDOW,
                className,L"闪电剪贴板",WS_POPUP,board.left,board.top,1,1,nullptr,nullptr,instance,this);
            if(!window) return false;
        }
        night = theme ? theme == 2 : darkMode();
        title.set(s(19));
        normal.set(s(16));
        detailFont.set(s(13));
        state = type;
        if(!SetTimer(window,timer,40,nullptr)) {
            close();
            return false;
        }
        return true;
    }

public:
    explicit QuickClipboard(std::function<void(Json)> callback) : notify(std::move(callback)) {}
    QuickClipboard(const QuickClipboard &) = delete;
    QuickClipboard &operator=(const QuickClipboard &) = delete;
    ~QuickClipboard() {
        close();
        if(window) {
            HWND dying = std::exchange(window,nullptr);
            DestroyWindow(dying);
        }
    }
    void guardOrigin(std::function<bool()> validate){originValid=std::move(validate);}
    void probeStage(uintptr_t stage) const {
        if(window)SetPropW(window,L"ZapIME.RecallStage",reinterpret_cast<HANDLE>(stage));
    }
    bool activeList() const { return state == State::list; }
    bool ownsFocus() const { return window && GetForegroundWindow()==window; }
    void configure(int mode) { theme = mode; }
    void open(HWND target, RECT anchor, const Json &privateEngineConfig,bool global = false) {
        close();
        standalone = global;
        if(!zaplib::history::availableDesktop()||!show(target,anchor,State::list)||
           !(watchingLock=WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION)!=FALSE)) {
            finish({{"kind","close"}});
            return;
        }
        config = privateEngineConfig;
        config["private"] = true;
        requestList();
        draw();
    }
    void recover(HWND target,RECT anchor,const std::string &app){
        close();standalone=false;
        if(app.empty()||!zaplib::history::availableDesktop()||!show(target,anchor,State::list)||
           !(watchingLock=WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION)!=FALSE)){
            finish({{"kind","close"}});return;
        }
        restore.app=app;loadGroups();draw();
    }
    void key(UINT vk, std::string ascii) {
        if(state != State::list) return;
        if(!sameTarget()) {
            finish({{"kind","close"}});
            return;
        }
        if(recovering()){recoveryKey(vk);draw();return;}
        if(keys.size() < 32) keys.push_back({vk,std::move(ascii)});
        else status = L"输入暂时繁忙，请重试";
        drainKeys();
        draw();
    }
    void message(HWND target, RECT anchor, std::wstring text) {
        close();
        if(show(target,anchor,State::message)) {
            status = std::move(text);
            messageUntil = GetTickCount64()+2000;
            draw();
        }
    }
    void close() {
        const bool returning=standalone&&state==State::list&&ownsFocus();
        state = State::closed;
        if(window) {
            if(watchingLock){WTSUnRegisterSessionNotification(window);watchingLock=false;}
            KillTimer(window,timer);
            if(returning&&IsWindow(editor)&&ownsFocus())SetForegroundWindow(GetAncestor(editor,GA_ROOT));
            ShowWindow(window,SW_HIDE);
            properties();
        }
        editor = nullptr;
        worker.reset(++session);
        restore=Recovery{};
        query.clear();
        reading.clear();
        readingCaret = 0;
        candidates.clear();
        status.clear();
        config = nullptr;
        profile.clear();
        fallbackAscii.clear();
        pendingSuffix.clear();
        pendingId.clear();keepId.clear();changeLabel.clear();
        pendingRevision = 0;
        keys.clear();
        forgetResults();
        shiftAlone = false;
        firstClick = 0;
        offset = 0;
        tab = 0;
        choice = 0;
        pressed = hovered = none;
        searchBusy = listBusy = pasteBusy = listError = searchBroken = false;
    }
};

} // namespace zapui
