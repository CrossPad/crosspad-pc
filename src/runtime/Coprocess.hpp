/**
 * @file Coprocess.hpp
 * @brief A child process this one talks to over its standard streams.
 *
 * What it prints (stdout and stderr, one stream) comes out of read(); write()
 * goes to its stdin. Its stdin ends when this process does, however that ends,
 * and on Windows the child is killed with it.
 */
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace pc_apps {

class Coprocess {
public:
    /// Start @p argv in the directory @p dir with @p env ("NAME=value")
    /// added to the environment; nullptr when it does not start (no such
    /// program).
    static std::unique_ptr<Coprocess> start(const std::vector<std::string>& argv, const std::string& dir,
                                            const std::vector<std::string>& env);
    /// The child has ended (wait() returned) before this goes.
    ~Coprocess();

    /// Waits for output; 0 once the child has closed its end.
    size_t read(char* buf, size_t size);
    /// Never waits: how much of @p size the pipe took. One thread at a time.
    size_t write(const char* data, size_t size);
    /// The end of its stdin: a well-behaved child ends itself.
    void closeInput();
    /// End it, and what it started. Any thread.
    void kill();
    /// Waits for the end: the exit status, -1 when it was killed. Once, on
    /// the thread that reads.
    int wait();

private:
    struct Os;
    explicit Coprocess(std::unique_ptr<Os> os);
    std::unique_ptr<Os> os_;
};

} // namespace pc_apps
