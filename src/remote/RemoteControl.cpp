/**
 * @file RemoteControl.cpp
 * @brief The control port: the TCP server and the way of a command onto the
 *        LVGL thread. The commands are in Verbs*.cpp.
 */

#include "RemoteControl.hpp"
#include "RemoteCursor.hpp"
#include "Verbs.hpp"
#include "pc_stubs/GuiThread.hpp"

#include "lvgl/src/drivers/sdl/lv_sdl_window.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

// Winsock for TCP server
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
   typedef SOCKET socket_t;
#  define CLOSE_SOCKET closesocket
#  define SOCKET_INVALID INVALID_SOCKET
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <unistd.h>
   typedef int socket_t;
#  define CLOSE_SOCKET close
#  define SOCKET_INVALID (-1)
#endif

lv_display_t* remote::s_disp = nullptr;

using remote::Verb;

/* ── State ───────────────────────────────────────────────────────────── */

/* 19840 unless CROSSPAD_REMOTE_PORT says otherwise: two simulators -- a test
 * run beside the one somebody is playing -- cannot share a port, and the
 * second one used to come up with no control port at all and say so only in
 * its log. */
static uint16_t remote_port() {
    const char* v = getenv("CROSSPAD_REMOTE_PORT");
    const long p = v ? strtol(v, nullptr, 10) : 0;
    return (p > 0 && p < 65536) ? (uint16_t)p : (uint16_t)19840;
}
static const uint16_t PORT = remote_port();

static std::thread s_serverThread;
static std::atomic<bool> s_running{false};
static socket_t s_listenSocket = SOCKET_INVALID;

/* Commands are read on a client's thread and executed on the LVGL thread.
 * Each carries its own reply slot, signalled through its condition variable.
 * A client that gave up leaves a request the LVGL thread skips, so a late
 * reply is never taken for the next command's. */
struct Request {
    const Verb* verb;
    JsonDocument json;
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool abandoned = false;
    std::string response;
};

static std::mutex s_queueMutex;
static std::queue<std::shared_ptr<Request>> s_commandQueue;

static std::atomic<int> s_clients{0};

/* ── Commands ────────────────────────────────────────────────────────── */

static std::string error_reply(const std::string& why) {
    JsonDocument doc;
    doc["ok"] = false;
    doc["error"] = why;
    return doc.as<std::string>();
}

static const Verb* find_verb(const std::string& name) {
    static const Verb kPing = {"ping", [](const remote::Args&, remote::Reply& r) { r["cmd"] = "ping"; }, true};
    if (name == kPing.name) return &kPing;
    for (const remote::Verbs& verbs : {remote::uiVerbs(), remote::engineVerbs()})
        for (size_t i = 0; i < verbs.count; ++i)
            if (name == verbs.list[i].name) return &verbs.list[i];
    return nullptr;
}

static std::string run_verb(const Verb& verb, const JsonDocument& request) {
    JsonDocument doc;
    remote::Reply reply{doc.to<JsonObject>(), {}};
    reply["ok"] = true;
    try {
        verb.run(remote::Args(request.as<JsonObjectConst>()), reply);
    } catch (const remote::Refused& why) {
        return error_reply(why.what());
    } catch (const std::exception& e) {
        return error_reply(std::string("exception: ") + e.what());
    }
    return reply.raw.empty() ? doc.as<std::string>() : std::move(reply.raw);
}

/* ── TCP server ──────────────────────────────────────────────────────── */

static constexpr size_t MAX_LINE_BYTES   = 1u << 20;   // a request is a line of JSON, never megabytes
static constexpr int    MAX_CLIENTS      = 8;
static constexpr int    COMMAND_WAIT_MS  = 10000;      // LVGL thread has this long to answer
static constexpr int    SEND_TIMEOUT_MS  = 10000;      // a reader that stalls longer is dropped
static constexpr int    IDLE_LIMIT_MS    = 10 * 60 * 1000;

static void set_socket_timeout(socket_t s, int optname, int ms) {
#ifdef _WIN32
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, optname, (const char*)&t, sizeof(t));
#else
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, optname, (const char*)&tv, sizeof(tv));
#endif
}

