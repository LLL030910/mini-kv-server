#ifndef COMMAND_HANDLER_H
#define COMMAND_HANDLER_H

#include <string>
#include <string_view>

#include "kv_store.h"

std::string handle_command(KVStore& store, std::string_view command);

#endif