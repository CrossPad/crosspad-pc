/**
 * @file Coprocess.cpp
 * @brief See Coprocess.hpp: POSIX pipes on pc_proc, Windows pipes and a job.
 */
#include "runtime/Coprocess.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "pc_stubs/PcExePath.hpp"
#else
#include "pc_stubs/PcSubprocess.hpp"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <mutex>
#include <thread>
#include <unistd.h>
#endif

namespace pc_apps {

#ifndef _WIN32

struct Coprocess::Os {
    pid_t pid = -1;
    int in = -1, out = -1;
    std::mutex lock;        // over pid: no kill() of a pid already reaped
};

std::unique_ptr<Coprocess> Coprocess::start(const std::vector<std::string>& argv, const std::string& dir,
                                            const std::vector<std::string>& env)
{
    int in[2], out[2];
    if (!pc_proc::cloexecPipe(in)) return nullptr;
    if (!pc_proc::cloexecPipe(out)) {
        close(in[0]);
        close(in[1]);
        return nullptr;
    }
    fcntl(in[1], F_SETFL, O_NONBLOCK);
    pc_proc::Options opt;
    opt.setEnv = env;
    auto os = std::make_unique<Os>();
    os->in = in[1];
    os->out = out[0];
    os->pid = pc_proc::spawnOn(in[0], out[1], argv, dir, opt);
    close(in[0]);
    close(out[1]);
    const bool started = os->pid > 0;
    std::unique_ptr<Coprocess> child(new Coprocess(std::move(os)));
    return started ? std::move(child) : nullptr;
}

Coprocess::~Coprocess()
{
    closeInput();
    close(os_->out);
}

size_t Coprocess::read(char* buf, size_t size)
{
    for (;;) {
        const ssize_t n = ::read(os_->out, buf, size);
        if (n >= 0) return static_cast<size_t>(n);
        if (errno != EINTR) return 0;
    }
}

size_t Coprocess::write(const char* data, size_t size)
{
    if (os_->in < 0) return size;
    const ssize_t n = ::write(os_->in, data, size);
    if (n >= 0) return static_cast<size_t>(n);
    return errno == EAGAIN || errno == EINTR ? 0 : size;   // else nobody reads any more
}

void Coprocess::closeInput()
{
    if (os_->in >= 0) close(os_->in);
    os_->in = -1;
}

void Coprocess::kill()
{
    std::lock_guard<std::mutex> l(os_->lock);
    if (os_->pid > 0) ::kill(-os_->pid, SIGKILL);
}

int Coprocess::wait()
{
    for (;;) {
        {
            std::lock_guard<std::mutex> l(os_->lock);
            int code = -1;
            if (pc_proc::reap(os_->pid, false, code)) {
                os_->pid = -1;
                return code;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

#else

struct Coprocess::Os {
    HANDLE process = nullptr, job = nullptr, in = nullptr, out = nullptr;
};

namespace {

std::wstring wide(const std::string& s)
{
    std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

/// One argument the way CommandLineToArgvW() takes it apart again.
std::wstring quoted(const std::wstring& arg)
{
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'"') out.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    return out.append(slashes, L'\\') + L"\"";
}

/// This process's environment with @p add over it, as CreateProcessW() takes it.
std::wstring environmentWith(const std::vector<std::string>& add)
{
    std::wstring block;
    std::vector<std::wstring> own;
    for (const auto& e : add) own.push_back(wide(e));
    wchar_t* env = GetEnvironmentStringsW();
    for (const wchar_t* e = env; *e; e += wcslen(e) + 1) {
        bool replaced = false;
        for (const auto& o : own) replaced = replaced || _wcsnicmp(e, o.c_str(), o.find(L'=') + 1) == 0;
        if (!replaced) block.append(e).push_back(L'\0');
    }
    FreeEnvironmentStringsW(env);
    for (const auto& o : own) block.append(o).push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

} // namespace

std::unique_ptr<Coprocess> Coprocess::start(const std::vector<std::string>& argv, const std::string& dir,
                                            const std::vector<std::string>& env)
{
    const std::wstring program = argv.empty() ? std::wstring() : pc_find_program(wide(argv[0]));
    if (program.empty()) return nullptr;
    auto os = std::make_unique<Os>();
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE childIn = nullptr, childOut = nullptr;
    if (!CreatePipe(&childIn, &os->in, &inherit, 1 << 16)) return nullptr;
    if (!CreatePipe(&os->out, &childOut, &inherit, 1 << 16)) {
        CloseHandle(childIn);
        CloseHandle(os->in);
        return nullptr;
    }
    SetHandleInformation(os->in, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(os->out, HANDLE_FLAG_INHERIT, 0);
    DWORD noWait = PIPE_READMODE_BYTE | PIPE_NOWAIT;
    SetNamedPipeHandleState(os->in, &noWait, nullptr, nullptr);

    std::wstring cmd;
    for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quoted(wide(a));
    std::wstring block = environmentWith(env);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = childIn;
    si.hStdOutput = si.hStdError = childOut;
    PROCESS_INFORMATION pi{};
    // Suspended until it is in the job: what it starts is in there too.
    const BOOL started = CreateProcessW(program.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                        block.data(), wide(dir).c_str(), &si, &pi);
    CloseHandle(childIn);
    CloseHandle(childOut);
    if (started) {
        os->process = pi.hProcess;
        os->job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(os->job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(os->job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
    }
    std::unique_ptr<Coprocess> child(new Coprocess(std::move(os)));
    return started ? std::move(child) : nullptr;
}

Coprocess::~Coprocess()
{
    closeInput();
    CloseHandle(os_->out);
    if (os_->process) CloseHandle(os_->process);
    if (os_->job) CloseHandle(os_->job);
}

size_t Coprocess::read(char* buf, size_t size)
{
    DWORD n = 0;
    while (ReadFile(os_->out, buf, (DWORD)size, &n, nullptr))
        if (n) return n;    // 0: the child wrote nothing, which is not the end
    return 0;
}

size_t Coprocess::write(const char* data, size_t size)
{
    DWORD n = 0;
    if (!os_->in || !WriteFile(os_->in, data, (DWORD)size, &n, nullptr)) return size;   // nobody reads any more
    return n;
}

void Coprocess::closeInput()
{
    if (os_->in) CloseHandle(os_->in);
    os_->in = nullptr;
}

void Coprocess::kill() { TerminateJobObject(os_->job, (UINT)-1); }

int Coprocess::wait()
{
    WaitForSingleObject(os_->process, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(os_->process, &code);
    return (int)code;
}

#endif

Coprocess::Coprocess(std::unique_ptr<Os> os) : os_(std::move(os)) {}

} // namespace pc_apps
