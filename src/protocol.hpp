// Text protocol, one command per line (easy to test with `nc localhost 6380`):
//   PING              -> +PONG
//   SET <key> <value> -> +OK          (value is the rest of the line, may contain spaces)
//   GET <key>         -> $<value>  or  NIL
//   DEL <key>         -> :1 (deleted) or :0 (not found)
//   SIZE              -> :<number of keys>
//   COMPACT           -> :<keys written>
//   anything else     -> -ERR <message>
#pragma once

#include <string>

#include "store.hpp"

namespace kv {

std::string handle_command(Store& store, const std::string& line);

}  // namespace kv
