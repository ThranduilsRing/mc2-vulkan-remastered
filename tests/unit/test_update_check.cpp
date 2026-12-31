// Trigger paths: code/update_check.*. 1559: version compare, release answer, checksum list, resume, refusals.
#include "doctest.h"
#include "update_check.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
using namespace mc2::update;

namespace {
const Version v021{0, 2, 1};
std::string asset(const std::string& name, const std::string& url, long long size) {
    return R"({"name":")" + name + R"(","size":)" + std::to_string(size) + R"(,"browser_download_url":")" + url + R"("})";
}
std::string release(const std::string& tag, const std::string& assets, const std::string& extra = "") {
    return R"({"tag_name":")" + tag + R"(",)" + extra + R"("assets":[)" + assets + "]}";
}
const std::string dl = "https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/download/vulkan-0.2.2/";
std::string allAssets() {
    return asset("mc2-update-0.2.2.zip", dl + "mc2-update-0.2.2.zip", 1000) + "," + asset("mc2-linux-x86_64.tar.gz", dl + "mc2-linux-x86_64.tar.gz", 2000) + "," +
           asset("mc2-macos-arm64.zip", dl + "mc2-macos-arm64.zip", 3000) + "," + asset("SHA256SUMS.txt", dl + "SHA256SUMS.txt", 300);
}
const std::string abcSum = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
}

TEST_CASE("update: versions are compared number by number") {
    CHECK(parseVersion("0.2.10") > parseVersion("0.2.9"));
    CHECK(parseVersion("1.0.0") > parseVersion("0.99.99"));
    CHECK(*tagVersion("vulkan-0.2.2") == Version{0, 2, 2});
}

TEST_CASE("update: strange versions and tags are no version") {
    for (const char* bad : {"", "0.2", "0.2.2.1", "0.2.x", "v0.2.2", "0.2.-1", "00.2.2", "0.2.2 ", "12345.0.0"}) CHECK_FALSE(parseVersion(bad));
    for (const char* bad : {"0.2.2", "v0.2.2", "vulkan-", "vulkan-0.2", "Vulkan-0.2.2", "vulkan-0.2.2-rc1"}) CHECK_FALSE(tagVersion(bad));
}

TEST_CASE("update: a newer release gives the files this system needs") {
    const auto win = parseRelease(release("vulkan-0.2.2", allAssets()), v021, Platform::Windows, false);
    REQUIRE(win);
    REQUIRE(win->files.size() == 2);
    CHECK(win->files[0].name == "mc2-update-0.2.2.zip");
    CHECK(win->files[1].name == "SHA256SUMS.txt");
    CHECK(win->totalBytes() == 1300);
    CHECK(win->page == "https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/tag/vulkan-0.2.2");
    const auto lin = parseRelease(release("vulkan-0.2.2", allAssets()), v021, Platform::Linux, false);
    REQUIRE(lin);
    CHECK(lin->files[1].name == "mc2-linux-x86_64.tar.gz");
    const auto mac = parseRelease(release("vulkan-0.2.2", allAssets()), v021, Platform::Mac, false);
    REQUIRE(mac);
    CHECK(mac->files[1].name == "mc2-macos-arm64.zip");
}

TEST_CASE("update: older, equal and strange tags show nothing") {
    CHECK_FALSE(parseRelease(release("vulkan-0.2.1", allAssets()), v021, Platform::Windows, false));
    CHECK_FALSE(parseRelease(release("vulkan-0.2.0", allAssets()), v021, Platform::Windows, false));
    CHECK_FALSE(parseRelease(release("latest", allAssets()), v021, Platform::Windows, false));
    CHECK_FALSE(parseRelease("not json", v021, Platform::Windows, false));
    CHECK_FALSE(parseRelease(std::string(40, '[') + std::string(40, ']'), v021, Platform::Windows, false));
}