/// The call was interrupted by a signal and should simply be made again.
static bool interrupted() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

/// SO_RCVTIMEO / SO_SNDTIMEO ran out.
static bool timed_out() {
#ifdef _WIN32
    return WSAGetLastError() == WSAETIMEDOUT;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

/// Whole buffer or false: send() may take part of it (a base64 screenshot is
/// hundreds of kB), and a dead peer must neither raise SIGPIPE nor hold the
/// thread past SEND_TIMEOUT_MS.
static bool send_all(socket_t s, const std::string& data) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    size_t off = 0;
    while (off < data.size()) {
        const int n = (int)send(s, data.data() + off, (int)(data.size() - off), flags);
        if (n < 0 && interrupted()) continue;
        if (n <= 0) return false;   // a peer gone, or stalled past SO_SNDTIMEO
        off += (size_t)n;
    }
    return true;
}

static std::string run_on_lvgl_thread(const Verb& verb, JsonDocument&& request) {
    auto req = std::make_shared<Request>();
    req->verb = &verb;
    req->json = std::move(request);
    {
        std::lock_guard<std::mutex> qlock(s_queueMutex);
        s_commandQueue.push(req);
    }
    pc_gui::wake();
    std::unique_lock<std::mutex> lock(req->mutex);
    req->cv.wait_for(lock, std::chrono::milliseconds(COMMAND_WAIT_MS),
                     [&] { return req->done || !s_running; });
    if (req->done) return req->response;
    req->abandoned = true;
    return error_reply(s_running ? "timeout" : "stopping");
}

static std::string answer(const std::string& line) {
    JsonDocument request;
    if (deserializeJson(request, line) || !request["cmd"].is<const char*>())
        return error_reply("malformed request: expected one JSON object with a cmd per line");
    const std::string cmd = request["cmd"];
    const Verb* verb = find_verb(cmd);
    if (!verb) return error_reply("unknown command: " + cmd);
    return verb->beside ? run_verb(*verb, request) : run_on_lvgl_thread(*verb, std::move(request));
}

static void handle_client(socket_t client) {
    // A short receive timeout lets the thread see s_running; a client silent
    // for IDLE_LIMIT_MS is dropped so idle sockets do not pile up.
    set_socket_timeout(client, SO_RCVTIMEO, 1000);
    set_socket_timeout(client, SO_SNDTIMEO, SEND_TIMEOUT_MS);

    std::string buffer;
    char chunk[4096];
    int idleMs = 0;

    while (s_running) {
        const int n = (int)recv(client, chunk, sizeof(chunk), 0);
        if (n == 0) break;
        if (n < 0) {
            if (interrupted()) continue;
            if (timed_out() && (idleMs += 1000) < IDLE_LIMIT_MS) continue;
            break;
        }
        idleMs = 0;
        buffer.append(chunk, (size_t)n);

        size_t pos;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            // A web page can POST to this port, and its body is no command.
            if (line[0] != '{' && line.find(" HTTP/1.") != std::string::npos) {
                CLOSE_SOCKET(client);
                s_clients--;
                return;
            }
            if (!send_all(client, answer(line) + "\n")) { CLOSE_SOCKET(client); s_clients--; return; }
        }

        if (buffer.size() > MAX_LINE_BYTES) {
            send_all(client, error_reply("request line longer than 1 MiB") + "\n");
            break;
        }
    }

    CLOSE_SOCKET(client);
    s_clients--;
}

static void accept_loop() {
    while (s_running) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(s_listenSocket, &readfds);
        struct timeval tv = {1, 0};   // wake once a second to see s_running

        const int sel = select((int)s_listenSocket + 1, &readfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

#ifdef SOCK_CLOEXEC
        socket_t client = accept4(s_listenSocket, nullptr, nullptr, SOCK_CLOEXEC);
#else
        socket_t client = accept(s_listenSocket, nullptr, nullptr);
#endif
        if (client == SOCKET_INVALID) continue;

        // One thread per client: a connection that sits idle or reads slowly
        // never keeps another one (or the LVGL thread) waiting.
        if (s_clients.load() >= MAX_CLIENTS) {
            send_all(client, error_reply("too many control connections") + "\n");
            CLOSE_SOCKET(client);
            continue;
        }
        s_clients++;
        std::thread(handle_client, client).detach();
    }
}

