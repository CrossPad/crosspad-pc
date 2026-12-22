/**
 * @file AppLink.hpp
 * @brief A running process app: its process, the messages from it and the
 *        messages to it.
 */
#pragma once

#include "runtime/AppProtocol.hpp"
#include "runtime/Coprocess.hpp"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pc_apps {

/**
 * A thread of its own reads what the app prints and takes the lines apart; the
 * owner collects them with next(). An app that prints faster than that waits
 * on its full pipe. The thread keeps the link alive until the process is gone.
 */
class AppLink {
public:
    static std::shared_ptr<AppLink> start(const std::vector<std::string>& argv, const std::string& dir,
                                          const std::vector<std::string>& env);

    /// The next message, in order; false when there is none now.
    bool next(Message& m);
    /// A message to the app, any thread, never waits. An app that does not
    /// read loses what does not fit any more.
    void send(const JsonDocument& msg);
    /// Sends the rest of what the pipe did not take at once.
    void flush();
    /// True once the process has ended and next() has given everything it
    /// printed; @p code is its exit status, -1 when it was killed.
    bool ended(int& code);
    /// Nobody listens any more: the end of its stdin, which tells it to go.
    void close();
    void kill() { child_->kill(); }
    /// Waits up to @p ms for the process to end.
    bool waitEnded(int ms);

private:
    void readLoop();
    void push(Message&& m);
    void flushLocked();

    std::unique_ptr<Coprocess> child_;
    std::mutex lock_;
    std::condition_variable changed_;
    std::deque<Message> in_;
    std::string out_;
    bool closed_ = false, ended_ = false;
    int code_ = -1;
};

} // namespace pc_apps