TEST_CASE("update: drafts and pre-releases show nothing") {
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", allAssets(), R"("prerelease":true,)"), v021, Platform::Windows, false));
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", allAssets(), R"("draft":true,)"), v021, Platform::Windows, false));
}

TEST_CASE("update: a release without a needed file, or with a bad size, shows nothing") {
    const std::string noSums = asset("mc2-update-0.2.2.zip", dl + "a", 1000);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", noSums), v021, Platform::Windows, false));
    const std::string zero = asset("mc2-update-0.2.2.zip", dl + "a", 0) + "," + asset("SHA256SUMS.txt", dl + "s", 300);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", zero), v021, Platform::Windows, false));
    const std::string bigSums = asset("mc2-update-0.2.2.zip", dl + "a", 10) + "," + asset("SHA256SUMS.txt", dl + "s", 1 << 20);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", bigSums), v021, Platform::Windows, false));
    const std::string twice = asset("mc2-update-0.2.2.zip", dl + "a", 10) + "," + asset("mc2-update-0.2.2.zip", dl + "b", 10) + "," + asset("SHA256SUMS.txt", dl + "s", 30);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", twice), v021, Platform::Windows, false));
}

TEST_CASE("update: only https to GitHub hosts is followed") {
    CHECK(allowedUrl("https://github.com/x", false));
    CHECK(allowedUrl("https://objects.githubusercontent.com/x?y=1", false));
    CHECK(allowedUrl("https://release-assets.githubusercontent.com:443/x", false));
    CHECK(allowedUrl("https://api.github.com/repos", false));
    CHECK_FALSE(allowedUrl("http://github.com/x", false));
    CHECK_FALSE(allowedUrl("https://github.com.evil.example/x", false));
    CHECK_FALSE(allowedUrl("https://evilgithub.com/x", false));
    CHECK_FALSE(allowedUrl("https://github.com@evil.example/x", false));
    CHECK_FALSE(allowedUrl("https://github.com:8443/x", false));
    CHECK_FALSE(allowedUrl("ftp://github.com/x", false));
    CHECK_FALSE(allowedUrl("https://github.com/a b", false));
}

TEST_CASE("update: the local test server is allowed only in developer mode") {
    CHECK_FALSE(allowedUrl("http://127.0.0.1:8123/latest", false));
    CHECK(allowedUrl("http://127.0.0.1:8123/latest", true));
    CHECK_FALSE(allowedUrl("http://localhost:8123/latest", true));
    CHECK_FALSE(allowedUrl("http://10.0.0.1:8123/latest", true));
    const std::string local = asset("mc2-update-0.2.2.zip", "http://127.0.0.1:9/a", 10) + "," + asset("SHA256SUMS.txt", "http://127.0.0.1:9/s", 30);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", local), v021, Platform::Windows, false));
    CHECK(parseRelease(release("vulkan-0.2.2", local), v021, Platform::Windows, true));
}

TEST_CASE("update: a download address outside GitHub refuses the release") {
    const std::string evil = asset("mc2-update-0.2.2.zip", "https://evil.example/a.zip", 10) + "," + asset("SHA256SUMS.txt", dl + "s", 30);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", evil), v021, Platform::Windows, false));
}

TEST_CASE("update: the names are ours, not the release's") {
    CHECK(wantedFiles(Platform::Windows, {0, 2, 2}) == std::vector<std::string>{"mc2-update-0.2.2.zip"});
    // an asset called ../../mc2.exe is never picked: only our own names are looked up
    const std::string sneaky = asset("../../mc2.exe", dl + "a", 10) + "," + asset("SHA256SUMS.txt", dl + "s", 30);
    CHECK_FALSE(parseRelease(release("vulkan-0.2.2", sneaky), v021, Platform::Windows, false));
}

