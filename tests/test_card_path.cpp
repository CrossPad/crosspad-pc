// A followed CrossPad names files over a port: none outside its card's copy.

#include <catch2/catch_test_macros.hpp>

#include "../src/CardPath.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

struct Disk {
    fs::path root = fs::temp_directory_path() /
        ("crosspad-path-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string card = (root / "card").generic_u8string(), home = (root / "home").generic_u8string(),
                assets = (root / "assets").generic_u8string();
    Disk() {
        put(card + "/crosspad/kits/K/kit.json");
        put(home + "/mine.wav");
        put(assets + "/a.png");
    }
    ~Disk() { std::error_code ec; fs::remove_all(root, ec); }
    static void put(const std::string& p) {
        fs::create_directories(fs::u8path(p).parent_path());
        std::ofstream(fs::u8path(p)) << "x";
    }
    /// What an earlier run left. False where links are not allowed (Windows).
    bool link(const std::string& at) const {
        std::error_code ec;
        fs::create_directory_symlink(fs::u8path(home), fs::u8path(at), ec);
        return !ec;
    }
    std::string followed(const std::string& p) const { return card_path::followed(card, assets, p); }
};

}  // namespace

TEST_CASE("Card path: a followed card's own files", "[card_path]")
{
    Disk d;
    CHECK(d.followed("/crosspad/kits/K/kit.json") == d.card + "/crosspad/kits/K/kit.json");
    CHECK(d.followed(d.card + "/crosspad/kits/K/kit.json") == d.card + "/crosspad/kits/K/kit.json");
    CHECK(d.followed("/SONGS/not here yet/a.wav") == d.card + "/SONGS/not here yet/a.wav");
    CHECK(d.followed("/") == d.card + "/");
    CHECK(d.followed("/crosspad/kits/../kits/K") == d.card + "/crosspad/kits/../kits/K");
    CHECK(d.followed(d.assets + "/a.png") == d.assets + "/a.png");
}

TEST_CASE("Card path: nothing else of the computer's", "[card_path]")
{
    Disk d;
    CHECK(d.followed("/../home/mine.wav").empty());
    CHECK(d.followed(d.card + "/../home/mine.wav").empty());
    CHECK(d.followed(d.card + "-other/mine.wav").empty());
    CHECK(d.followed(d.assets + "/../home/mine.wav").empty());
    CHECK(d.followed("../home/mine.wav").empty());
    CHECK(d.followed("").empty());
    CHECK(card_path::followed("", d.assets, d.home + "/mine.wav").empty());   // no card
    CHECK(card_path::followed("", d.assets, d.assets + "/a.png") == d.assets + "/a.png");
}

TEST_CASE("Card path: a link an earlier run left in the card", "[card_path]")
{
    Disk d;
    if (!d.link(d.card + "/Computer")) SKIP("no links here");
    REQUIRE(fs::exists(fs::u8path(d.card + "/Computer/mine.wav")));
    CHECK(d.followed("/Computer/mine.wav").empty());
    CHECK(d.followed("/Computer/new.wav").empty());
    CHECK(d.followed("/Computer").empty());

    card_path::unlink_home(d.card);
    CHECK_FALSE(fs::exists(fs::symlink_status(fs::u8path(d.card + "/Computer"))));
    CHECK(fs::exists(fs::u8path(d.home + "/mine.wav")));
    card_path::unlink_home(d.card);                                            // none there
}

TEST_CASE("Card path: a folder named Computer is the card's", "[card_path]")
{
    Disk d;
    d.put(d.card + "/Computer/a.wav");
    card_path::unlink_home(d.card);
    CHECK(fs::exists(fs::u8path(d.card + "/Computer/a.wav")));
    CHECK(d.followed("/Computer/a.wav") == d.card + "/Computer/a.wav");
}
