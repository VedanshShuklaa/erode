//Header file for all the function related AST nodes

#pragma once
#include "item.h"
#include "statement.h"

struct Param {
    Type type;
    std::string name;
    int id = 0;
};

struct FunctionDef : Item {
    std::string name;
    std::vector<Param> params;
    BlockStmt* body;
    Type returnType;

    FunctionDef(std::string t_name, std::vector<Param> t_params, BlockStmt* t_body, Type t_returnType)
        : name(t_name), params(t_params), body(t_body), returnType(t_returnType) {}
};

struct ExternDecl : Item {
    std::string name;
    std::vector<Param> params;
    Type returnType;
    
    ExternDecl(std::string t_name, std::vector<Param> t_params, Type t_returnType)
        : name(t_name), params(t_params), returnType(t_returnType) {}
};
