// Functions that come with the language, the actual code is in runtime/runtime.c
#pragma once
#include <set>
#include <string>

inline bool isBuiltin(const std::string& t_name) {
    static const std::set<std::string> names = {
        "print", "println", "input", "len", "clone", "push", "pop", "to_string", "to_int", "to_float", "join"
    };
    return names.count(t_name) > 0;
}
