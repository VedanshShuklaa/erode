#pragma once
#include "../token/token.h"
#include "../ast/type.h"

inline bool isOperator(Operator t_op) {
    return t_op == Operator::Plus || t_op == Operator::Minus || t_op == Operator::Multiply || t_op == Operator::Divide;
}

inline bool isType(Kind t_kind) {
    return t_kind == Kind::tok_int || t_kind == Kind::tok_float || t_kind == Kind::tok_bool || t_kind == Kind::tok_char || t_kind == Kind::tok_string || t_kind == Kind::tok_thread;
}

inline TypeKind getTypeKind(Kind t_kind) {
    if (t_kind == Kind::tok_int) return TypeKind::INT;
    if (t_kind == Kind::tok_float) return TypeKind::FLOAT;
    if (t_kind == Kind::tok_bool) return TypeKind::BOOL;
    if (t_kind == Kind::tok_char) return TypeKind::CHAR;
    if (t_kind == Kind::tok_string) return TypeKind::STRING;
    if (t_kind == Kind::tok_thread) return TypeKind::THREAD;
    return TypeKind::VOID;
}

inline bool isLiteral(Kind t_kind) {
    return t_kind == Kind::tok_int_literal || t_kind == Kind::tok_float_literal || t_kind == Kind::tok_bool_literal || t_kind == Kind::tok_char_literal;
}

inline std::string type_to_string(const Type& t_type) {
    std::string name;
    if (t_type.isRef) {
        name = "&";
        if (!t_type.lifetime.empty())
            name += "'" + t_type.lifetime + " ";
        if (t_type.isMut)
            name += "mut ";
    }
    switch (t_type.kind) {
        case TypeKind::INT: name += "int"; break;
        case TypeKind::FLOAT: name += "float"; break;
        case TypeKind::BOOL: name += "bool"; break;
        case TypeKind::CHAR: name += "char"; break;
        case TypeKind::VOID: name += "void"; break;
        case TypeKind::STRING: name += "string"; break;
        case TypeKind::THREAD: name += "thread"; break;
        default: name += "unknown";
    }
    if (t_type.isArray)
        name += "[]";
    return name;
}
