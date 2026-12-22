/**
 * @file AppLink.cpp
 * @brief See AppLink.hpp.
 */
#include "runtime/AppLink.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace pc_apps {

namespace {
constexpr size_t kMaxLine = 32u << 20;      // a 4K canvas is 22 MB of base64
constexpr size_t kMaxWaiting = 64;          // messages to the owner
constexpr size_t kMaxUnread = 64u << 10;    // bytes to an app that does not read
} // namespace

std::shared_ptr<AppLink> AppLink::start(const std::vector<std::string>& argv, const std::string& dir,
                                        const std::vector<std::string>& env)
{
    auto child = Coprocess::start(argv, dir, env);
    if (!child) return nullptr;
    auto link = std::make_shared<AppLink>();
    link->child_ = std::move(child);
    std::thread([link] { link->readLoop(); }).detach();
    return link;
}

void AppLink::readLoop()
{
    std::string line;
    std::vector<char> buf(64u << 10);
    while (const size_t n = child_->read(buf.data(), buf.size())) {
        const char* p = buf.data();
        const char* const end = p + n;
        while (p < end) {
            const char* nl = std::find(p, end, '\n');
            line.append(p, nl);
            p = nl;
            if (p == end) break;
            p++;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) push(parseLine(line));
            line.clear();
        }
        if (line.size() > kMaxLine) {
            push(parseLine("[crosspad] a line over 32 MB: stopped"));
            line.clear();
            child_->kill();
        }
    }
    if (!line.empty()) push(parseLine(line));
    const int code = child_->wait();
    std::lock_guard<std::mutex> l(lock_);
    code_ = code;
    ended_ = true;
    changed_.notify_all();
}

void AppLink::push(Message&& m)
{
    std::unique_lock<std::mutex> l(lock_);
    changed_.wait(l, [this] { return closed_ || in_.size() < kMaxWaiting; });
    if (!closed_) in_.push_back(std::move(m));
}

bool AppLink::next(Message& m)
{
    std::lock_guard<std::mutex> l(lock_);
    if (in_.empty()) return false;
    m = std::move(in_.front());
    in_.pop_front();
    changed_.notify_all();
    return true;
}

void AppLink::send(const JsonDocument& msg)
{
    std::lock_guard<std::mutex> l(lock_);
    if (closed_ || out_.size() > kMaxUnread) return;
    std::string line;
    serializeJson(msg, line);
    out_ += line + "\n";
    flushLocked();
}

void AppLink::flush()
{
    std::lock_guard<std::mutex> l(lock_);
    flushLocked();
}

void AppLink::flushLocked()
{
    if (!out_.empty() && !closed_) out_.erase(0, child_->write(out_.data(), out_.size()));
}

bool AppLink::ended(int& code)
{
    std::lock_guard<std::mutex> l(lock_);
    code = code_;
    return ended_ && in_.empty();
}

void AppLink::close()
{
    std::lock_guard<std::mutex> l(lock_);
    closed_ = true;
    in_.clear();
    child_->closeInput();
    changed_.notify_all();
}

bool AppLink::waitEnded(int ms)
{
    std::unique_lock<std::mutex> l(lock_);
    return changed_.wait_for(l, std::chrono::milliseconds(ms), [this] { return ended_; });
}

} // namespace pc_apps
