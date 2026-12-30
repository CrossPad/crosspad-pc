// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "updater/ReleaseList.hpp"

using namespace release_list;

static std::string versionOf(const char* json)
{
    JsonDocument doc;
    REQUIRE_FALSE(deserializeJson(doc, json));
    return version(doc.as<JsonObjectConst>());
}

static std::string newestOf(const char* json)
{
    JsonDocument doc;
    REQUIRE_FALSE(deserializeJson(doc, json));
    const JsonObjectConst best = newest(doc.as<JsonArrayConst>());
    return best.isNull() ? "none" : version(best);
}

TEST_CASE("release list: a release's version", "[updater]") {
    CHECK(versionOf(R"({"tag_name":"v0.3.1","name":"CrossPad PC v0.3.1"})") == "0.3.1");
    CHECK(versionOf(R"({"tag_name":"v0.3.0-CR","name":"something else"})") == "0.3.0-CR");
    CHECK(versionOf(R"({"tag_name":"dev","name":"CrossPad PC 0.4.0-dev.12"})") == "0.4.0-dev.12");
    CHECK(versionOf(R"({"tag_name":"dev","name":"0.4.0-dev.12"})") == "0.4.0-dev.12");
    CHECK(versionOf(R"({"tag_name":"dev","name":"no version"})") == "dev");
    CHECK(versionOf(R"({"tag_name":"dev","name":null})") == "dev");
}

TEST_CASE("release list: the newest, whatever the order", "[updater]") {
    CHECK(newestOf("[]") == "none");
    CHECK(newestOf(R"([{"tag_name":"v0.3.1"},{"tag_name":"dev","name":"CrossPad PC 0.4.0-dev.9"}])") == "0.4.0-dev.9");
    // The finished release is newer than the builds on the way to it.
    CHECK(newestOf(R"([{"tag_name":"dev","name":"CrossPad PC 0.4.0-dev.9"},{"tag_name":"v0.4.0"}])") == "0.4.0");
    CHECK(newestOf(R"([{"tag_name":"v0.4.0"},{"tag_name":"dev","name":"CrossPad PC 0.4.1-dev.10"}])") == "0.4.1-dev.10");
    CHECK(crosspad::compareVersionText("0.4.0-dev.10", "0.4.0-dev.9") > 0);
}

TEST_CASE("release list: pre-release versions", "[updater]") {
    CHECK(isPrerelease("0.4.0-dev.12"));
    CHECK_FALSE(isPrerelease("0.4.0"));
    CHECK_FALSE(isPrerelease("dev"));
}