TEST_CASE("update: the checksum list") {
    const auto sums = parseSums(abcSum + "  mc2-update-0.2.2.zip\r\n" + std::string(64, 'A') + " *SHA-B.txt\n\n# comment\n");
    REQUIRE(sums);
    CHECK(sums->at("mc2-update-0.2.2.zip") == abcSum);
    CHECK(sums->at("SHA-B.txt") == std::string(64, 'a'));
}

TEST_CASE("update: a malformed checksum list is refused") {
    CHECK_FALSE(parseSums("abc  file\n"));
    CHECK_FALSE(parseSums(std::string(64, 'g') + "  file\n"));
    CHECK_FALSE(parseSums(abcSum + " file\n"));
    CHECK_FALSE(parseSums(abcSum + "  sub/file\n"));
    CHECK_FALSE(parseSums(abcSum + "  file\n" + std::string(64, 'a') + "  file\n"));
}

TEST_CASE("update: a broken download goes on where it stopped") {
    CHECK(resumeFrom(0, 100).from == 0);
    const auto half = resumeFrom(40, 100);
    CHECK(half.from == 40);
    CHECK_FALSE(half.restart);
    CHECK(resumeFrom(100, 100).complete);
    CHECK(resumeFrom(140, 100).restart);   // longer than the release says: start again
    // A failed size query is not a missing file: only "no such file" lets the download start over.
    CHECK(queryFoundNothing({}));
    CHECK(queryFoundNothing(std::make_error_code(std::errc::no_such_file_or_directory)));
    CHECK_FALSE(queryFoundNothing(std::make_error_code(std::errc::permission_denied)));
    CHECK_FALSE(queryFoundNothing(std::make_error_code(std::errc::io_error)));
}

TEST_CASE("update: a partial answer must start where the request did") {
    CHECK(contentRangeStart("Content-Range: bytes 40-99/100\r\n") == 40);
    CHECK(contentRangeStart("content-range: bytes 0-9/10") == 0);
    CHECK_FALSE(contentRangeStart("Content-Length: 60\r\n"));
    CHECK_FALSE(contentRangeStart("Content-Range: bytes */100\r\n"));
    CHECK_FALSE(contentRangeStart("Content-Range: bytes x-9/10\r\n"));
}

TEST_CASE("update: the server's answer to a resumed request") {
    CHECK(resumeAnswer(206, 40, 100) == Answer::Append);
    CHECK(resumeAnswer(200, 40, 100) == Answer::Restart);   // no ranges: the whole file again
    CHECK(resumeAnswer(200, 0, 100) == Answer::Restart);
    CHECK(resumeAnswer(416, 100, 100) == Answer::Complete);
    CHECK(resumeAnswer(416, 40, 100) == Answer::Refuse);
    CHECK(resumeAnswer(404, 0, 100) == Answer::Refuse);
}

TEST_CASE("update: a checksum mismatch removes the list, and the file only when the list is fresh") {
    CHECK(removeOnBadSum("mc2-update-0.2.2.zip", false) == std::vector<std::string>{"SHA256SUMS.txt"});   // the kept list may be the bad one
    CHECK(removeOnBadSum("mc2-update-0.2.2.zip", true) == std::vector<std::string>{"SHA256SUMS.txt", "mc2-update-0.2.2.zip"});
}

TEST_CASE("update: free disk space is 3 times the download plus 1 GB") {
    CHECK(neededSpace(0) == (1ull << 30));
    CHECK(neededSpace(556ull << 20) == 3 * (556ull << 20) + (1ull << 30));
    // a resumed download: 600 MiB, 500 MiB already on the disk, 3000 MiB free: 2824 - 500 fits
    CHECK(neededSpace(600ull << 20) == (2824ull << 20));
    CHECK(neededSpace(600ull << 20, 500ull << 20) == (2324ull << 20));
    CHECK(neededSpace(600ull << 20, 900ull << 20) == (2224ull << 20));   // never less than the extraction and backup allowance
}

