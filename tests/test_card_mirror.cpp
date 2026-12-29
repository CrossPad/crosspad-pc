// The computer's copy of a CrossPad's card (src/twin/CardMirror), against core's own CardServer.
#include <catch2/catch_all.hpp>

#include "crosspad/live/CardServer.hpp"
#include "twin/CardMirror.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace fs = std::filesystem;
using namespace crosspad::live;

namespace {

struct Folder {
    fs::path root = fs::temp_directory_path() / ("mirror_" + std::to_string(std::random_device{}()));
    Folder() { fs::create_directories(root); }
    ~Folder() { std::error_code ec; fs::remove_all(root, ec); }
    std::string at(const std::string& p) const { return root.string() + p; }
    void put(const std::string& p, const std::string& text) const
    {
        fs::create_directories(fs::path(at(p)).parent_path());
        std::ofstream(at(p), std::ios::binary) << text;
    }
    std::string get(const std::string& p) const
    {
        std::ifstream f(at(p), std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }
    bool has(const std::string& p) const { return fs::exists(at(p)); }
};

std::string noise(size_t n, unsigned seed)
{
    std::mt19937 rnd(seed);
    std::string s(n, 0);
    for (char& c : s) c = (char)rnd();
    return s;
}

/// A CrossPad with a card, a computer with its copy, and the cable: all of one thread.
struct Rig {
    static Rig*& self() { static Rig* r = nullptr; return r; }
    Folder card, copy;
    CardServer server;
    twin::CardMirror mirror;
    double now = 0;
    std::vector<std::string> asked;          ///< the files, in the order asked for
    size_t frames = 0, loseEvery = 0;
    Rig() : server(card.root.string().c_str(), [] { self()->cable(); }),
            mirror([this](const uint8_t* d, size_t n) { question(d, n); }) { self() = this; REQUIRE(server.start()); }
    void question(const uint8_t* d, size_t n)
    {
        CardFrame f;
        REQUIRE(parseCard(d, n, f));
        std::string path;
        uint32_t from, length;
        if (f.message == CardMessage::Get && decodeGet(f.payload, f.size, from, length, path) && !from) asked.push_back(path);
        if (f.message == CardMessage::Check && decodePath(f.payload, f.size, path)) asked.push_back("? " + path);
        server.onFrame(d, n);
    }
    void cable()
    {
        uint8_t b[kCardFrame];
        while (const size_t n = server.next(b))
            if (!loseEvery || ++frames % loseEvery) mirror.onFrame(b, n);
    }
    void run(int turns = 60)
    {
        for (int i = 0; i < turns; ++i) {
            now += 10;
            mirror.poll(now);
            while (server.work()) {}
            cable();
        }
        mirror.poll(now);
    }
    void open() { mirror.open(copy.at("/a")); }
    bool same(const std::string& p) const { return copy.has("/a" + p) && copy.get("/a" + p) == card.get(p); }
    bool told(const std::string& p, bool removed = false)
    {
        const auto c = mirror.take();
        return std::any_of(c.begin(), c.end(), [&](const auto& x) { return x.path == p && x.removed == removed && !x.same; });
    }
};

} // namespace

TEST_CASE("CardMirror: a card comes over, what the screen shows first", "[twin]")
{
    Rig r;
    for (int i = 0; i < 20; ++i) r.card.put("/crosspad/kits/k" + std::to_string(i) + "/kit.json", "{" + std::to_string(i) + "}");
    r.card.put("/crosspad/kits/k7/a.wav", noise(300000, 1));
    r.card.put("/crosspad/kits/k1/a.wav", noise(200000, 2));
    r.card.put("/SONGS/Żółw/song.json", "{}");
    r.card.put("/SONGS/Żółw/clips/empty.wav", "");
    r.card.put("/crosspad/firmware/x/CrossPad.bin", "no");
    r.mirror.want({"/crosspad/kits/k7"});
    r.open();
    r.run(1);
    CHECK_FALSE(r.mirror.here("/crosspad/kits/k7"));
    r.run(200);
    const auto s = r.mirror.status();
    CHECK(s.listed);
    CHECK(s.missing == 0);
    CHECK(s.files == 24);
    CHECK(s.wanted == 2);
    CHECK(r.mirror.here("/crosspad/kits/k7"));
    CHECK(r.same("/crosspad/kits/k7/a.wav"));
    CHECK(r.same("/crosspad/kits/k1/a.wav"));
    CHECK(r.same("/SONGS/Żółw/song.json"));
    CHECK(r.copy.has("/a/SONGS/Żółw/clips/empty.wav"));
    CHECK_FALSE(r.copy.has("/a/crosspad/firmware"));
    REQUIRE(r.asked.size() == 24);
    CHECK(r.asked[0] == "/crosspad/kits/k7/kit.json");
    CHECK(r.asked[1] == "/crosspad/kits/k7/a.wav");
    CHECK(r.asked.back() == "/crosspad/kits/k1/a.wav");
    CHECK(r.told("/crosspad/kits/k3/kit.json"));

    SECTION("nothing is fetched again") {
        r.asked.clear();
        r.open();
        r.run();
        CHECK(r.mirror.status().missing == 0);
        CHECK(r.asked.empty());
    }
    SECTION("what changed while nobody looked is") {
        r.card.put("/crosspad/kits/k7/kit.json", "{77}");
        r.card.put("/crosspad/kits/new/kit.json", "{}");
        fs::remove_all(r.card.at("/crosspad/kits/k1"));
        r.asked.clear();
        r.open();
        r.run();
        CHECK(r.asked.size() == 2);
        CHECK(r.same("/crosspad/kits/k7/kit.json"));
        CHECK(r.same("/crosspad/kits/new/kit.json"));
        CHECK_FALSE(r.copy.has("/a/crosspad/kits/k1/a.wav"));
        CHECK_FALSE(r.copy.has("/a/crosspad/kits/k1/kit.json"));
        CHECK(r.told("/crosspad/kits/k1/a.wav", true));
    }
    SECTION("a file written, one replaced, folders gone and renamed") {
        r.card.put("/crosspad/kits/new/a.wav", noise(100000, 3));
        r.server.written(r.card.at("/crosspad/kits/new/a.wav").c_str(), 100000);
        r.card.put("/crosspad/kits/new/kit.json", "{new}");
        r.server.written(r.card.at("/crosspad/kits/new/kit.json").c_str(), 5);
        r.asked.clear();
        r.run();
        CHECK(r.asked == std::vector<std::string>{"/crosspad/kits/new/kit.json", "/crosspad/kits/new/a.wav"});
        CHECK(r.same("/crosspad/kits/new/a.wav"));
        CHECK(r.told("/crosspad/kits/new/kit.json"));

        // The same again: fetched, and nothing said.
        r.server.written(r.card.at("/crosspad/kits/new/kit.json").c_str(), 5);
        r.run();
        CHECK_FALSE(r.told("/crosspad/kits/new/kit.json"));

        fs::rename(r.card.at("/crosspad/kits/new"), r.card.at("/crosspad/kits/named"));
        r.server.removed(r.card.at("/crosspad/kits/new").c_str());
        r.server.folderCame(r.card.at("/crosspad/kits/named").c_str());
        r.run(100);
        CHECK(r.same("/crosspad/kits/named/a.wav"));
        CHECK_FALSE(r.copy.has("/a/crosspad/kits/new"));
    }
    SECTION("a file replaced the FAT way is never away") {
        const std::string kit = "/crosspad/kits/k1/kit.json", wav = "/crosspad/kits/k1/a.wav";
        r.card.put(kit, "{\"other\":1}");
        r.server.removed(r.card.at(kit).c_str());
        r.run(3);
        CHECK(r.copy.has("/a" + kit));
        r.server.written(r.card.at(kit).c_str(), 11);
        r.run(100);
        CHECK(r.same(kit));
        CHECK_FALSE(r.told(kit, true));

        // A folder that went and came back with something else holds only that.
        fs::remove_all(r.card.at("/crosspad/kits/k1"));
        r.server.removed(r.card.at("/crosspad/kits/k1").c_str());
        r.card.put(kit, "{}");
        r.server.written(r.card.at(kit).c_str(), 2);
        r.run(100);
        CHECK(r.same(kit));
        CHECK_FALSE(r.copy.has("/a" + wav));
    }
    SECTION("more than can be told: listed anew") {
        for (int i = 0; i < 100; ++i) {
            const std::string p = "/SONGS/many/" + std::to_string(i);
            r.card.put(p, "x");
            r.server.written(r.card.at(p).c_str(), 1);
        }
        r.run();
        CHECK(r.mirror.status().files == 124);
        CHECK(r.same("/SONGS/many/0"));
        CHECK(r.same("/SONGS/many/99"));
    }
}

TEST_CASE("CardMirror: a song that has no file yet is a song too", "[twin]")
{
    Rig r;
    fs::create_directories(r.card.at("/SONGS/Song 1/clips"));
    r.card.put("/SONGS/Song 2/song.json", "{}");
    r.open();
    r.run();
    CHECK(r.copy.has("/a/SONGS/Song 1"));
    CHECK(r.told("/SONGS/Song 1"));
    CHECK(r.mirror.status().files == 1);
    // Gone while nobody looked, both.
    fs::remove_all(r.card.at("/SONGS"));
    fs::create_directories(r.card.at("/SONGS/Song 3"));
    r.open();
    r.run();
    CHECK_FALSE(r.copy.has("/a/SONGS/Song 1"));
    CHECK_FALSE(r.copy.has("/a/SONGS/Song 2"));
    CHECK(r.copy.has("/a/SONGS/Song 3"));
    // One made now, and opened.
    fs::create_directories(r.card.at("/SONGS/Song 4"));
    r.mirror.want({"/SONGS/Song 4"});
    r.run(10);
    CHECK(r.copy.has("/a/SONGS/Song 4"));
}

TEST_CASE("CardMirror: samples wait while the CrossPad plays, unless they are looked at", "[twin]")
{
    Rig r;
    r.card.put("/crosspad/kits/a/a.wav", noise(100000, 1));
    r.card.put("/crosspad/kits/b/b.wav", noise(100000, 2));
    r.mirror.setBusy(true);
    r.mirror.want({"/crosspad/kits/b"});
    r.open();
    r.run();
    CHECK(r.same("/crosspad/kits/b/b.wav"));
    CHECK_FALSE(r.copy.has("/a/crosspad/kits/a/a.wav"));
    r.mirror.setBusy(false);
    r.run();
    CHECK(r.same("/crosspad/kits/a/a.wav"));
}

TEST_CASE("CardMirror: a sample that is on this computer is not sent", "[twin]")
{
    Rig r;
    Folder desk;
    const std::string a = noise(500000, 1), b = noise(400000, 2);
    r.card.put("/crosspad/kits/a - b/a.wav", a);
    r.card.put("/crosspad/kits/a - b/b.wav", b);
    desk.put("/a_-_b/a.wav", a);
    desk.put("/a_-_b/b.wav", noise(400000, 3));          // the same length, another sound
    r.mirror.setLocalCopy(desk.root.string());
    r.open();
    r.run();
    CHECK(r.same("/crosspad/kits/a - b/a.wav"));
    CHECK(r.same("/crosspad/kits/a - b/b.wav"));
    CHECK(r.mirror.status().foundHere == 1);
    CHECK(r.mirror.status().bytes == b.size());
}

TEST_CASE("CardMirror: a cable that loses frames", "[twin]")
{
    Rig r;
    for (int i = 0; i < 30; ++i) r.card.put("/crosspad/kits/k" + std::to_string(i) + "/kit.json", noise(900, (unsigned)i));
    r.card.put("/crosspad/kits/k0/a.wav", noise(300000, 1));
    r.loseEvery = 701;                              // a part of a file is 318 frames
    r.open();
    r.run(6000);
    r.loseEvery = 0;
    CHECK(r.same("/crosspad/kits/k0/a.wav"));
    int here = 0;
    for (int i = 0; i < 30; ++i) here += r.same("/crosspad/kits/k" + std::to_string(i) + "/kit.json");
    CHECK(here == 30);
}

TEST_CASE("CardMirror: a folder of somebody's is left alone", "[twin]")
{
    Rig r;
    r.card.put("/crosspad/kits/a/kit.json", "{}");
    r.copy.put("/a/crosspad/kits/mine/kit.json", "mine");
    r.open();
    r.run();
    CHECK(r.asked.empty());
    CHECK(r.copy.get("/a/crosspad/kits/mine/kit.json") == "mine");
    CHECK_FALSE(r.copy.has("/a/crosspad/kits/a"));
}

TEST_CASE("CardMirror: rubbish writes nothing outside the copy", "[twin]")
{
    Rig r;
    r.card.put("/SONGS/a/song.json", "{}");
    r.open();
    r.run();
    std::mt19937 rnd(5);
    for (int i = 0; i < 20000; ++i) {
        uint8_t p[kCardPayload], b[kCardFrame];
        size_t n = rnd() % kCardPayload;
        for (size_t k = 0; k < n; ++k) p[k] = (uint8_t)rnd();
        const auto m = (CardMessage)(0x11 + rnd() % 4);
        if (m == CardMessage::Changed && rnd() % 2) {
            static const char* const paths[] = {"/SONGS/../x", "/SONGS/a", "/etc/passwd", "/crosspad/x.wav", "/SONGS/b/c.json"};
            n = encodeChange(p, (CardChange)(rnd() % 4), rnd(), paths[rnd() % 5]);
        }
        r.mirror.onFrame(b, cardFrame(b, m, rnd() % 40, p, n));
        if (i % 50 == 0) r.run(1);
    }
    r.run(100);
    size_t outside = 0;
    for (const auto& e : fs::directory_iterator(r.copy.root)) outside += e.path().filename() != "a";
    CHECK(outside == 0);
}
