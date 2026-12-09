// SPDX-License-Identifier: MIT
// The log ring (shape and numbers as EMF's, test cases ported from its tests/test_bridge_log.cpp) and the kiln.log tailer.
#include <doctest.h>

#include <atomic>
#include <string>
#include <vector>

#include "log_ring.h"
#include "log_tail.h"

using namespace kiln::devbridge;

TEST_CASE("log ring: lines get numbers 1, 2, 3 and are read back after a number") {
    LogRing ring(10);
    CHECK(ring.last_seq() == 0);
    CHECK(ring.first_seq() == 1);
    CHECK(ring.after(0, 100, SIZE_MAX).empty());
    CHECK(ring.push("a") == 1);
    CHECK(ring.push("b") == 2);
    CHECK(ring.push("c") == 3);
    const auto all = ring.after(0, 100, SIZE_MAX);
    REQUIRE(all.size() == 3);
    CHECK(all[0].seq == 1);
    CHECK(all[0].text == "a");
    CHECK(all[2].text == "c");
    const auto since2 = ring.after(2, 100, SIZE_MAX);
    REQUIRE(since2.size() == 1);
    CHECK(since2[0].seq == 3);
    CHECK(ring.after(3, 100, SIZE_MAX).empty());
    CHECK(ring.after(99, 100, SIZE_MAX).empty());  // a number from the future: nothing, no crash
}

TEST_CASE("log ring: only the last N lines are kept; older numbers start at the oldest kept line") {
    LogRing ring(3);
    for (int i = 1; i <= 5; ++i) ring.push("line " + std::to_string(i));
    CHECK(ring.last_seq() == 5);
    CHECK(ring.first_seq() == 3);
    const auto all = ring.after(0, 100, SIZE_MAX);
    REQUIRE(all.size() == 3);
    CHECK(all[0].seq == 3);
    CHECK(all[2].text == "line 5");
    const auto tail = ring.tail(2);
    REQUIRE(tail.size() == 2);
    CHECK(tail[0].seq == 4);
    CHECK(ring.tail(50).size() == 3);
}

TEST_CASE("log ring: a read stops at the line and byte limits and says more lines are left") {
    LogRing ring(100);
    for (int i = 0; i < 10; ++i) ring.push(std::string(10, char('a' + i)));
    bool more = false;
    auto part = ring.after(0, 4, SIZE_MAX, &more);
    CHECK(part.size() == 4);
    CHECK(more);
    part = ring.after(0, 100, 25, &more);  // 10 bytes each: two fit
    CHECK(part.size() == 2);
    CHECK(more);
    part = ring.after(0, 100, 5, &more);  // even one line is too big: it still comes
    CHECK(part.size() == 1);
    part = ring.after(6, 100, SIZE_MAX, &more);
    CHECK(part.size() == 4);
    CHECK_FALSE(more);
}

TEST_CASE("log ring: a push runs the notify callback") {
    LogRing ring(4);
    std::atomic<int> n{0};
    ring.set_notify([&] { ++n; });
    ring.push("x");
    CHECK(n == 1);
    ring.set_notify(nullptr);
    ring.push("y");
    CHECK(n == 1);
}

namespace {
std::vector<std::string> texts(const LogRing& r) {
    std::vector<std::string> out;
    for (const auto& l : r.after(0, 100000, SIZE_MAX)) out.push_back(l.text);
    return out;
}
// What the worker does for one look at a file: plan, then read that range of `content`, then feed.
void look(LogTail& t, bool exists, uint64_t identity, const std::string& content) {
    const auto p = t.plan(exists, identity, content.size());
    if (p.bytes) t.feed(content.data() + p.offset, p.bytes);
}
}  // namespace

