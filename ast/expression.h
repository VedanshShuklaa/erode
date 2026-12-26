//Expression header file for all the expression related AST nodes

#pragma once
#include "node.h"
#include "type.h"
#include "../token/token.h"
#include <string>
#include <vector>

struct Expression : Node {
    Type type; // filled in by the semantic analyzer
};

struct IdentifierExpr : Expression {
    std::string name;
    int id = 0; // unique per variable, 0 means global
    IdentifierExpr(std::string t_name) : name(t_name) {}
};

struct AssignExpr : Expression {
    Operator op;
    Expression* target;
    Expression* value;

    AssignExpr(Operator t_op, Expression* t_target, Expression* t_value) : op(t_op), target(t_target), value(t_value) {}
};

struct IntExpr : Expression {
    int value;
    IntExpr(int t_value) : value(t_value) {}
};

struct FloatExpr : Expression {
    float value;
    FloatExpr(float t_value) : value(t_value) {}
};

struct BoolExpr : Expression {
    bool value;
    BoolExpr(bool t_value) : value(t_value) {}
};

struct CharExpr : Expression {
    char value;
    CharExpr(char t_value) : value(t_value) {}
};

struct StringExpr : Expression {
    std::string value;
    StringExpr(std::string t_value) : value(t_value) {}
};

struct UnaryExpr : Expression {
    Operator op;
    Expression* operand;
    bool isPostfix;

    UnaryExpr(Operator t_op, Expression* t_operand, bool t_isPostfix = false) : op(t_op), operand(t_operand), isPostfix(t_isPostfix) {}
};

struct BinaryExpr : Expression {
    Operator op;
    Expression* left;
    Expression* right;

    BinaryExpr(Operator t_op, Expression* t_left, Expression* t_right) : op(t_op), left(t_left), right(t_right) {}
};

struct CallExpr : Expression {
    std::string callee;
    std::vector<Expression*> arguments;

    CallExpr(std::string t_callee, std::vector<Expression*> t_arguments) : callee(t_callee), arguments(t_arguments) {}
};

struct SpawnExpr : Expression {
    CallExpr* call;

    SpawnExpr(CallExpr* t_call) : call(t_call) {}
};

struct ArrayExpr : Expression {
    std::vector<Expression*> elements;

    ArrayExpr(std::vector<Expression*> t_elements) : elements(t_elements) {}
};

struct IndexExpr : Expression {
    Expression* target;
    Expression* index;

    IndexExpr(Expression* t_target, Expression* t_index) : target(t_target), index(t_index) {}
};

struct BorrowExpr : Expression {
    Expression* target;
    bool isMut;

    BorrowExpr(Expression* t_target, bool t_isMut) : target(t_target), isMut(t_isMut) {}
};

struct DerefExpr : Expression {
    Expression* target;

    DerefExpr(Expression* t_target) : target(t_target) {}
};

// Things that live in memory: variables, array elements and whatever a reference points at
inline bool isPlace(Expression* expr) {
    return dynamic_cast<IdentifierExpr*>(expr) || dynamic_cast<IndexExpr*>(expr) || dynamic_cast<DerefExpr*>(expr);
}