TEST_CASE("update: the helper command carries paths as UTF-8 (a folder named Andre with an acute e)") {
    HelperArgs a;
    a.platform = Platform::Windows;
    a.game = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>("Andr\xC3\xA9")));   // the bytes, whatever the u8 literal type is
    a.work = a.game / ".mc2-update" / "0.2.2";
    a.helper = a.work / "mc2_updater.exe";
    a.version = {0, 2, 2};
    const auto win = helperCommand(a);
    REQUIRE(win.size() == 10);
    CHECK(win[2] == "Andr\xC3\xA9");
    CHECK(win[4].rfind("Andr\xC3\xA9", 0) == 0);
    CHECK(win[0].rfind("Andr\xC3\xA9", 0) == 0);
}

TEST_CASE("update: a file's SHA-256, and a changed byte is refused") {
    const auto dir = std::filesystem::temp_directory_path() / ("mc2_test_update_check_" + std::to_string(reinterpret_cast<std::uintptr_t>(&abcSum) ^ static_cast<std::uintptr_t>(std::filesystem::file_time_type::clock::now().time_since_epoch().count())));
    std::filesystem::create_directories(dir);
    const auto file = dir / "a.bin";
    { std::ofstream(file, std::ios::binary) << "abc"; }
    CHECK(fileSha256(file) == abcSum);
    { std::ofstream(file, std::ios::binary) << "abd"; }
    CHECK(fileSha256(file) != abcSum);
    std::atomic<bool> stop{true};
    CHECK(fileSha256(file, &stop).empty());
    CHECK(fileSha256(dir / "missing.bin").empty());
    CHECK(readWholeFile(file) == std::optional<std::string>("abd"));   // 1739: a list that cannot be read is no damaged list
    CHECK(!readWholeFile(dir / "missing.bin"));
    std::atomic<std::uint64_t> read{0};   // 1599: the box shows how far the check is
    CHECK(fileSha256(file, nullptr, &read) != abcSum);
    CHECK(read.load() == 3);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("update: the helper's state file") {
    const auto done = parseState("done\nupdated to 0.2.2\n");
    REQUIRE(done);
    CHECK(done->word == "done");
    CHECK(done->reason == "updated to 0.2.2");
    const auto failed = parseState("failed\r\nmc2.exe is held by another program\r\n");
    REQUIRE(failed);
    CHECK(failed->reason == "mc2.exe is held by another program");
    CHECK(parseState("rolledback")->reason.empty());
    CHECK_FALSE(parseState("finished\n"));
    CHECK_FALSE(parseState(""));
}

TEST_CASE("update: options.cfg switches the check off, test runs never ask") {
    CHECK(updateCheckOn(""));
    CHECK(updateCheckOn("[MechCommander2]\nb UpdateCheck = TRUE\n"));
    CHECK_FALSE(updateCheckOn("[MechCommander2]\nb UpdateCheck = FALSE\n"));
    CHECK_FALSE(updateCheckOn("[MechCommander2]\nb UpdateCheck = 0\n"));
    CHECK(checkAllowed(true, false, false));
    CHECK_FALSE(checkAllowed(false, false, false));
    CHECK_FALSE(checkAllowed(true, true, false));
    CHECK_FALSE(checkAllowed(true, false, true));
}

TEST_CASE("update: a scripted start asks only a local test server in developer mode") {
    CHECK(scriptedCheckAllowed(true, "http://127.0.0.1:8080/latest"));
    CHECK_FALSE(scriptedCheckAllowed(false, "http://127.0.0.1:8080/latest"));
    CHECK_FALSE(scriptedCheckAllowed(true, ""));
    CHECK_FALSE(scriptedCheckAllowed(true, "http://example.com/latest"));
    CHECK_FALSE(scriptedCheckAllowed(true, "https://api.github.com/repos/x/releases/latest"));
    CHECK_FALSE(scriptedCheckAllowed(true, "http://127.0.0.1.evil.com/"));
}

TEST_CASE("update: an update stopped at applying is settled from what stands in the folder") {
    CHECK_FALSE(settleApplying(true, false, false));   // the helper still runs: its folder is not ours
    CHECK_FALSE(settleApplying(true, false, true));
    CHECK_FALSE(settleApplying(false, true, true));
    CHECK_FALSE(settleApplying(false, true, false));
    CHECK(settleApplying(false, false, true)->word == "done");
    CHECK(settleApplying(false, false, false)->word == "failed");
    CHECK_FALSE(settleApplying(false, false, false)->reason.empty());
}

TEST_CASE("update: only a done of the running version is announced, and it cleans only its own") {
    const Version v{0, 2, 3};
    CHECK(doneIsOurs({"done", "updated to 0.2.3"}, v, true));
    CHECK(doneIsOurs({"done", ""}, v, true));                     // Linux and Mac write no reason
    CHECK_FALSE(doneIsOurs({"done", "updated to 0.2.4"}, v, true));   // synced from a copy that runs 0.2.4
    CHECK_FALSE(doneIsOurs({"done", ""}, v, false));              // no working folder of 0.2.3 here
    CHECK(removedWhenDone("state.txt", false, v));
    CHECK(removedWhenDone("0.2.3", true, v));
    CHECK(removedWhenDone("0.2.2", true, v));
    CHECK_FALSE(removedWhenDone("0.2.4", true, v));               // a download of a newer version
    CHECK_FALSE(removedWhenDone("other", true, v));
}

TEST_CASE("update: a Mac start outside the app opens the release page instead of downloading") {
    CHECK(helperCanRun(Platform::Mac, true, "/Applications/MechCommander 2.app"));
    CHECK_FALSE(helperCanRun(Platform::Mac, true, {}));   // ./run-mc2 from the terminal
    CHECK(helperCanRun(Platform::Windows, true, {}));
    CHECK(helperCanRun(Platform::Linux, true, {}));
    CHECK_FALSE(helperCanRun(Platform::Linux, false, {}));
}

TEST_CASE("update: helper.pid names the helper and its installer, one pid per line") {
    CHECK(parsePids("123\n456\n") == std::vector<int>{123, 456});
    CHECK(parsePids("123\r\n  \nabc\n0\n99999999999\n7") == std::vector<int>{123, 7});
    CHECK(parsePids("").empty());
}

TEST_CASE("update: the helper command lines of the shared contract") {
    HelperArgs a;
    a.platform = Platform::Windows;
    a.game = "G";
    a.work = std::filesystem::path("G") / ".mc2-update" / "0.2.2";
    a.helper = a.work / "mc2_updater.exe";
    a.version = {0, 2, 2};
    a.pid = 42;
    const auto win = helperCommand(a);
    REQUIRE(win.size() == 10);
    CHECK(win[1] == "--game");
    CHECK(win[3] == "--zip");
    CHECK(win[4] == (a.work / "mc2-update-0.2.2.zip").string());
    CHECK(win[6] == "0.2.2");
    CHECK(win[8] == "42");
    CHECK(win[9] == "--restart");
    a.platform = Platform::Mac;
    a.helper = a.work / "apply_update.sh";
    a.app = "/Applications/MechCommander 2.app";
    const auto mac = helperCommand(a);
    CHECK(mac[0] == "/bin/sh");
    CHECK(mac[4] == "--package");
    CHECK(mac[5] == (a.work / "mc2-macos-arm64.zip").string());
    CHECK(mac[6] == "--update");
    CHECK(mac.back() == "/Applications/MechCommander 2.app");
    CHECK(workFolder("G", {0, 2, 2}) == a.work);
    CHECK(helperSource(Platform::Windows, "G", "P") == std::filesystem::path("G") / "mc2_updater.exe");
    CHECK(helperSource(Platform::Linux, "G", "P") == std::filesystem::path("P") / "apply_update.sh");
}