TEST_CASE("log tail: lines are numbered as they arrive and an unfinished last line waits for its newline") {
    LogRing ring(100);
    LogTail t(ring);
    std::string file = "[I 10:00:00.000] [kiln] one\n[I 10:00:00.001] [kiln] tw";
    look(t, true, 1, file);
    CHECK(texts(ring) == std::vector<std::string>{"[I 10:00:00.000] [kiln] one"});
    CHECK(t.pending_bytes() == std::string("[I 10:00:00.001] [kiln] tw").size());
    file += "o\r\n[W 10:00:01.000] [kiln] three\n";  // finished, with a CRLF; and a whole one
    look(t, true, 1, file);
    CHECK(texts(ring) == std::vector<std::string>{"[I 10:00:00.000] [kiln] one", "[I 10:00:00.001] [kiln] two",
                                                    "[W 10:00:01.000] [kiln] three"});
    look(t, true, 1, file);  // nothing new: nothing read
    CHECK(ring.last_seq() == 3);
}

TEST_CASE("log tail: a file that was started again is read from its start and the numbers go on") {
    LogRing ring(100);
    LogTail t(ring);
    look(t, true, 1, "old 1\nold 2\nold 3\n");
    CHECK(ring.last_seq() == 3);
    // the core renames kiln.log to kiln.prev.log and creates a new one: another identity, here also a shorter file
    look(t, true, 2, "new 1\n");
    CHECK(ring.last_seq() == 4);
    CHECK(ring.after(3, 10, SIZE_MAX)[0].text == "new 1");
    CHECK(t.restarts() == 1);
    // a new file that is already longer than the old read offset is told apart by its identity alone
    look(t, true, 3, "other 1\nother 2\nother 3\nother 4\n");
    CHECK(ring.last_seq() == 8);
    CHECK(t.restarts() == 2);
    // the same file cut down (a size below what was read) also starts again
    look(t, true, 3, "cut\n");
    CHECK(ring.last_seq() == 9);
    CHECK(t.restarts() == 3);
    // gone for a moment, then back
    look(t, false, 0, "");
    look(t, true, 3, "cut\nmore\n");
    CHECK(t.restarts() == 4);
}

TEST_CASE("log tail: a restart drops an unfinished line of the old file") {
    LogRing ring(100);
    LogTail t(ring);
    look(t, true, 1, "complete\nhalf a li");
    look(t, true, 2, "fresh\n");
    CHECK(texts(ring) == std::vector<std::string>{"complete", "fresh"});
}

TEST_CASE("log tail: a line far over any length is cut and says so; bytes that are not UTF-8 are kept") {
    LogRing ring(100);
    LogTail t(ring);
    std::string file = std::string(LogTail::kMaxLine * 3, 'x') + "\nnext \xFF\xFE ok\n";
    // read in chunks like the worker does (kChunk is bigger than this file, so one read: test feed() across splits too)
    t.plan(true, 1, file.size());
    t.feed(file.data(), 1000);
    t.feed(file.data() + 1000, file.size() - 1000);
    const auto lines = texts(ring);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].size() == LogTail::kMaxLine + std::string(" [line cut at 16 KiB]").size());
    CHECK(lines[0].find("[line cut at 16 KiB]") != std::string::npos);
    CHECK(lines[1] == "next \xFF\xFE ok");  // raw; json_quote turns the bad bytes into U+FFFD on the way out
}

TEST_CASE("log tail: a huge file is read from its last 4 MiB, starting at a line") {
    LogRing ring(100);
    LogTail t(ring);
    const uint64_t size = 10u << 20;
    const auto p = t.plan(true, 1, size);
    CHECK(p.offset == size - LogTail::kFirstReadMax);
    CHECK(p.bytes == LogTail::kChunk);
    t.feed("cut off line end\nwhole line\n", 28);  // the part before the first newline is the end of a line we missed
    CHECK(texts(ring) == std::vector<std::string>{"whole line"});
}

TEST_CASE("log tail: reads go in chunks") {
    LogRing ring(100);
    LogTail t(ring);
    const auto p = t.plan(true, 1, LogTail::kChunk * 2 + 5);
    CHECK(p.bytes == LogTail::kChunk);
    t.feed(std::string(LogTail::kChunk, 'a').data(), LogTail::kChunk);  // no newline: one growing partial (cut at 16 KiB)
    const auto p2 = t.plan(true, 1, LogTail::kChunk * 2 + 5);
    CHECK(p2.offset == LogTail::kChunk);
    CHECK(p2.bytes == LogTail::kChunk);
}
