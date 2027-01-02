// Files and folders dropped on the window: copies of their samples on the card.

#include <catch2/catch_test_macros.hpp>

#include "../src/DropCopy.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

namespace fs = std::filesystem;

namespace {

struct Disk {
    fs::path root = fs::temp_directory_path() /
        ("crosspad-drop-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path card = root / "home" / "card";
    fs::path dropped = card / "Dropped";
    Disk() { fs::create_directories(card); }
    ~Disk() { std::error_code ec; fs::remove_all(root, ec); }
    void put(const fs::path& p, const std::string& text = "x") {
        fs::create_directories(p.parent_path());
        std::ofstream(p) << text;
    }
    static std::string text(const fs::path& p) {
        std::ifstream f(p);
        return {std::istreambuf_iterator<char>(f), {}};
    }
    /// The files on the disk, from its root.
    std::set<std::string> files() const {
        std::set<std::string> out;
        for (const auto& e : fs::recursive_directory_iterator(root))
            if (e.is_regular_file() && !e.is_symlink()) out.insert(e.path().lexically_relative(root).generic_string());
        return out;
    }
};

}  // namespace

TEST_CASE("Drop: a file and a folder's samples, its folders kept", "[drop]")
{
    Disk d;
    d.put(d.root / "a" / "Kick.WAV", "kick");
    d.put(d.root / "pack" / "deep" / "hat.mp3");
    d.put(d.root / "pack" / "readme.txt");
    CHECK(drop_copy::copy_audio(d.root / "a" / "Kick.WAV", d.dropped) == 1);
    CHECK(drop_copy::copy_audio(d.root / "pack", d.dropped) == 1);
    CHECK(drop_copy::copy_audio(d.root / "pack" / "readme.txt", d.dropped) == 0);
    CHECK(Disk::text(d.dropped / "Kick.WAV") == "kick");
    CHECK(fs::exists(d.dropped / "pack" / "deep" / "hat.mp3"));
    CHECK_FALSE(fs::exists(d.dropped / "pack" / "readme.txt"));
}

TEST_CASE("Drop: a folder that holds the card is copied once", "[drop]")
{
    Disk d;
    d.put(d.root / "home" / "loop.wav");
    d.put(d.dropped / "before.wav");
    CHECK(drop_copy::copy_audio(d.root / "home", d.dropped) == 1);
    CHECK(d.files() == std::set<std::string>{"home/loop.wav", "home/card/Dropped/before.wav",
                                             "home/card/Dropped/home/loop.wav"});
    // Its second drop finds the first one's copies, and leaves them where they are.
    CHECK(drop_copy::copy_audio(d.root / "home", d.dropped) == 1);
    CHECK(d.files().size() == 3);
    // The copies themselves, dropped.
    CHECK(drop_copy::copy_audio(d.dropped, d.dropped) == 0);
    CHECK(d.files().size() == 3);
}

#ifndef _WIN32   // a link needs rights there
TEST_CASE("Drop: a linked sample is copied under the folder's own name for it", "[drop]")
{
    Disk d;
    d.put(d.root / "music" / "x" / "kick.wav", "kick");
    fs::create_directories(d.root / "set");
    fs::create_symlink(d.root / "music" / "x" / "kick.wav", d.root / "set" / "1.wav");
    CHECK(drop_copy::copy_audio(d.root / "set", d.dropped) == 1);
    CHECK(Disk::text(d.dropped / "set" / "1.wav") == "kick");
    CHECK(d.files() == std::set<std::string>{"music/x/kick.wav", "home/card/Dropped/set/1.wav"});
}
#endif
