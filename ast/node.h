// The base Node class for all AST nodes
#pragma once
#include <llvm/IR/Value.h>

struct Node {
    int line = 0;
    int position = 0; // used by the borrow checker to order uses

    virtual ~Node() = default;
};