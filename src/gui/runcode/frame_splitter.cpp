#include "gui/runcode/frame_splitter.hpp"

using namespace std;

vector<string> FrameSplitter::feed(string_view bytes) {
    vector<string> frames;
    for (const char byte : bytes) {
        if (byte == '\n') {
            if (!discard_ && !tail_.empty()) frames.push_back(move(tail_));
            tail_.clear();
            discard_ = false;
        } else if (!discard_) {
            // The LF counts in the limit, as on the Runner side.
            if (tail_.size() + 2 >= limit_) {
                discard_ = true;
                tail_.clear();
            } else {
                tail_.push_back(byte);
            }
        }
    }
    return frames;
}
