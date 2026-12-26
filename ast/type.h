// A full type: the base kind plus array, reference and lifetime info

#pragma once
#include "../token/token.h"
#include <string>

struct Type {
    TypeKind kind;
    bool isArray = false;
    bool isRef = false;
    bool isMut = false;
    std::string lifetime;

    Type(TypeKind t_kind = TypeKind::VOID) : kind(t_kind) {}

    // Owned types live on the heap, so they move instead of being copied
    bool isOwned() const {
        return !isRef && (isArray || kind == TypeKind::STRING || kind == TypeKind::THREAD);
    }

    Type pointee() const {
        Type type(kind);
        type.isArray = isArray;
        return type;
    }

    bool operator==(const Type& t_other) const {
        return kind == t_other.kind && isArray == t_other.isArray &&
               isRef == t_other.isRef && isMut == t_other.isMut;
    }

    bool operator!=(const Type& t_other) const {
        return !(*this == t_other);
    }
};
