#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Splits Runner stdout into LF-terminated frames. A read can split or merge frames.
// A frame that is too long is dropped through the next LF. Empty frames are skipped.
class FrameSplitter {
public:
    explicit FrameSplitter(std::size_t limit = 4096) : limit_(limit) {}
    std::vector<std::string> feed(std::string_view bytes);

private:
    std::size_t limit_;
    std::string tail_;
    bool discard_ = false;
};
