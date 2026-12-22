/**
 * @file test_runtime_apps.cpp
 * @brief Runtime apps without a screen: what is in a folder, what a line
 *        means, how a picture lands on the display, how a process is talked
 *        to. test_runtime_apps.py has the rest, in a running simulator.
 */
#include <catch2/catch_test_macros.hpp>

#include "runtime/AppLink.hpp"
#include "runtime/AppPackage.hpp"
#ifdef _WIN32
#include "pc_stubs/PcExePath.hpp"
#include "runtime/Coprocess.hpp"
#endif

#include <fstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace pc_apps;

static fs::path workDir()
{
    static const fs::path dir = [] {
        const fs::path d = fs::temp_directory_path() / ("crosspad-rt-test-" + std::to_string(std::rand()) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::string pc_platform_resolve_profile_dir() { return (workDir() / "profile").string(); }

static fs::path makeApp(const std::string& folder, const std::string& manifest)
{
    const fs::path dir = workDir() / folder;
    fs::create_directories(dir / "sub");
    std::ofstream(dir / "main.py") << "pass\n";
    std::ofstream(dir / "sub" / "more.txt") << "more\n";
    std::ofstream(dir / "manifest.json") << manifest;
    return dir;
}

TEST_CASE("runtime apps: a manifest is checked", "[runtime]")
{
    const auto error = [](const char* manifest) {
        Manifest m;
        std::string e;
        readManifest(makeApp("checked", manifest), m, e);
        return e;
    };
    CHECK(error(R"({"id":"a-1_b","name":"A","entry":"main.py"})") == "");
    CHECK(error(R"({"id":"a","name":"A","type":"native","entry":"main.py","icon":"main.py"})") == "");
    CHECK(error("[1]").find("JSON object") != std::string::npos);
    CHECK(error(R"({"id":"../a","name":"A","entry":"main.py"})").find("\"id\"") == 0);
    CHECK(error(R"({"id":"A","name":"A","entry":"main.py"})").find("\"id\"") == 0);
    CHECK(error(R"({"id":"a","entry":"main.py"})").find("\"name\"") == 0);
    CHECK(error(R"({"id":"a","name":"A","type":"web","entry":"main.py"})").find("\"type\"") == 0);
    CHECK(error(R"({"id":"a","name":"A","entry":"none.py"})").find("\"entry\"") == 0);
    CHECK(error(R"({"id":"a","name":"A","entry":"../checked/main.py"})").find("\"entry\"") == 0);
    CHECK(error(R"({"id":"a","name":"A","entry":"main.py","icon":"x.png"})").find("\"icon\"") == 0);
}

TEST_CASE("runtime apps: installed whole, replaced, removed", "[runtime]")
{
    std::string error;
    const fs::path app = makeApp("app", R"({"id":"the-app","name":"A","entry":"main.py"})");
    const std::string id = installPackage(app, error);
    INFO(error);
    REQUIRE(id == "the-app");
    CHECK(fs::exists(appsDir() / "the-app" / "sub" / "more.txt"));

    fs::remove(app / "sub" / "more.txt");
    REQUIRE(installPackage(app, error) == "the-app");
    CHECK_FALSE(fs::exists(appsDir() / "the-app" / "sub" / "more.txt"));
    fs::create_directories(appsDir() / "no-app");
    auto list = listPackages();
    REQUIRE(list.size() == 2);
    CHECK(list[0].manifest.id == "no-app");
    CHECK(list[0].error == "no manifest.json");
    CHECK(list[1].error == "");
    const uint64_t stamp = list[1].stamp;
    fs::last_write_time(appsDir() / "the-app" / "main.py", fs::file_time_type::clock::now() + std::chrono::hours(1));
    CHECK(listPackages()[1].stamp != stamp);

    // What cannot be installed leaves what is there alone.
    fs::remove(app / "main.py");
    CHECK(installPackage(app, error) == "");
    CHECK(error.find("\"entry\"") == 0);
    CHECK(fs::exists(appsDir() / "the-app" / "main.py"));
    CHECK_FALSE(fs::exists(appsDir() / ".install"));

    error.clear();
    CHECK_FALSE(removePackage("..", error));
    error.clear();
    CHECK(removePackage("the-app", error));
    CHECK(listPackages().size() == 1);
    error.clear();
    CHECK_FALSE(removePackage("the-app", error));
}

/// A .zip of stored entries, any name: what a hostile archive can hold.
static void makeZip(const fs::path& to, const std::vector<std::pair<std::string, std::string>>& entries)
{
    std::string data, index;
    const auto put = [](std::string& out, uint32_t v, int bytes) {
        for (int i = 0; i < bytes; i++) out += static_cast<char>(v >> (8 * i));
    };
    for (const auto& [name, body] : entries) {
        uint32_t crc = 0xffffffffu;
        for (unsigned char c : body) {
            crc ^= c;
            for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1)));
        }
        crc = ~crc;
        // version, flags, method, time, date, crc, sizes, name and extra lengths
        std::string common;
        put(common, 20, 2); put(common, 0, 2); put(common, 0, 2); put(common, 0, 4); put(common, crc, 4);
        put(common, static_cast<uint32_t>(body.size()), 4); put(common, static_cast<uint32_t>(body.size()), 4);
        put(common, static_cast<uint32_t>(name.size()), 2); put(common, 0, 2);
        const uint32_t at = static_cast<uint32_t>(data.size());
        put(data, 0x04034b50, 4); data += common + name + body;
        put(index, 0x02014b50, 4); put(index, 20, 2); index += common;
        put(index, 0, 2); put(index, 0, 2); put(index, 0, 2); put(index, 0, 4); put(index, at, 4); index += name;
    }
    const uint32_t at = static_cast<uint32_t>(data.size()), n = static_cast<uint32_t>(entries.size());
    std::string end;
    put(end, 0x06054b50, 4); put(end, 0, 4); put(end, n, 2); put(end, n, 2);
    put(end, static_cast<uint32_t>(index.size()), 4); put(end, at, 4); put(end, 0, 2);
    std::ofstream(to, std::ios::binary) << data << index << end;
}

