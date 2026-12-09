// SPDX-License-Identifier: MIT
#pragma once
// Following kiln.log without a file API: what to read next (given the file's identity and size), and the bytes turned
// into ring lines. The plugin's worker does the reading; this decides, so the host tests cover rotation (the core renames
// kiln.log to kiln.prev.log and starts a new one at every start), a file that shrinks, a last line that is not finished
// yet, a line far over any sensible length, and bytes that are not UTF-8 (kept as they are: json_quote writes U+FFFD for
// them when a line goes out).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "log_ring.h"

namespace kiln::devbridge {

class LogTail {
public:
    static constexpr size_t kMaxLine = 16 * 1024;           // a longer line is cut here and says so
    static constexpr uint64_t kFirstReadMax = 4u << 20;     // a log bigger than this is read from its last 4 MiB
    static constexpr uint64_t kChunk = 256u << 10;          // bytes per read

    explicit LogTail(LogRing& ring) : ring_(ring) {}

    struct Plan {
        uint64_t offset = 0;  // read `bytes` from here and give them to feed()
        uint64_t bytes = 0;   // 0: nothing to read now
        bool restarted = false;  // the file is a new one (or was cut): it is read from its start, lines go on counting
    };

    // The file as it is now: `exists`, `identity` (anything that differs for a new file under the same name, such as its
    // creation time) and `size`.
    Plan plan(bool exists, uint64_t identity, uint64_t size) {
        Plan p;
        if (!exists) {
            known_ = false;  // gone: the next one that appears is a new file
            return p;
        }
        if (!known_ || identity != identity_ || size < offset_) {
            p.restarted = seen_ && (!known_ || identity != identity_ || size < offset_);
            if (p.restarted) ++restarts_;
            partial_.clear();
            cut_ = false;
            discarding_ = false;
            identity_ = identity;
            known_ = true;
            seen_ = true;
            offset_ = 0;
            if (!p.restarted && size > kFirstReadMax) {  // the very first look: only the tail of a huge file
                offset_ = size - kFirstReadMax;
                discarding_ = true;  // it starts inside a line
            }
        }
        p.offset = offset_;
        p.bytes = std::min<uint64_t>(size - offset_, kChunk);
        return p;
    }

    // Bytes read at plan().offset: complete lines go to the ring, an unfinished one waits for its newline.
    void feed(const char* data, size_t n) {
        offset_ += n;
        while (n) {
            const char* nl = static_cast<const char*>(memchr(data, '\n', n));
            const size_t take = nl ? static_cast<size_t>(nl - data) : n;
            if (!discarding_) append(data, take);
            if (!nl) return;
            if (discarding_) {
                discarding_ = false;  // the line we started inside ends here
            } else {
                finish_line();
            }
            data = nl + 1;
            n -= take + 1;
        }
    }

    uint64_t offset() const { return offset_; }
    uint64_t restarts() const { return restarts_; }
    size_t pending_bytes() const { return partial_.size(); }  // an unfinished last line

private:
    void append(const char* data, size_t n) {
        if (cut_) return;
        if (partial_.size() + n > kMaxLine) {
            partial_.append(data, kMaxLine - partial_.size());
            cut_ = true;
        } else {
            partial_.append(data, n);
        }
    }
    void finish_line() {
        if (!partial_.empty() && partial_.back() == '\r') partial_.pop_back();
        if (cut_) partial_ += " [line cut at 16 KiB]";
        ring_.push(std::move(partial_));
        partial_.clear();
        cut_ = false;
    }

    LogRing& ring_;
    bool known_ = false;  // a file was seen at the last look
    bool seen_ = false;   // a file was seen at all
    uint64_t identity_ = 0;
    uint64_t offset_ = 0;
    uint64_t restarts_ = 0;
    std::string partial_;
    bool cut_ = false;
    bool discarding_ = false;
};

}  // namespace kiln::devbridge
