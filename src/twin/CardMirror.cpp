/**
 * @file CardMirror.cpp
 * @brief See CardMirror.hpp.
 */
#include "twin/CardMirror.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "crosspad/util/Crc32.hpp"

namespace twin {

namespace fs = std::filesystem;
using namespace crosspad::live;

namespace {

constexpr uint32_t kPart = 64 * 1024;          // asked for at a time: how long something more urgent waits
constexpr size_t   kOut = 3;                   // parts asked for ahead, so that the pipe is never empty
constexpr uint32_t kSmall = 64 * 1024;
constexpr uint32_t kLargest = 512u << 20;
constexpr size_t   kFetching = 8;
constexpr size_t   kMostWaiting = 8192;        // frames: 1.7 MB
constexpr double   kSilentMs = 6000;           // nothing came for so long: asked again
constexpr double   kCheckBytesPerMs = 300;     // ... but a long file's CRC takes its time
constexpr int      kTries = 3;
constexpr size_t   kMaxFiles = 200000;
constexpr uint64_t kLeaveFree = 2ull << 30;    // of the computer's disk
constexpr double   kRoomMs = 2000;
constexpr double   kWantMs = 300;
constexpr double   kGoneMs = 700;              // a CrossPad takes a file away and puts its new one there: not gone yet
/* A CrossPad without the time gives every file its first moments: such a time
 * says nothing, and the small files are fetched anew each time. */
constexpr uint32_t kRealTime = 1704067200;     // 2024-01-01
const char* const kMark = "/mirror-of-a-crosspad.txt";

bool under(const std::string& path, const std::string& folder) {
    return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/';
}

const std::string& nameOf(const std::string& s) { return s; }
template <class V> const std::string& nameOf(const std::pair<const std::string, V>& p) { return p.first; }
/// Every entry of @p sorted that is @p path or in it; @p f may erase none.
template <class C, class F> void each(const C& sorted, const std::string& path, F f) {
    for (auto it = sorted.lower_bound(path); it != sorted.end() && nameOf(*it).compare(0, path.size(), path) == 0; ++it)
        if (nameOf(*it).size() == path.size() || nameOf(*it)[path.size()] == '/') f(*it);
}

bool statFile(const std::string& path, uint32_t& size, uint32_t& modified) {
#ifdef _WIN32
    struct _stat64 st;
    if (_wstat64(fs::u8path(path).c_str(), &st) != 0 || !(st.st_mode & _S_IFREG)) return false;
#else
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
#endif
    size = (uint32_t)st.st_size;
    modified = (uint32_t)st.st_mtime;
    return true;
}

void setModified(const std::string& path, uint32_t t) {
#ifdef _WIN32
    struct _utimbuf u{(time_t)t, (time_t)t};
    _wutime(fs::u8path(path).c_str(), &u);
#else
    struct utimbuf u{(time_t)t, (time_t)t};
    utime(path.c_str(), &u);
#endif
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!f) return false;
    out.resize((size_t)f.tellg());
    f.seekg(0);
    return out.empty() || (bool)f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)out.size());
}

} // namespace

// ── From anywhere ─────────────────────────────────────────────────────────

void CardMirror::open(const std::string& dir) {
    std::lock_guard<std::mutex> l(mutex_);
    openDir_ = dir;
    reopen_ = true;
    in_.clear();
    told_.clear();
    status_ = {};
    here_.clear();
}

void CardMirror::onFrame(const uint8_t* d, size_t n) {
    CardFrame f;
    if (!parseCard(d, n, f)) return;
    std::lock_guard<std::mutex> l(mutex_);
    if (in_.size() < kMostWaiting) in_.push_back(f);   // else the disk stands: asked again later
}

void CardMirror::want(std::vector<std::string> paths) {
    std::lock_guard<std::mutex> l(mutex_);
    askedWant_ = std::move(paths);
}

void CardMirror::setBusy(bool busy) {
    std::lock_guard<std::mutex> l(mutex_);
    askedBusy_ = busy;
}

void CardMirror::setLocalCopy(const std::string& dir) {
    std::lock_guard<std::mutex> l(mutex_);
    askedCopy_ = dir;
}

std::vector<CardMirror::Change> CardMirror::take() {
    std::lock_guard<std::mutex> l(mutex_);
    return std::exchange(told_, {});
}

