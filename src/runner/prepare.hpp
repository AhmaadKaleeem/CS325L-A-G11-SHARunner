#pragma once
#include <string>
#include <vector>

struct Prepared {
    bool ok;
    std::vector<std::string> argv;  // command to run the program; empty if not ok
    std::string dir;                // workspace; empty if not made. The caller removes it
    std::string diag_path;          // compiler messages; empty if the compiler did not run
    bool internal_error;            // not ok: true gives IE, false gives CE
};

// id: 32 lowercase hex characters, not used before. lang: c, cpp or python.
// The workspace is <root>/run/<id>.
Prepared prepare(const std::string& id, const std::string& lang, const std::string& src_path,
                 const std::string& root = "/tmp/sharunner");