TEST_CASE("runtime apps: a .zip runs nothing and writes nowhere else", "[runtime]")
{
    const std::string manifest = R"({"id":"zipped","name":"Z","entry":"main.py"})";
    // Modules `python -m zipfile` imports, were the archive's folder on its path.
    const fs::path marker = workDir() / "marker";
    const std::string plant = "open(r'" + marker.generic_string() + "', 'w').close()\n";
    makeZip(workDir() / "planted.zip", {{"manifest.json", manifest}, {"main.py", "pass\n"},
                                        {"zlib.py", plant}, {"struct.py", plant}, {"zipfile.py", plant}});
    std::string error;
    const std::string id = installPackage(workDir() / "planted.zip", error);
    INFO(error);
    CHECK(id == "zipped");
    CHECK_FALSE(fs::exists(marker));

    const fs::path outside = workDir() / "absolute-evil";
    makeZip(workDir() / "evil.zip", {{"manifest.json", manifest}, {"main.py", "pass\n"}, {"../evil", "x"},
                                     {"../../evil", "x"}, {outside.generic_string(), "x"}});
    installPackage(workDir() / "evil.zip", error);
    CHECK_FALSE(fs::exists(outside));
    CHECK_FALSE(fs::exists(appsDir() / "evil"));
    CHECK_FALSE(fs::exists(appsDir().parent_path() / "evil"));
    CHECK_FALSE(fs::exists(workDir() / "evil"));
}

#ifdef _WIN32
TEST_CASE("runtime apps: a program is not taken from the current folder", "[runtime]")
{
    const fs::path here = workDir() / "planted";
    fs::create_directories(here);
    const fs::path cmd = pc_find_program(L"cmd");
    REQUIRE(cmd.is_absolute());
    for (const char* name : {"py.exe", "crosspad-planted.exe"}) fs::copy_file(cmd, here / name);
    std::ofstream(here / "py.bat") << "@echo planted\n";
    const fs::path was = fs::current_path();
    fs::current_path(here);
    CHECK(pc_find_program(L"crosspad-planted").empty());
    CHECK(fs::path(pc_find_program(L"py")).parent_path() != here);
    CHECK_FALSE(Coprocess::start({"crosspad-planted", "/c", "exit"}, here.string(), {}));
    fs::current_path(was);
}
#endif

TEST_CASE("runtime apps: a line is a message or goes to the log", "[runtime]")
{
    CHECK(parseLine(R"({"t":"note","pad":3})").type == "note");
    CHECK(parseLine(R"({"pad":3,"t":"note"})").doc["pad"] == 3);
    for (const char* line : {"hello", "{", R"({"a":1})", R"({"t":1})"}) {
        const Message m = parseLine(line);
        CHECK(m.type == "");
        CHECK(m.log == line);
    }
    // A long one leaves its start, whole characters of it.
    std::string text = "x";
    while (text.size() < 1000) text += "\xC5\xBC";
    CHECK(parseLine(text).log == text.substr(0, 399) + " ... (1001 bytes)");

    CHECK(parseLine(R"({"t":"dance"})").log.find("dance") != std::string::npos);

    const Message c = parseLine(R"({"t":"canvas","x":-1,"w":2,"h":1,"rgb565":"APgfAA=="})");
    REQUIRE(c.type == "canvas");
    CHECK(c.picture.x == -1);
    CHECK(c.picture.pixels == std::vector<uint16_t>{0xF800, 0x001F});
    // A pad's disc on a 1920x1080 display is over 64 kB of base64; "t" may be last.
    const Message big = parseLine(R"({"w":300,"h":300,"rgb565":")" + std::string(240000, '/') + R"(","t":"canvas"})");
    REQUIRE(big.type == "canvas");
    CHECK(big.picture.pixels == std::vector<uint16_t>(90000, 0xFFFF));

    for (const char* bad : {R"({"t":"canvas","w":2,"h":1,"rgb565":"APgf"})", R"({"t":"canvas","w":2,"h":1})",
                            R"({"t":"canvas","w":0,"h":1,"rgb565":""})", R"({"t":"canvas","w":2,"h":1,"rgb565":"AP!fAA=="})",
                            R"({"t":"canvas","w":99999,"h":99999,"rgb565":""})"}) {
        CHECK(parseLine(bad).type == "");
        CHECK(parseLine(bad).log.find("[crosspad] canvas") == 0);
    }
}

