#pragma once

#include <unistd.h>

class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() { reset(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;

    int get() const { return fd_; }
    int reset(int fd = -1) {
        const int result = fd_ < 0 ? 0 : close(fd_);
        fd_ = fd;
        return result;
    }

private:
    int fd_;
};
