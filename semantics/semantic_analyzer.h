#pragma once

#include <memory>
#include <string>
#include "scope.h"

class SemanticAnalyzer {
public:
    SemanticAnalyzer();

    void analyzeProgram(Program* t_program);

private:
    [[noreturn]] void error(const std::string& t_message);

    void enterScope();
    void leaveScope();

    void declareFunction(FunctionDef* t_func);
    void analyzeGlobal(VarDeclStmt* t_varDecl);
    void resolveLifetimes(const std::string& t_name, std::vector<Param>& t_params, Type& t_returnType);
    void checkType(const Type& t_type);
    void analyzeFunction(FunctionDef* t_func);
    void analyzeExtern(ExternDecl* t_externDecl);

    void analyzeStatement(Statement* t_stmt);
    void analyzeIf(IfStmt* t_stmt);
    void analyzeWhile(WhileStmt* t_stmt);
    void analyzeFor(ForStmt* t_stmt);
    void analyzeVarDecl(VarDeclStmt* t_varDecl);
    void analyzeReturn(ReturnStmt* t_stmt);
    bool alwaysReturns(Statement* t_stmt);

    Type analyzeExpression(Expression* t_expr);
    Type getExpressionType(Expression* t_expr);
    Type analyzeBinary(BinaryExpr* t_expr);
    Type analyzeUnary(UnaryExpr* t_expr);
    Type analyzeCall(CallExpr* t_expr);
    Type analyzeBuiltin(CallExpr* t_expr);
    Type analyzeSpawn(SpawnExpr* t_expr);
    Type analyzeAssign(AssignExpr* t_expr);
    Type analyzeArray(ArrayExpr* t_expr);
    Type analyzeIndex(IndexExpr* t_expr);
    Type analyzeBorrow(BorrowExpr* t_expr);

    bool isAssignable(const Type& t_from, const Type& t_to);
    void checkMutable(Expression* t_place);

private:
    Type m_currentReturnType;
    Scope* m_currentScope;
    int m_nextId = 1;
    int m_loopDepth = 0;
    int m_currentLine = 0;
};