CardMirror::Status CardMirror::status() const {
    std::lock_guard<std::mutex> l(mutex_);
    return status_;
}

bool CardMirror::here(const std::string& path) const {
    std::lock_guard<std::mutex> l(mutex_);
    const auto it = here_.find(path);
    return it != here_.end() && it->second;
}

/// What the others may read of this pass.
void CardMirror::publish() {
    Status s;
    s.listed = listed_;
    s.files = card_.size();
    s.missing = small_.size() + large_.size();
    std::map<std::string, bool> here;
    for (const std::string& w : want_) {
        size_t all = 0, missing = 0;
        each(card_, w, [&](const auto& f) { ++all; missing += small_.count(f.first) || large_.count(f.first); });
        s.wanted += all;
        s.wantedMissing += missing;
        here[w] = all && !missing;
    }
    if (!fetching_.empty()) s.now = fetching_.front()->path;
    s.bytes = bytes_;
    s.foundHere = foundHere_;
    s.failed = failed_;
    s.full = full_;
    std::lock_guard<std::mutex> l(mutex_);
    if (reopen_) return;                       // of another card by now
    status_ = std::move(s);
    here_ = std::move(here);
    told_.insert(told_.end(), std::make_move_iterator(changes_.begin()), std::make_move_iterator(changes_.end()));
    changes_.clear();
}

// ── The task ──────────────────────────────────────────────────────────────

void CardMirror::ask(Request r) {
    uint8_t p[kCardPayload], b[kCardFrame];
    size_t n = 0;
    switch (r.message) {
        case CardMessage::Get:   n = encodeGet(p, r.offset, r.length, r.file->path); break;
        case CardMessage::Check: n = encodePath(p, r.file->path); break;
        default:                 n = encodePath(p, r.folder); break;
    }
    const unsigned id = nextId_;
    nextId_ = nextId_ + 1 < kCardIds ? nextId_ + 1 : 1;
    r.sentAt = now_;
    if (out_.empty()) heardAt_ = now_;
    const size_t len = cardFrame(b, r.message, id, p, n);
    out_[id] = std::move(r);
    send_(b, len);
}

void CardMirror::askList(const std::string& folder) {
    Request r{CardMessage::List, nullptr, folder};
    ask(std::move(r));
}

void CardMirror::askPart(const std::shared_ptr<Fetch>& f) {
    Request r{CardMessage::Get, f, {}};
    r.offset = f->asked;
    r.length = f->known || f->info.size ? std::min(kPart, f->info.size - std::min(f->info.size, f->asked)) : kPart;
    if (!r.length) r.length = kPart;           // an empty file, or one that has grown: at least its Done
    f->asked += r.length;
    ask(std::move(r));
}

bool CardMirror::same(const std::string& path, const Info& info) const {
    uint32_t size, modified;
    return statFile(local(path), size, modified) && size == info.size && modified == info.modified &&
           (info.modified >= kRealTime || size > kSmall);
}

/// A file of the card: to be fetched when it is not here.
void CardMirror::consider(const std::string& path, const Info& info) {
    if (card_.size() >= kMaxFiles || info.size > kLargest) return;
    card_[path] = info;
    small_.erase(path);
    large_.erase(path);
    if (!same(path, info)) (info.size <= kSmall ? small_ : large_).insert(path);
}

void CardMirror::drop(const std::string& path) {
    auto gone = [&](const std::string& p) { return p == path || under(p, path); };
    for (auto it = card_.lower_bound(path); it != card_.end() && it->first.compare(0, path.size(), path) == 0;)
        it = gone(it->first) ? card_.erase(it) : std::next(it);
    for (auto* set : {&small_, &large_})
        for (auto it = set->lower_bound(path); it != set->end() && it->compare(0, path.size(), path) == 0;)
            it = gone(*it) ? set->erase(it) : std::next(it);
    fresh_.erase(std::remove_if(fresh_.begin(), fresh_.end(), gone), fresh_.end());
    std::error_code ec;
    if (fs::remove_all(fs::u8path(local(path)), ec) > 0 && !ec) changes_.push_back({path, true});
}

/// Gone from the card, unless it is written again in a moment.
void CardMirror::leaves(const std::string& path) {
    small_.erase(path);
    large_.erase(path);
    fresh_.erase(std::remove(fresh_.begin(), fresh_.end(), path), fresh_.end());
    leaving_.emplace(path, now_ + kGoneMs);
}

