#pragma once
/**
 * @file CardMirror.hpp
 * @brief The computer's copy of the card of the CrossPad being followed.
 *
 * Asks over the card channel (crosspad-core live/CardWire.hpp) what is on the
 * card, fetches what this side has not got and keeps up with what the CrossPad
 * writes. First what the screen shows (want()), then what was just written,
 * then every small file (kits, songs, waveforms), then the samples, the last
 * only while the CrossPad does not play.
 *
 * A copy carries the size and the time the CrossPad gave the file: that is how
 * it is known again next time. A sample may also be found in a folder a person
 * keeps on this computer (setLocalCopy()), by its size and CRC-32.
 *
 * poll() is for one task, which does all the work on files; everything else
 * may be called from anywhere, and never waits for that work.
 */
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "crosspad/live/CardWire.hpp"

namespace twin {

class CardMirror {
public:
    using Send = std::function<void(const uint8_t*, size_t)>;
    explicit CardMirror(Send send) : send_(std::move(send)) {}

    /// Makes the folder of a copy, or finds one made here: false for a folder that somebody else filled.
    static bool prepare(const std::string& dir);
    /// The copy is in @p dir (prepare()), and the CrossPad has just come: its card is
    /// listed. "": it has gone, or has no card.
    void open(const std::string& dir);
    /// A frame of the channel, from the port's thread.
    void onFrame(const uint8_t* d, size_t n);
    /// Folders and files the screen shows now, the most wanted first.
    void want(std::vector<std::string> paths);
    /// The CrossPad plays: samples nobody looks at wait.
    void setBusy(bool busy);
    /// A folder with the same samples; "" for none.
    void setLocalCopy(const std::string& dir);

    void poll(double nowMs);

    /// @p same: the CrossPad wrote it, and what it wrote is what was here.
    struct Change { std::string path; bool removed; bool same = false; };
    /// What has come or gone here since the last call.
    std::vector<Change> take();

    struct Status {
        bool        listed = false;        ///< the whole card's list is here
        size_t      files = 0;             ///< on the card
        size_t      missing = 0;           ///< not here yet
        size_t      wanted = 0, wantedMissing = 0;   ///< the same of what the screen shows
        std::string now;                   ///< the file being fetched
        uint64_t    bytes = 0;             ///< fetched since open()
        size_t      foundHere = 0;         ///< samples taken from the local copy
        size_t      failed = 0;            ///< that did not come, after some tries
        bool        full = false;          ///< no room on this computer for the samples
    };
    Status status() const;
    /// Whether one of the paths last given to want() is here as on the CrossPad: the file, or all of the folder.
    bool here(const std::string& path) const;

private:
    struct Info { uint32_t size = 0, modified = 0; };
    /// A file on its way.
    struct Fetch {
        std::string path;
        Info        info;                  ///< of the first part
        bool        known = false;         ///< info is the CrossPad's own word
        uint32_t    asked = 0;
        size_t      good = 0;              ///< of the bytes: their CRC was right
        int         tries = 0;             ///< of the part behind them
        std::vector<uint8_t> bytes;        ///< whole in memory: samples of a CrossPad are a few MB
        bool        checking = false;
        std::string candidate;
    };
    struct Request {
        crosspad::live::CardMessage message;
        std::shared_ptr<Fetch> file;       ///< null for a list
        std::string folder;                ///< of a list
        uint32_t offset = 0, length = 0, crc = 0;
        double   sentAt = 0;
    };

    void handle(const crosspad::live::CardFrame& f);
    void changed(const crosspad::live::CardFrame& f);
    void listed(const Request& r, bool whole);
    void songFolders(const std::string& listed);
    void finish(Fetch& f);
    void fail(const std::string& path);
    void again(const std::shared_ptr<Fetch>& f);   ///< from its last good part, unless that was tried enough
    void ask(Request r);
    void askList(const std::string& folder);
    void askPart(const std::shared_ptr<Fetch>& f);
    void start(const std::string& path);
    /// How urgent a file that is not here is: 0 the most.
    enum Rank { FreshSmall, WantedSmall, WantedLarge, FreshLarge, Rendered, Text, Small, Large, None };
    Rank rank(const std::string& path) const;
    static Rank wantedLarge(const std::string& path);
    std::pair<Rank, std::string> pick() const;     ///< of those not on their way
    bool onItsWay(const std::string& path) const;
    bool same(const std::string& path, const Info& info) const;
    void consider(const std::string& path, const Info& info);
    void drop(const std::string& path);    ///< a file or a folder gone from the card
    void leaves(const std::string& path);
    void settle(const std::string& path);
    void indexLocal(const std::string& folder);
    void openNow(const std::string& dir);
    void publish();
    std::string local(const std::string& path) const { return dir_ + path; }

    const Send send_;
    mutable std::mutex mutex_;             ///< these: what comes from other threads and goes to them
    std::deque<crosspad::live::CardFrame> in_;
    std::string openDir_, askedCopy_;
    bool     reopen_ = false, askedBusy_ = false;
    std::vector<std::string> askedWant_;
    std::vector<Change> told_;
    Status   status_;
    std::map<std::string, bool> here_;     ///< of the wanted

    // The task's own.
    std::string dir_, localCopy_;
    bool     busy_ = false, listed_ = false, full_ = false;
    double   roomAt_ = -1e9, openedAt_ = 0;
    std::set<std::string> wantListed_;     ///< of the wanted, those whose folder was asked for by itself
    std::vector<std::string> want_;
    std::map<std::string, Info> card_;     ///< every file on the card
    std::set<std::string> small_, large_;  ///< of those, not here
    std::deque<std::string> fresh_;        ///< written just now, and not here
    std::map<std::string, double> leaving_;    ///< gone from the card, till when it may come back
    std::map<std::string, int> tries_;
    std::map<unsigned, Request> out_;      ///< asked for and not answered
    std::deque<std::string> lists_;        ///< folders to list
    std::map<std::string, Info> page_;     ///< a list coming in
    std::string pageFolder_;
    std::set<std::string> pageSongs_;      ///< of it: the songs' folders. One that has no file yet is a song too
    std::vector<std::shared_ptr<Fetch>> fetching_;
    std::vector<Change> changes_;
    unsigned nextId_ = 1;
    uint64_t bytes_ = 0;
    size_t   foundHere_ = 0, failed_ = 0;
    double   now_ = 0, heardAt_ = 0;
    std::unordered_multimap<uint32_t, std::string> bySize_;
};

} // namespace twin
