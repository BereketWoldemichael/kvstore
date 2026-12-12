#include "protocol.hpp"

#include <algorithm>
#include <cctype>

namespace kv {

namespace {
// Splits off the first space-separated token; `rest` keeps everything after it.
std::string next_token(const std::string& s, size_t& pos) {
    while (pos < s.size() && s[pos] == ' ') ++pos;
    size_t start = pos;
    while (pos < s.size() && s[pos] != ' ') ++pos;
    return s.substr(start, pos - start);
}
}  // namespace

std::string handle_command(Store& store, const std::string& raw) {
    std::string line = raw;
    if (!line.empty() && line.back() == '\r') line.pop_back();   // tolerate \r\n
    size_t pos = 0;
    std::string cmd = next_token(line, pos);
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::toupper);

    if (cmd == "PING") return "+PONG";
    if (cmd == "SIZE") return ":" + std::to_string(store.size());
    if (cmd == "COMPACT") return ":" + std::to_string(store.compact());

    std::string key = next_token(line, pos);
    if (cmd == "GET" || cmd == "SET" || cmd == "DEL") {
        if (key.empty()) return "-ERR missing key";
    }
    if (cmd == "GET") {
        auto v = store.get(key);
        return v ? "$" + *v : "NIL";
    }
    if (cmd == "DEL") return store.del(key) ? ":1" : ":0";
    if (cmd == "SET") {
        if (pos < line.size() && line[pos] == ' ') ++pos;
        if (pos >= line.size()) return "-ERR missing value";
        store.set(key, line.substr(pos));
        return "+OK";
    }
    return "-ERR unknown command '" + cmd + "'";
}

}  // namespace kv