/// @p path is written: it stays, and the folder that went before it goes now, not with it.
void CardMirror::settle(const std::string& path) {
    leaving_.erase(path);
    for (auto it = leaving_.begin(); it != leaving_.end();) {
        if (!under(path, it->first)) { ++it; continue; }
        drop(it->first);
        it = leaving_.erase(it);
    }
}

static bool songFolder(const std::string& path) {
    return path.compare(0, 7, "/SONGS/") == 0 && path.size() > 7 && path.find('/', 7) == std::string::npos;
}

/// The songs' folders here as in the list just taken of @p folder, "" for all.
void CardMirror::songFolders(const std::string& folder) {
    std::error_code ec;
    std::vector<std::string> gone;
    if (songFolder(folder)) {
        if (!pageSongs_.count(folder)) gone.push_back(folder);
    } else if (folder.empty() || folder == "/SONGS") {
        for (fs::directory_iterator it(fs::u8path(local("/SONGS")), ec), end; !ec && it != end; it.increment(ec)) {
            const std::string p = "/SONGS/" + it->path().filename().u8string();
            if (!pageSongs_.count(p)) gone.push_back(p);
        }
    }
    for (const std::string& p : gone) drop(p);
    for (const std::string& p : pageSongs_)
        if (fs::create_directories(fs::u8path(local(p)), ec)) changes_.push_back({p, false});
}

