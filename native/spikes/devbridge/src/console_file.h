// SPDX-License-Identifier: MIT
#pragma once
// The console folder's file contract for one command (docs/kiln/commands.md "Console folder and kilnctl cmd"): what is
// written to <control>/console/<stem>.cmd, and what <stem>.result.json says about it. Kiln.Chat polls the folder on its
// service tick (about 4 times a second, only while a world steps), reads and deletes the .cmd, runs each line as the
// console (as the host's character in a hosted game) and writes the result atomically. No file API here: the plugin does
// the file work, this decides the text and reads the answer, so the host tests run it.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "json.h"

namespace kiln::devbridge::console_file {

constexpr size_t kTextMax = 2000;           // as EMF's console: one line, at most 2000 bytes
constexpr size_t kOutputBytesMax = 512 * 1024;  // output kept per command (as EMF's)

// "" when `text` can be written as one command line, else why not. A line that starts with // is a comment and one that
// starts with # a directive to the folder's reader: neither is a command, so neither goes through.
inline std::string check_text(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return "console needs \"text\": the command line to run";
    if (text.size() > kTextMax) return "text is longer than 2000 bytes";
    for (unsigned char c : text)
        if (c < 0x20 && c != '\t') return "one command per request: text has a line break or another control character";
    if (text.substr(first, 2) == "//") return "a line that starts with // is a comment for the console folder, not a command";
    if (text[first] == '#') return "a line that starts with # is a directive for the console folder, not a command";
    return "";
}

// A file name stem that is safe on any file system and sorts after earlier ones of the same process.
inline std::string stem(uint32_t pid, uint64_t number) {
    return "devbridge-" + std::to_string(pid) + "-" + std::to_string(number);
}

// The .cmd file's bytes: the line and a newline, UTF-8, no byte order mark.
inline std::string cmd_bytes(std::string_view text) {
    std::string s(text);
    s += '\n';
    return s;
}

// What the result file says, in EMF's words. status: ran | unknown | refused | crashed. "ran" with ok false is a command
// that ran and failed (its error says why); with running true its handler had not finished when the file was written.
struct Outcome {
    std::string status;
    bool ok = false;
    bool running = false;
    std::string error;
    std::vector<std::string> output;
    bool truncated = false;
};

// Reads the result file's text for the command file "<stem>.cmd". False and *why when it is not that file's result (a
// half-written or foreign file: the caller looks again). The command's entry is the one with a "line" (a directive or a
// comment adds none): with one line in the file, the first.
inline bool parse_result(std::string_view text, const std::string& expected_file, Outcome* out, std::string* why) {
    using json::Value;
    auto r = json::parse(text);
    if (!r.value || !r.value->is(Value::Type::Object)) {
        *why = "not a JSON object";
        return false;
    }
    const Value& doc = *r.value;
    const Value* file = doc.get("file");
    if (!file || !file->is(Value::Type::String) || file->s != expected_file) {
        *why = "the file is not the result of " + expected_file;
        return false;
    }
    const Value* results = doc.get("results");
    if (!results || !results->is(Value::Type::Array)) {
        *why = "no results";
        return false;
    }
    Outcome o;
    const Value* entry = nullptr;
    for (const Value& e : results->arr)
        if (e.is(Value::Type::Object) && e.get("line")) {
            entry = &e;
            break;
        }
    if (!entry) {
        o.status = "unknown";
        o.error = "the console folder ran no command (the line was taken for a comment or a directive)";
        *out = std::move(o);
        return true;
    }
    auto flag = [&](const char* k) {
        const Value* v = entry->get(k);
        return v && v->is(Value::Type::Bool) && v->b;
    };
    const Value* found = entry->get("found");
    const Value* ok = entry->get("ok");
    const Value* error = entry->get("error");
    o.ok = ok && ok->is(Value::Type::Bool) && ok->b;
    o.running = flag("running");
    if (error && error->is(Value::Type::String)) o.error = error->s;
    if (const Value* output = entry->get("output"); output && output->is(Value::Type::Array)) {
        size_t bytes = 0;
        for (const Value& l : output->arr) {
            if (!l.is(Value::Type::String)) continue;
            if (bytes + l.s.size() > kOutputBytesMax) {
                o.truncated = true;
                break;
            }
            bytes += l.s.size();
            o.output.push_back(l.s);
        }
    }
    if (!found && !o.ok) {
        o.status = "crashed";  // an entry without "found" is the folder's own catch of an exception from the command
    } else if (found && found->is(Value::Type::Bool) && !found->b) {
        o.status = "unknown";
    } else if (flag("denied") || flag("canceled") || flag("parseError")) {
        o.status = "refused";
    } else {
        o.status = "ran";
    }
    *out = std::move(o);
    return true;
}

}  // namespace kiln::devbridge::console_file
