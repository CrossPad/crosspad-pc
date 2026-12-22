// The control port writes a picture to one folder and to nowhere else.

#include <catch2/catch_test_macros.hpp>

#include "../src/remote/ScreenshotFile.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using remote::screenshotFileAllowed;

TEST_CASE("Screenshot file: a name of its own in the checkout's folder", "[remote]")
{
    const fs::path root = fs::temp_directory_path() /
        ("crosspad-shot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "bin");
    fs::create_directories(root / "elsewhere");
    const std::string exe = (root / "bin" / "CrossPad").u8string();
    auto allowed = [&](const fs::path& p) { return screenshotFileAllowed(p.generic_u8string(), exe); };
    const fs::path folder = root / "screenshots";

    CHECK_FALSE(allowed(folder / "a.png"));   // no such folder: none is made
    fs::create_directories(folder / "deeper");
    CHECK(allowed(folder / "launcher_1.2-b.png"));
    std::ofstream(folder / "old.png") << "x";
    CHECK(allowed(folder / "old.png"));

    CHECK_FALSE(allowed(root / "elsewhere" / "a.png"));
    CHECK_FALSE(allowed(folder / "deeper" / "a.png"));
    CHECK_FALSE(allowed(folder / ".." / "elsewhere" / "a.png"));
    CHECK_FALSE(allowed("screenshots/a.png"));
    CHECK_FALSE(allowed("a.png"));
    CHECK_FALSE(allowed(""));
    for (const char* name : {"a.txt", "a", ".png/", "a b.png", "a\n.png", "a.png.sh", "\xc4\x85.png"})
        CHECK_FALSE(allowed(folder / fs::u8path(name)));
    CHECK_FALSE(screenshotFileAllowed((folder / "a.png").u8string(), ""));

    // A link leads somewhere else: as the file, and as the folder.
    std::error_code ec;
    fs::create_symlink(root / "elsewhere" / "target", folder / "link.png", ec);
    if (!ec) {   // Windows wants a right for it
        CHECK_FALSE(allowed(folder / "link.png"));
        fs::remove_all(folder);
        fs::create_directory_symlink(root / "elsewhere", folder);
        CHECK_FALSE(allowed(folder / "a.png"));
    }
    fs::remove_all(root);
}
