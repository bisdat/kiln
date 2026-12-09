// SPDX-License-Identifier: MIT
// The console folder's file contract: what is written for a command, what the result file is read as.
#include <doctest.h>

#include <string>

#include "console_file.h"

using namespace kiln::devbridge;
namespace cf = kiln::devbridge::console_file;

TEST_CASE("console file: one command line, no comment, no directive, no line break, 2000 bytes at most") {
    CHECK(cf::check_text("time set 7").empty());
    CHECK(cf::check_text("  /time set 7\t").empty());
    CHECK(cf::check_text("say h\xC3\xA9llo").empty());
    CHECK_FALSE(cf::check_text("").empty());
    CHECK_FALSE(cf::check_text("  \t ").empty());
    CHECK_FALSE(cf::check_text("a\nb").empty());
    CHECK_FALSE(cf::check_text("a\rb").empty());
    CHECK_FALSE(cf::check_text(std::string("a\0b", 3)).empty());
    CHECK_FALSE(cf::check_text("// time set 7").empty());   // the folder skips it as a comment
    CHECK_FALSE(cf::check_text(" #as console").empty());     // the folder takes it as a directive
    CHECK(cf::check_text(std::string(2000, 'x')).empty());
    CHECK(cf::check_text(std::string(2001, 'x')) == "text is longer than 2000 bytes");
}

TEST_CASE("console file: the file's name and bytes") {
    CHECK(cf::stem(1234, 7) == "devbridge-1234-7");
    CHECK(cf::cmd_bytes("time set 7") == "time set 7\n");
}

namespace {
std::string result(const std::string& entry, const std::string& file = "devbridge-1-1.cmd") {
    return R"({"file":")" + file + R"(","ok":true,"time":"2026-12-09T10:00:00.0000000Z","results":[)" + entry + "]}";
}
}  // namespace

TEST_CASE("console file: a command that ran") {
    cf::Outcome o;
    std::string why;
    REQUIRE(cf::parse_result(
        result(R"({"line":"time","source":"console","ok":true,"found":true,"denied":false,"canceled":false,"parseError":false,"error":null,"output":["it is 7.0","x"]})"),
        "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "ran");
    CHECK(o.ok);
    CHECK(o.output == std::vector<std::string>{"it is 7.0", "x"});
    CHECK(o.error.empty());
}

TEST_CASE("console file: a command that ran and failed is still ran, with its error") {
    cf::Outcome o;
    std::string why;
    REQUIRE(cf::parse_result(result(R"({"line":"give x","ok":false,"found":true,"denied":false,"canceled":false,"parseError":false,"error":"no such item","output":[]})"),
                             "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "ran");
    CHECK_FALSE(o.ok);
    CHECK(o.error == "no such item");
}

TEST_CASE("console file: unknown, refused (denied, canceled, a bad argument), crashed") {
    cf::Outcome o;
    std::string why;
    REQUIRE(cf::parse_result(result(R"({"line":"nope","ok":false,"found":false,"denied":false,"error":"unknown command","output":[]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "unknown");
    REQUIRE(cf::parse_result(result(R"({"line":"ban","ok":false,"found":true,"denied":true,"error":"You may not use /ban.","output":[]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "refused");
    REQUIRE(cf::parse_result(result(R"({"line":"x","ok":false,"found":true,"denied":false,"canceled":true,"error":"canceled","output":[]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "refused");
    REQUIRE(cf::parse_result(result(R"({"line":"tp 1","ok":false,"found":true,"denied":false,"parseError":true,"error":"bad argument","output":[]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "refused");
    REQUIRE(cf::parse_result(result(R"({"line":"boom","source":"console","ok":false,"error":"Object reference not set"})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "crashed");  // the folder's own catch has no "found"
    CHECK(o.error == "Object reference not set");
}

TEST_CASE("console file: a command still running when the file was written") {
    cf::Outcome o;
    std::string why;
    REQUIRE(cf::parse_result(result(R"({"line":"slow","ok":true,"found":true,"running":true,"output":["started"]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "ran");
    CHECK(o.running);
}

TEST_CASE("console file: a file that is not this command's result is not taken") {
    cf::Outcome o;
    std::string why;
    CHECK_FALSE(cf::parse_result("{\"file\":", "devbridge-1-1.cmd", &o, &why));  // half written
    CHECK_FALSE(cf::parse_result(result(R"({"line":"x","ok":true,"found":true})", "other.cmd"), "devbridge-1-1.cmd", &o, &why));
    CHECK(why.find("devbridge-1-1.cmd") != std::string::npos);
    CHECK_FALSE(cf::parse_result("[1]", "devbridge-1-1.cmd", &o, &why));
    CHECK_FALSE(cf::parse_result(R"({"file":"devbridge-1-1.cmd"})", "devbridge-1-1.cmd", &o, &why));
    // no command entry (the line was a comment after all): unknown, with words
    REQUIRE(cf::parse_result(result(""), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.status == "unknown");
}

TEST_CASE("console file: a byte order mark and a big output are handled") {
    cf::Outcome o;
    std::string why;
    REQUIRE(cf::parse_result("\xEF\xBB\xBF" + result(R"({"line":"a","ok":true,"found":true,"output":["x"]})"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.output.size() == 1);
    std::string lines;
    for (int i = 0; i < 100; ++i) lines += (i ? ",\"" : "\"") + std::string(10000, 'y') + "\"";
    REQUIRE(cf::parse_result(result(R"({"line":"a","ok":true,"found":true,"output":[)" + lines + "]}"), "devbridge-1-1.cmd", &o, &why));
    CHECK(o.truncated);
    CHECK(o.output.size() < 100);
}