TEST_CASE("runtime apps: a picture lands on the display, cut and scaled", "[runtime]")
{
    Picture p;
    p.x = 1; p.y = 1; p.w = 2; p.h = 2;
    p.pixels = {1, 2, 3, 4};
    std::vector<uint16_t> d(5 * 4);

    Picture r = blit(d.data(), 5, 4, 4, p, 4, 4);       // pixel for pixel, a stride of 5
    CHECK((r.x == 1 && r.y == 1 && r.w == 2 && r.h == 2));
    CHECK(d == std::vector<uint16_t>{0,0,0,0,0, 0,1,2,0,0, 0,3,4,0,0, 0,0,0,0,0});

    p.x = -1; p.y = 3;                                  // two sides cut
    d.assign(d.size(), 0);
    r = blit(d.data(), 5, 4, 4, p, 4, 4);
    CHECK((r.x == 0 && r.y == 3 && r.w == 1 && r.h == 1));
    CHECK(d[15] == 2);
    p.x = 4;
    CHECK(blit(d.data(), 5, 4, 4, p, 4, 4).w == 0);

    p.x = 0; p.y = 0;                                   // twice as big
    d.assign(d.size(), 0);
    r = blit(d.data(), 5, 4, 4, p, 2, 2);
    CHECK((r.w == 4 && r.h == 4));
    CHECK(d == std::vector<uint16_t>{1,1,2,2,0, 1,1,2,2,0, 3,3,4,4,0, 3,3,4,4,0});

    // Pictures side by side meet at any scale: no pixel is left out.
    std::vector<uint16_t> wide(70);
    p.w = 1; p.h = 1; p.pixels = {9};
    for (p.x = 0; p.x < 32; p.x++) blit(wide.data(), 70, 70, 1, p, 32, 1);
    CHECK(wide == std::vector<uint16_t>(70, 9));
}

#ifndef _WIN32
static std::vector<Message> collect(AppLink& link, int& code)
{
    std::vector<Message> out;
    Message m;
    for (int i = 0; i < 1000 && !link.ended(code); i++) {
        link.flush();
        while (link.next(m)) out.push_back(std::move(m));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return out;
}

TEST_CASE("runtime apps: talking to a process", "[runtime]")
{
    int code = 0;
    CHECK(AppLink::start({"/no/such/program"}, "/", {}) == nullptr);

    auto link = AppLink::start({"sh", "-c", "read a; echo \"$a\"; echo $WHO >&2; pwd; printf last; exit 3"},
                               workDir().string(), {"WHO=me"});
    REQUIRE(link);
    JsonDocument hello;
    hello["t"] = "note";
    link->send(hello);
    auto got = collect(*link, code);
    REQUIRE(got.size() == 4);
    CHECK(got[0].type == "note");
    CHECK(got[1].log == "me");
    CHECK(fs::equivalent(got[2].log, workDir()));
    CHECK(got[3].log == "last");
    CHECK(code == 3);

    // More than the pipe and the queue hold, both ways, and nothing is lost.
    link = AppLink::start({"sh", "-c", "sleep 0.1; cat"}, "/", {});
    for (int i = 0; i < 3000; i++) link->send(hello);
    std::vector<Message> back;
    for (Message m; back.size() < 3000 && !link->ended(code);) {
        link->flush();
        if (link->next(m)) back.push_back(std::move(m));
    }
    CHECK(back.size() == 3000);
    link->close();                                      // the end of its stdin
    CHECK(link->waitEnded(2000));

    link = AppLink::start({"sh", "-c", "sleep 100 & sleep 100"}, "/", {});
    link->close();
    CHECK_FALSE(link->waitEnded(50));
    link->kill();
    CHECK(link->waitEnded(2000));                       // what it started has gone too
}
#endif