/* ── Public API ──────────────────────────────────────────────────────── */

namespace remote {

bool start(lv_display_t* disp) {
    s_disp = disp;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[Remote] WSAStartup failed\n");
        return false;
    }
#endif

    // Bind here, not in the thread: the caller learns at once whether it has
    // a control port.
#ifdef SOCK_CLOEXEC
    // Not into a child: the updater's script and the app it restarts
    // inherited the bound port, and the new simulator could not bind it.
    s_listenSocket = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#else
    s_listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    bool ok = s_listenSocket != SOCKET_INVALID;
    if (ok) {
#ifndef _WIN32
        /* To rebind a port in TIME_WAIT. On Windows the same option lets two
         * programs listen on it at once, and the busy port goes unnoticed. */
        int reuse = 1;
        setsockopt(s_listenSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
#endif

        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // localhost only
        addr.sin_port = htons(PORT);
        ok = bind(s_listenSocket, (struct sockaddr*)&addr, sizeof(addr)) == 0 &&
             listen(s_listenSocket, 8) == 0;
    }
    if (!ok) {
        const char* why = strerror(errno);
        fprintf(stderr, "[Remote] !!! NO CONTROL PORT: cannot listen on 127.0.0.1:%d (%s). "
                        "Another simulator owns it? Set CROSSPAD_REMOTE_PORT. "
                        "This instance cannot be driven.\n", PORT, why);
        printf("[Remote] !!! NO CONTROL PORT on %d (%s)\n", PORT, why);
        if (s_listenSocket != SOCKET_INVALID) CLOSE_SOCKET(s_listenSocket);
        s_listenSocket = SOCKET_INVALID;
        const std::string title = "CrossPad - NO CONTROL PORT (" + std::to_string(PORT) + " busy)";
        lv_sdl_window_set_title(disp, title.c_str());
        return false;
    }

    cursor_init(disp);
    s_running = true;
    s_serverThread = std::thread(accept_loop);
    printf("[Remote] Listening on 127.0.0.1:%d\n", PORT);
    return true;
}

void stop() {
    s_running = false;
    // A client waiting on a queued command answers "stopping" now, not after
    // the full COMMAND_WAIT_MS.
    {
        std::lock_guard<std::mutex> qlock(s_queueMutex);
        while (!s_commandQueue.empty()) {
            auto req = std::move(s_commandQueue.front());
            s_commandQueue.pop();
            { std::lock_guard<std::mutex> lock(req->mutex); }
            req->cv.notify_all();
        }
    }
    if (s_serverThread.joinable()) {
        s_serverThread.join();
    }
    if (s_listenSocket != SOCKET_INVALID) {
        CLOSE_SOCKET(s_listenSocket);
        s_listenSocket = SOCKET_INVALID;
    }
    // client threads see s_running within a second (receive timeout)
    for (int i = 0; i < 300 && s_clients.load() > 0; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    printf("[Remote] Control server stopped\n");
}

void process_pending() {
    pollShot();
    // One request at a time, the queue unlocked while it runs, and a bounded
    // batch per call: a client flooding commands must not hold the LVGL task
    // out of lv_timer_handler.
    for (int handled = 0; handled < 16; handled++) {
        std::shared_ptr<Request> req;
        {
            std::lock_guard<std::mutex> lock(s_queueMutex);
            if (s_commandQueue.empty()) return;
            req = std::move(s_commandQueue.front());
            s_commandQueue.pop();
        }

        {
            std::lock_guard<std::mutex> lock(req->mutex);
            if (req->abandoned) continue;   // the client already got "timeout"
        }

        std::string response = run_verb(*req->verb, req->json);
        {
            std::lock_guard<std::mutex> lock(req->mutex);
            req->response = std::move(response);
            req->done = true;
        }
        req->cv.notify_all();
    }
}

} // namespace remote