void CardMirror::listed(const Request& r, bool whole) {
    std::map<std::string, Info> page;
    page.swap(page_);
    if (whole) {
        /* What is here and no longer there. Only in a folder that is a copy. */
        std::vector<std::string> gone;
        std::error_code ec;
        for (const std::string& top : r.folder.empty() ? std::vector<std::string>{"/SONGS", "/crosspad"} : std::vector<std::string>{r.folder}) {
            const std::string root = local(top);
            for (fs::recursive_directory_iterator it(fs::u8path(root), ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code e;
                if (it->is_directory(e)) continue;
                const std::string p = it->path().generic_u8string().substr(dir_.size());
                if (!page.count(p)) gone.push_back(p);
            }
        }
        for (const std::string& p : gone) drop(p);
        songFolders(r.folder);
        for (auto it = r.folder.empty() ? card_.begin() : card_.lower_bound(r.folder); it != card_.end();) {
            if (!r.folder.empty() && it->first.compare(0, r.folder.size(), r.folder) != 0) break;
            const bool in = r.folder.empty() || under(it->first, r.folder);
            if (in && !page.count(it->first)) { small_.erase(it->first); large_.erase(it->first); it = card_.erase(it); }
            else ++it;
        }
    }
    pageSongs_.clear();
    for (const auto& [path, info] : page) consider(path, info);
    if (r.folder.empty()) {
        listed_ = true;
        printf("[card] %zu files on the CrossPad's card, %zu not here yet\n", card_.size(), small_.size() + large_.size());
    }
}

void CardMirror::fail(const std::string& path) {
    if (++tries_[path] < kTries) return;
    small_.erase(path);
    large_.erase(path);
    fresh_.erase(std::remove(fresh_.begin(), fresh_.end(), path), fresh_.end());
    ++failed_;
    printf("[card] %s does not come\n", path.c_str());
}

void CardMirror::again(const std::shared_ptr<Fetch>& f) {
    for (auto it = out_.begin(); it != out_.end();) it = it->second.file == f ? out_.erase(it) : std::next(it);
    f->checking = false;
    f->bytes.resize(f->good);
    f->asked = (uint32_t)f->good;
    if (++f->tries < kTries) { askPart(f); return; }
    fetching_.erase(std::remove(fetching_.begin(), fetching_.end(), f), fetching_.end());
    fail(f->path);
}

/// Every byte is here: into its place, unless the same is there.
void CardMirror::finish(Fetch& f) {
    const std::string to = local(f.path), part = to + ".part";
    std::vector<uint8_t> old;
    uint32_t size, modified;
    const bool same = statFile(to, size, modified) && size == f.bytes.size() && readFile(to, old) && old == f.bytes;
    std::error_code ec;
    if (!same) {
        fs::create_directories(fs::u8path(to).parent_path(), ec);
        {
            std::ofstream o(fs::u8path(part), std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(f.bytes.data()), (std::streamsize)f.bytes.size());
            if (!o.flush()) ec = std::make_error_code(std::errc::io_error);
        }
        if (!ec) fs::rename(fs::u8path(part), fs::u8path(to), ec);
        if (ec) {
            printf("[card] %s: %s\n", to.c_str(), ec.message().c_str());
            fs::remove(fs::u8path(part), ec);
            fail(f.path);
            return;
        }
    }
    changes_.push_back({f.path, false, same});
    setModified(to, f.info.modified);
    card_[f.path] = f.info;
    small_.erase(f.path);
    large_.erase(f.path);
    fresh_.erase(std::remove(fresh_.begin(), fresh_.end(), f.path), fresh_.end());
    tries_.erase(f.path);
}

void CardMirror::changed(const CardFrame& f) {
    CardChange change;
    uint32_t size;
    std::string path;
    if (!decodeChange(f.payload, f.size, change, size, path)) return;
    /* One being fetched is of the past now. */
    fetching_.erase(std::remove_if(fetching_.begin(), fetching_.end(), [&](const auto& x) {
        return change != CardChange::Lost && (x->path == path || under(x->path, path));
    }), fetching_.end());
    if (change != CardChange::Removed) settle(path);
    switch (change) {
        case CardChange::Written:
            if (size > kLargest) return;
            card_[path] = {size, 0};
            small_.erase(path);
            large_.erase(path);
            (size <= kSmall ? small_ : large_).insert(path);
            fresh_.erase(std::remove(fresh_.begin(), fresh_.end(), path), fresh_.end());
            fresh_.push_front(path);
            tries_.erase(path);
            break;
        case CardChange::Removed: leaves(path); break;
        case CardChange::Folder:  lists_.push_front(path); break;
        case CardChange::Lost:    lists_.push_back(""); break;
    }
}

void CardMirror::handle(const CardFrame& f) {
    heardAt_ = now_;
    if (f.message == CardMessage::Changed) { changed(f); return; }
    const auto it = out_.find(f.id);
    if (it == out_.end()) return;              // of a question given up
    Request& r = it->second;
    if (f.message == CardMessage::Entries) {
        if (r.message != CardMessage::List) return;
        CardEntry e;
        pageFolder_.clear();                   // every frame says it anew
        for (size_t at = 0; decodeEntry(f.payload, f.size, at, e);) {
            if (e.folder) {
                pageFolder_ = e.name;
                if (songFolder(e.name) && cardMirrored(e.name) && pageSongs_.size() < kMaxFiles) pageSongs_.insert(e.name);
                continue;
            }
            const std::string path = pageFolder_ + "/" + e.name;
            if (!pageFolder_.empty() && cardMirrored(path) && page_.size() < kMaxFiles) page_[path] = {e.size, e.modified};
        }
        return;
    }
    if (f.message == CardMessage::Data) {
        if (r.message != CardMessage::Get || f.size < 4) return;
        const uint32_t at = f.payload[0] | (uint32_t)f.payload[1] << 8 | (uint32_t)f.payload[2] << 16 | (uint32_t)f.payload[3] << 24;
        Fetch& x = *r.file;
        const size_t n = f.size - 4;
        // In order and within what was asked for: else the CRC says no below.
        if (at != x.bytes.size() || at < r.offset || at + n > (uint64_t)r.offset + r.length || at + n > kLargest) return;
        x.bytes.insert(x.bytes.end(), f.payload + 4, f.payload + f.size);
        r.crc = crosspad::crc32(r.crc, f.payload + 4, n);
        bytes_ += n;
        return;
    }
    CardDone d;
    if (!decode(f.payload, f.size, d)) return;
    const Request done = std::move(it->second);
    out_.erase(it);
    if (done.message == CardMessage::List) { listed(done, d.status == CardStatus::Ok); return; }
    const std::shared_ptr<Fetch> x = done.file;
    const auto mine = std::find(fetching_.begin(), fetching_.end(), x);
    if (mine == fetching_.end()) return;       // given up, or written again meanwhile
    auto over = [&] { fetching_.erase(std::find(fetching_.begin(), fetching_.end(), x)); };
    if (d.status == CardStatus::Missing) { over(); leaves(x->path); return; }
    if (d.status != CardStatus::Ok) { over(); fail(x->path); return; }
    if (done.message == CardMessage::Check) {
        /* The same sample on this computer? */
        x->checking = false;
        std::vector<uint8_t> b;
        for (auto [c, end] = bySize_.equal_range(d.size); c != end; ++c)
            if (readFile(c->second, b) && b.size() == d.size && crosspad::crc32(0, b.data(), b.size()) == d.crc) {
                x->bytes = std::move(b);
                x->info = {d.size, d.modified};
                ++foundHere_;
                over();
                finish(*x);
                return;
            }
        x->info = {d.size, d.modified};
        x->known = true;
        askPart(x);
        return;
    }
    const Info info{d.size, d.modified};
    const bool first = !x->known;
    if (first) { x->info = info; x->known = true; }
    if (info.size != x->info.size || info.modified != x->info.modified) {
        over();                                // written while it was read
        fail(x->path);
        return;
    }
    if (done.crc != d.crc || x->bytes.size() < std::min<uint64_t>(info.size, (uint64_t)done.offset + done.length)) {
        again(x);                              // something of it was lost
        return;
    }
    x->good = x->bytes.size();
    x->tries = 0;
    if (x->bytes.size() == info.size) { over(); finish(*x); return; }
    if (x->bytes.size() > info.size) { over(); fail(x->path); }
}

bool CardMirror::onItsWay(const std::string& path) const {
    return std::any_of(fetching_.begin(), fetching_.end(), [&](const auto& f) { return f->path == path; });
}

/// What names a kit, a song, an instrument: the lists are whole with these alone.
static bool text(const std::string& path) { return path.size() > 5 && path.compare(path.size() - 5, 5, ".json") == 0; }

/// A pad's effects rendered into a file of their own: heard on the CrossPad, seen nowhere.
CardMirror::Rank CardMirror::wantedLarge(const std::string& path) {
    return path.find("/.fx/") == std::string::npos ? WantedLarge : Rendered;
}

CardMirror::Rank CardMirror::rank(const std::string& path) const {
    const bool small = small_.count(path) != 0;
    const bool fresh = std::find(fresh_.begin(), fresh_.end(), path) != fresh_.end();
    if (small && fresh) return FreshSmall;
    for (const std::string& w : want_) if (path == w || under(path, w)) return small ? WantedSmall : wantedLarge(path);
    return fresh ? FreshLarge : small ? (text(path) ? Text : Small) : Large;
}

std::pair<CardMirror::Rank, std::string> CardMirror::pick() const {
    std::pair<Rank, std::string> best{None, ""};
    auto offer = [&](Rank r, const std::string& p) { if (r < best.first && !onItsWay(p)) best = {r, p}; };
    for (const std::string& p : fresh_) if (const bool small = small_.count(p) != 0; small || !full_) offer(small ? FreshSmall : FreshLarge, p);
    for (const std::string& w : want_) {
        if (best.first > WantedSmall) each(small_, w, [&](const std::string& p) { offer(WantedSmall, p); });
        if (best.first > WantedLarge && !full_) each(large_, w, [&](const std::string& p) { offer(wantedLarge(p), p); });
    }
    // Any will do: at most the first few are on their way.
    for (auto it = small_.begin(); best.first > Text && it != small_.end(); ++it) if (text(*it)) offer(Text, *it);
    for (auto it = small_.begin(); best.first > Small && it != small_.end(); ++it) offer(Small, *it);
    for (auto it = large_.begin(); !busy_ && !full_ && best.first > Large && it != large_.end(); ++it) offer(Large, *it);
    return best;
}

void CardMirror::start(const std::string& path) {
    auto f = std::make_shared<Fetch>();
    f->path = path;
    f->info = card_[path];
    fetching_.push_back(f);
    if (f->info.size > kSmall && bySize_.count(f->info.size)) {
        f->checking = true;
        ask({CardMessage::Check, f, {}});
    } else {
        askPart(f);
    }
}

void CardMirror::indexLocal(const std::string& folder) {
    localCopy_ = folder;
    bySize_.clear();
    if (folder.empty()) return;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(fs::u8path(folder), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && bySize_.size() < kMaxFiles; it.increment(ec)) {
        std::error_code e;
        if (!it->is_regular_file(e)) continue;
        const auto size = it->file_size(e);
        if (!e && size > kSmall && size <= kLargest) bySize_.emplace((uint32_t)size, it->path().u8string());
    }
    printf("[card] %zu samples to look among in %s\n", bySize_.size(), folder.c_str());
}

bool CardMirror::prepare(const std::string& dir) {
    std::error_code ec;
    const fs::path d = fs::u8path(dir), mark = fs::u8path(dir + kMark);
    fs::create_directories(d, ec);
    // Files are replaced and removed there as they are on the card.
    if (!fs::exists(mark, ec) && fs::is_empty(d, ec))
        std::ofstream(mark) << "The card of a CrossPad, as CrossPad --follow last saw it.\n"
                               "Kept by the program: what is changed here is lost.\n";
    if (fs::exists(mark, ec)) return true;
    printf("[card] %s is not a copy made here: left alone\n", dir.c_str());
    return false;
}

void CardMirror::openNow(const std::string& dir) {
    out_.clear(); fetching_.clear(); lists_.clear(); page_.clear(); pageSongs_.clear(); tries_.clear(); fresh_.clear(); leaving_.clear();
    changes_.clear();
    card_.clear(); small_.clear(); large_.clear();
    listed_ = false;
    bytes_ = 0;
    foundHere_ = failed_ = 0;
    dir_.clear();
    if (dir.empty() || !prepare(dir)) return;
    dir_ = fs::u8path(dir).generic_u8string();
    wantListed_.clear();
    openedAt_ = now_;
    lists_.push_back("");
}

void CardMirror::poll(double nowMs) {
    now_ = nowMs;
    std::deque<CardFrame> in;
    std::string open, copy;
    bool reopen;
    {
        std::lock_guard<std::mutex> l(mutex_);
        in.swap(in_);
        want_ = askedWant_;
        busy_ = askedBusy_;
        copy = askedCopy_;
        open = openDir_;
        reopen = std::exchange(reopen_, false);
    }
    if (copy != localCopy_) indexLocal(copy);
    if (reopen) openNow(open);
    if (dir_.empty()) return;
    for (const CardFrame& f : in) handle(f);
    for (auto it = leaving_.begin(); it != leaving_.end();) {
        if (now_ < it->second) { ++it; continue; }
        drop(it->first);
        it = leaving_.erase(it);
    }

    if (now_ - roomAt_ >= kRoomMs) {
        roomAt_ = now_;
        std::error_code ec;
        const auto room = fs::space(fs::u8path(dir_), ec);
        full_ = !ec && room.available < kLeaveFree;
    }
    double patience = kSilentMs;
    for (const auto& [id, r] : out_)
        if (r.message == CardMessage::Check) patience = std::max(patience, kSilentMs + r.file->info.size / kCheckBytesPerMs);
    if (!out_.empty() && now_ - heardAt_ > patience) {
        /* Lost on the way, or the CrossPad had no room for the question. */
        for (const auto& [id, r] : out_) if (r.message == CardMessage::List) lists_.push_front(r.folder);
        out_.clear();
        for (const auto& f : std::vector(fetching_)) again(f);
    }
    const auto lists = std::count_if(out_.begin(), out_.end(), [](const auto& r) { return r.second.message == CardMessage::List; });
    /* What the screen shows before the whole card, which takes seconds: that waits a moment to hear what it is.
     * Later, what the list did not have: a song just made is a folder with nothing in it. */
    for (auto w = want_.rbegin(); w != want_.rend(); ++w) {
        bool known = false;
        if (listed_) each(card_, *w, [&](const auto&) { known = true; });
        if (known) continue;
        if (wantListed_.insert(*w).second) lists_.push_front(*w);
    }
    const bool hold = !lists_.empty() && lists_.front().empty() && !listed_ && want_.empty() && now_ - openedAt_ < kWantMs;
    if (!lists && !lists_.empty() && !hold) {
        const std::string folder = lists_.front();
        lists_.pop_front();
        page_.clear();
        pageSongs_.clear();
        askList(folder);
    }
    size_t parts = out_.size() - (size_t)std::count_if(out_.begin(), out_.end(), [](const auto& r) { return r.second.message == CardMessage::List; });
    for (; parts < kOut; ++parts) {
        /* The rest of a file under way, unless one not begun is more urgent. */
        std::shared_ptr<Fetch> more;
        Rank best = None;
        for (const auto& f : fetching_)
            if (!f->checking && f->asked < f->info.size)
                if (const Rank r = rank(f->path); r < best && !(busy_ && r == Large)) { more = f; best = r; }
        const auto next = pick();
        if (next.first < best && fetching_.size() < kFetching) start(next.second);
        else if (more) askPart(more);
        else break;
    }
    publish();
}

} // namespace twin
