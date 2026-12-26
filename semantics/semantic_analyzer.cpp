#include "scope.h"
#include <iostream>
#include <cstdlib>
#include "semantic_analyzer.h"
#include "builtins.h"
#include "../parser/parser_helper.h"

SemanticAnalyzer::SemanticAnalyzer() {
    m_currentScope = new Scope();
}

void SemanticAnalyzer::analyzeProgram(Program* program)
{
    // First pass: declare everything at the top level to avoid forward references
    for (auto& item : program->items) {
        m_currentLine = item->line;
        if (auto func = dynamic_cast<FunctionDef*>(item)) {
            declareFunction(func);
        }
        else if (auto externDecl = dynamic_cast<ExternDecl*>(item)) {
            analyzeExtern(externDecl);
        }
        else if (auto varDecl = dynamic_cast<VarDeclStmt*>(item)) {
            analyzeGlobal(varDecl);
        }
        else {
            error("Only functions and variables are allowed at the top level");
        }
    }
    for (auto& item : program->items) {
        if (auto func = dynamic_cast<FunctionDef*>(item)) {
            m_currentLine = func->line;
            analyzeFunction(func);
        }
    }
}

void SemanticAnalyzer::error(const std::string& message) {
    std::cerr << "Semantic Error: line " << m_currentLine << ": " << message << std::endl;
    exit(1);
}

void SemanticAnalyzer::enterScope() {
    m_currentScope = new Scope(m_currentScope);
}

void SemanticAnalyzer::leaveScope() {
    if( !m_currentScope )
        error("Scope not found");
    if( !m_currentScope->parent )
        error("Parent scope not found");
    Scope* old = m_currentScope;
    m_currentScope = m_currentScope->parent;
    delete old;
}

void SemanticAnalyzer::declareFunction(FunctionDef* func)
{
    if (isBuiltin(func->name))
        error(func->name + " is a builtin function");
    if (func->name == "main" && (func->returnType != TypeKind::INT || !func->params.empty()))
        error("main must take no parameters and return int");

    resolveLifetimes(func->name, func->params, func->returnType);

    Symbol sym;
    sym.name = func->name;
    sym.type = func->returnType;
    sym.isFunction = true;
    for (auto& p : func->params) {
        checkType(p.type);
        sym.params.push_back(p.type);
    }
    checkType(func->returnType);
    if (!m_currentScope->insert(sym.name, sym)) {
        error("Redefinition of function " + func->name);
    }
}

// Globals are read-only, a global anyone can change would break the borrow rules
void SemanticAnalyzer::analyzeGlobal(VarDeclStmt* varDecl)
{
    if (varDecl->type.isOwned() || varDecl->type.isRef)
        error("Global " + varDecl->name + " must be an int, float, bool or char");
    
    Expression* value = varDecl->initializer;
    if (auto* unary = dynamic_cast<UnaryExpr*>(value))
        value = unary->operand;
    if (!dynamic_cast<IntExpr*>(value) && !dynamic_cast<FloatExpr*>(value) &&
        !dynamic_cast<BoolExpr*>(value) && !dynamic_cast<CharExpr*>(value))
        error("Global " + varDecl->name + " must be initialized with a literal");
    if (analyzeExpression(varDecl->initializer) != varDecl->type)
        error("Type mismatch in variable declaration");

    Symbol sym;
    sym.name = varDecl->name;
    sym.type = varDecl->type;
    sym.isGlobal = true;
    if (!m_currentScope->insert(sym.name, sym)) {
        error("Redefinition of variable " + varDecl->name);
    }
}

// A returned reference has to come from one of the parameters. With a single
// reference parameter it is obvious which one, otherwise it has to be written down.
void SemanticAnalyzer::resolveLifetimes(const std::string& name, std::vector<Param>& params, Type& returnType)
{
    if (!returnType.isRef)
        return;

    std::vector<Param*> refs;
    for (auto& param : params) {
        if (param.type.isRef)
            refs.push_back(&param);
    }
    if (refs.empty())
        error(name + " returns a reference but has no reference parameter to borrow from");

    if (returnType.lifetime.empty()) {
        if (refs.size() > 1)
            error("Missing lifetime in " + name + ", the returned reference could come from more than one parameter");
        if (refs[0]->type.lifetime.empty())
            refs[0]->type.lifetime = "_";
        returnType.lifetime = refs[0]->type.lifetime;
        return;
    }

    for (auto* ref : refs) {
        if (ref->type.lifetime == returnType.lifetime)
            return;
    }
    error("Unknown lifetime '" + returnType.lifetime + " in return type of " + name);
}

void SemanticAnalyzer::checkType(const Type& type)
{
    if (type.isArray && (type.kind == TypeKind::STRING || type.kind == TypeKind::THREAD))
        error("Arrays can only hold int, float, bool or char");
}

void SemanticAnalyzer::analyzeFunction(FunctionDef* func)
{
    enterScope();
    m_currentReturnType = func->returnType;
    for (auto& param : func->params) {
        param.id = m_nextId++;
        Symbol sym;
        sym.name = param.name;
        sym.type = param.type;
        sym.id = param.id;
        if( !m_currentScope->insert(sym.name, sym) ) {
            error("Redefinition of parameter " + param.name);
        }
    }
    for (auto& stmt : func->body->statements) {
        analyzeStatement(stmt);
    }
    leaveScope();

    if (func->returnType != TypeKind::VOID && func->name != "main" && !alwaysReturns(func->body)) {
        m_currentLine = func->line;
        error("Function " + func->name + " does not return a value on every path");
    }
}

void SemanticAnalyzer::analyzeExtern(ExternDecl* externDecl)
{
    if (m_currentScope->parent != nullptr)
        error("External declarations must be at the top level");
    
    if (isBuiltin(externDecl->name))
        error(externDecl->name + " is a builtin function");
    if (externDecl->returnType.isRef || externDecl->returnType.isArray || externDecl->returnType == TypeKind::THREAD)
        error("External function " + externDecl->name + " cannot return " + type_to_string(externDecl->returnType));

    Symbol sym;
    sym.name = externDecl->name;
    sym.isFunction = true;
    sym.isExtern = true;
    for (auto& param : externDecl->params) {
        checkType(param.type);
        if (param.type == TypeKind::THREAD || (param.type.isArray && !param.type.isRef))
            error("Cannot pass " + type_to_string(param.type) + " to an external function");
        sym.params.push_back(param.type);
    }
    sym.type = externDecl->returnType;
    if( !m_currentScope->insert(sym.name, sym) ) {
        error("Redefinition of external declaration " + externDecl->name);
    }
}

void SemanticAnalyzer::analyzeIf(IfStmt* stmt)
{
    Type condType = analyzeExpression(stmt->condition);
    if (condType != TypeKind::BOOL)
        error("Condition of if statement must be a boolean");
    
    enterScope();
    for (auto& s : stmt->thenBlock->statements) {
        analyzeStatement(s);
    }
    leaveScope();
    
    if (stmt->elseBlock) {
        if(auto* b = dynamic_cast<BlockStmt*>(stmt->elseBlock)) {
            enterScope();
            for (auto& s : b->statements) {
                analyzeStatement(s);
            }
            leaveScope();
        } else if(auto* i = dynamic_cast<IfStmt*>(stmt->elseBlock)) {
            analyzeIf(i);
        }
    }
}

void SemanticAnalyzer::analyzeWhile(WhileStmt* stmt)
{
    Type condType = analyzeExpression(stmt->condition);
    if (condType != TypeKind::BOOL)
        error("Condition of while statement must be a boolean");
    
    m_loopDepth++;
    enterScope();
    for (auto& s : stmt->body->statements) {
        analyzeStatement(s);
    }
    leaveScope();
    m_loopDepth--;
}

void SemanticAnalyzer::analyzeFor(ForStmt* stmt)
{
    enterScope();
    
    if (stmt->init) {
        analyzeStatement(stmt->init);
    }
    
    if (stmt->condition) {
        Type condType = analyzeExpression(stmt->condition);
        if (condType != TypeKind::BOOL)
            error("Condition of for statement must be a boolean");
    }
    
    if (stmt->increment) {
        analyzeExpression(stmt->increment);
    }
    
    m_loopDepth++;
    for (auto& s : stmt->body->statements) {
        analyzeStatement(s);
    }
    m_loopDepth--;
    
    leaveScope();
}

void SemanticAnalyzer::analyzeVarDecl(VarDeclStmt* varDecl)
{
    checkType(varDecl->type);
    if (varDecl->initializer) {
        Type initType = analyzeExpression(varDecl->initializer);
        if (!isAssignable(initType, varDecl->type))
            error("Type mismatch in variable declaration");
    }
    varDecl->id = m_nextId++;

    Symbol sym;
    sym.name = varDecl->name;
    sym.type = varDecl->type;
    sym.id = varDecl->id;
    if( !m_currentScope->insert(sym.name, sym) ) {
        error("Redefinition of variable " + varDecl->name);
    }
}

void SemanticAnalyzer::analyzeReturn(ReturnStmt* stmt)
{
    if (!stmt->value) {
        if (m_currentReturnType != TypeKind::VOID)
            error("Return statement expected");
        return;
    }
    if (m_currentReturnType == TypeKind::VOID)
        error("Function does not return a value");
    Type returnType = analyzeExpression(stmt->value);
    if (!isAssignable(returnType, m_currentReturnType))
        error("Type mismatch in return statement");
}

bool SemanticAnalyzer::alwaysReturns(Statement* stmt)
{
    if (dynamic_cast<ReturnStmt*>(stmt))
        return true;
    if (auto* block = dynamic_cast<BlockStmt*>(stmt)) {
        for (auto& s : block->statements) {
            if (alwaysReturns(s))
                return true;
        }
    }
    if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        return ifStmt->elseBlock && alwaysReturns(ifStmt->thenBlock) && alwaysReturns(ifStmt->elseBlock);
    }
    return false;
}

void SemanticAnalyzer::analyzeStatement(Statement* stmt)
{
    if (stmt->line)
        m_currentLine = stmt->line;

    if (auto ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        analyzeIf(ifStmt);
    }
    else if (auto whileStmt = dynamic_cast<WhileStmt*>(stmt)) {
        analyzeWhile(whileStmt);
    }
    else if (auto forStmt = dynamic_cast<ForStmt*>(stmt)) {
        analyzeFor(forStmt);
    }
    else if (auto exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        analyzeExpression(exprStmt->expr);
    }
    else if (auto varDecl = dynamic_cast<VarDeclStmt*>(stmt)) {
        analyzeVarDecl(varDecl);
    }
    else if (auto returnStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        analyzeReturn(returnStmt);
    } 
    else if (dynamic_cast<BreakStmt*>(stmt) || dynamic_cast<ContinueStmt*>(stmt)) {
        if (m_loopDepth == 0)
            error("break and continue can only be used inside a loop");
    }
    else if (auto blockStmt = dynamic_cast<BlockStmt*>(stmt)) {
        enterScope();
        for (auto& s : blockStmt->statements) {
            analyzeStatement(s);
        }
        leaveScope();
    }
}

bool SemanticAnalyzer::isAssignable(const Type& from, const Type& to)
{
    if (from == to)
        return from != TypeKind::VOID;
    // &mut can be used where & is expected, but not the other way around
    if (from.isRef && to.isRef)
        return from.isMut && from.pointee() == to.pointee();
    // An empty array fits any array type
    return from.isArray && from.kind == TypeKind::VOID && to.isArray && !to.isRef;
}

// Makes sure we are allowed to write to the given place
void SemanticAnalyzer::checkMutable(Expression* place)
{
    if (auto* e = dynamic_cast<IdentifierExpr*>(place)) {
        auto sym = m_currentScope->lookup(e->name);
        if (sym && sym->isGlobal)
            error("Cannot change global " + e->name);
    }
    else if (auto* e = dynamic_cast<DerefExpr*>(place)) {
        if (!e->target->type.isMut)
            error("Cannot change a value through a shared reference, use &mut");
    }
    else if (auto* e = dynamic_cast<IndexExpr*>(place)) {
        if (!e->target->type.isArray)
            error("Characters of a string cannot be changed");
        if (e->target->type.isRef && !e->target->type.isMut)
            error("Cannot change a value through a shared reference, use &mut");
    }
}

Type SemanticAnalyzer::analyzeExpression(Expression* expr)
{
    expr->type = getExpressionType(expr);
    return expr->type;
}

Type SemanticAnalyzer::getExpressionType(Expression* expr)
{
    if (dynamic_cast<IntExpr*>(expr)) return TypeKind::INT;
    if (dynamic_cast<FloatExpr*>(expr)) return TypeKind::FLOAT;
    if (dynamic_cast<BoolExpr*>(expr)) return TypeKind::BOOL;
    if (dynamic_cast<StringExpr*>(expr)) return TypeKind::STRING;
    if (dynamic_cast<CharExpr*>(expr)) return TypeKind::CHAR;
    
    if (auto e = dynamic_cast<IdentifierExpr*>(expr)) {
        if (auto sym = m_currentScope->lookup(e->name)) {
            if (sym->isFunction)
                error("Function " + e->name + " cannot be used as a value");
            e->id = sym->id;
            return sym->type;
        }
        error("Undefined variable " + e->name);
    }
    
    if (auto e = dynamic_cast<BinaryExpr*>(expr)) return analyzeBinary(e);
    if (auto e = dynamic_cast<UnaryExpr*>(expr)) return analyzeUnary(e);
    if (auto e = dynamic_cast<CallExpr*>(expr)) return analyzeCall(e);
    if (auto e = dynamic_cast<SpawnExpr*>(expr)) return analyzeSpawn(e);
    if (auto e = dynamic_cast<AssignExpr*>(expr)) return analyzeAssign(e);
    if (auto e = dynamic_cast<ArrayExpr*>(expr)) return analyzeArray(e);
    if (auto e = dynamic_cast<IndexExpr*>(expr)) return analyzeIndex(e);
    if (auto e = dynamic_cast<BorrowExpr*>(expr)) return analyzeBorrow(e);

    if (auto e = dynamic_cast<DerefExpr*>(expr)) {
        Type targetType = analyzeExpression(e->target);
        if (!targetType.isRef)
            error("Only references can be dereferenced");
        return targetType.pointee();
    }

    error("Invalid expression");
}

Type SemanticAnalyzer::analyzeBinary(BinaryExpr* e)
{
    Type leftType = analyzeExpression(e->left);
    Type rightType = analyzeExpression(e->right);

    if (e->op == Operator::AndAnd || e->op == Operator::OrOr) {
        if (leftType != TypeKind::BOOL || rightType != TypeKind::BOOL)
            error("Logical operators require boolean operands");
        return TypeKind::BOOL;
    }

    bool isEquality = e->op == Operator::EqualEqual || e->op == Operator::NotEqual;
    bool isComparison = isEquality ||
        e->op == Operator::Less || e->op == Operator::Greater ||
        e->op == Operator::LessEqual || e->op == Operator::GreaterEqual;

    if (leftType != rightType)
        error(isComparison ? "Type mismatch in comparison expression" : "Type mismatch in binary expression");
    if (leftType.isRef)
        error(std::string("Operator ") + to_string(e->op) + " needs values, use * to read through the reference");

    bool isNumber = leftType == TypeKind::INT || leftType == TypeKind::FLOAT || leftType == TypeKind::CHAR;
    bool isString = leftType == TypeKind::STRING;
    bool isValid = isNumber;
    if (isEquality)
        isValid = isNumber || isString || leftType == TypeKind::BOOL;
    else if (isComparison || e->op == Operator::Plus)
        isValid = isNumber || isString;
    else if (e->op == Operator::Modulo)
        isValid = leftType == TypeKind::INT;

    if (!isValid)
        error(std::string("Operator ") + to_string(e->op) + " does not work on " + type_to_string(leftType));

    // Comparison operators return bool
    if (isComparison)
        return TypeKind::BOOL;
    return leftType;
}

Type SemanticAnalyzer::analyzeUnary(UnaryExpr* e)
{
    Type operandType = analyzeExpression(e->operand);
    if (e->op == Operator::Not) {
        if (operandType != TypeKind::BOOL)
            error("Operand of '!' must be a boolean");
        return TypeKind::BOOL;
    }
    if (e->op == Operator::Minus) {
        if (operandType != TypeKind::INT && operandType != TypeKind::FLOAT)
            error("Operand of unary '-' must be numeric");
        return operandType;
    }
    if (operandType != TypeKind::INT)
        error("Operand of increment/decrement must be an integer");
    checkMutable(e->operand);
    return TypeKind::INT;
}

Type SemanticAnalyzer::analyzeCall(CallExpr* e)
{
    if (isBuiltin(e->callee))
        return analyzeBuiltin(e);

    auto func = m_currentScope->lookup(e->callee);
    if (!func)
        error("Undefined function " + e->callee);
    if (!func->isFunction)
        error("Call to non-function " + e->callee);
    if (func->params.size() != e->arguments.size())
        error("Argument count mismatch in function call");
    for (size_t i = 0; i < e->arguments.size(); i++) {
        Type argType = analyzeExpression(e->arguments[i]);
        if (!isAssignable(argType, func->params[i])) {
            error("Argument type mismatch in function call");
        }
    }
    return func->type;
}

Type SemanticAnalyzer::analyzeBuiltin(CallExpr* e)
{
    size_t expected = 1;
    if (e->callee == "input")
        expected = 0;
    if (e->callee == "push")
        expected = 2;
    if (e->arguments.size() != expected)
        error("Argument count mismatch in call to " + e->callee);

    if (e->callee == "input")
        return TypeKind::STRING;

    Type argType = analyzeExpression(e->arguments[0]);
    Type valueType = argType.pointee();
    bool isPlain = !valueType.isArray && valueType != TypeKind::VOID && valueType != TypeKind::THREAD;

    if (e->callee == "print" || e->callee == "println") {
        if (isPlain)
            return TypeKind::VOID;
    }
    else if (e->callee == "to_string") {
        if (isPlain)
            return TypeKind::STRING;
    }
    else if (e->callee == "to_int") {
        if (isPlain)
            return TypeKind::INT;
    }
    else if (e->callee == "to_float") {
        if (isPlain)
            return TypeKind::FLOAT;
    }
    else if (e->callee == "len") {
        if (valueType.isArray || valueType == TypeKind::STRING)
            return TypeKind::INT;
    }
    else if (e->callee == "clone") {
        if ((valueType.isArray && valueType.kind != TypeKind::VOID) || valueType == TypeKind::STRING)
            return valueType;
    }
    else if (e->callee == "join") {
        if (argType == TypeKind::THREAD)
            return TypeKind::INT;
    }
    else {
        // push and pop change the array, so they need a mutable reference
        if (!argType.isArray || !argType.isMut)
            error(e->callee + " expects a mutable reference to an array, like &mut numbers");
        if (e->callee == "pop")
            return valueType.kind;
        if (analyzeExpression(e->arguments[1]) != valueType.kind)
            error("Type mismatch in push");
        return TypeKind::VOID;
    }
    error("Cannot call " + e->callee + " with " + type_to_string(argType));
}

Type SemanticAnalyzer::analyzeSpawn(SpawnExpr* e)
{
    auto func = m_currentScope->lookup(e->call->callee);
    if (!func || !func->isFunction || func->isExtern)
        error("Can only spawn functions defined with def");
    Type returnType = analyzeExpression(e->call);
    if (returnType != TypeKind::VOID && returnType != TypeKind::INT)
        error("A thread can only return int or nothing");
    // The thread may outlive this function, so it has to own its data
    for (auto& param : func->params) {
        if (param.isRef)
            error("Cannot pass a reference to a thread, move or clone the value instead");
    }
    return TypeKind::THREAD;
}

Type SemanticAnalyzer::analyzeAssign(AssignExpr* e)
{
    if (auto* ident = dynamic_cast<IdentifierExpr*>(e->target)) {
        auto sym = m_currentScope->lookup(ident->name);
        if (sym && sym->isFunction)
            error("Cannot assign to function " + ident->name);
    }
    Type targetType = analyzeExpression(e->target);
    Type valueType = analyzeExpression(e->value);
    checkMutable(e->target);

    if (!isAssignable(valueType, targetType))
        error("Type mismatch in assignment");
    if (e->op != Operator::Equal) {
        bool isNumber = targetType == TypeKind::INT || targetType == TypeKind::FLOAT;
        bool isAppend = targetType == TypeKind::STRING && e->op == Operator::PlusEqual;
        if (!isNumber && !isAppend)
            error(std::string("Operator ") + to_string(e->op) + " does not work on " + type_to_string(targetType));
    }

    // The value was moved into the target, so there is nothing left to pass on
    if (targetType.isOwned() || targetType.isRef)
        return TypeKind::VOID;
    return targetType;
}

Type SemanticAnalyzer::analyzeArray(ArrayExpr* e)
{
    Type type;
    for (auto& element : e->elements) {
        Type elementType = analyzeExpression(element);
        if (elementType.isRef || elementType.isOwned() || elementType == TypeKind::VOID)
            error("Arrays can only hold int, float, bool or char");
        if (type.kind != TypeKind::VOID && type.kind != elementType.kind)
            error("All elements of an array must have the same type");
        type.kind = elementType.kind;
    }
    type.isArray = true;
    return type;
}

Type SemanticAnalyzer::analyzeIndex(IndexExpr* e)
{
    Type targetType = analyzeExpression(e->target);
    if (analyzeExpression(e->index) != TypeKind::INT)
        error("Index must be an integer");
    if (targetType.isArray)
        return targetType.kind;
    if (targetType.kind == TypeKind::STRING)
        return TypeKind::CHAR;
    error("Only arrays and strings can be indexed");
}

Type SemanticAnalyzer::analyzeBorrow(BorrowExpr* e)
{
    Type type = analyzeExpression(e->target);
    if (type.isRef)
        error("Cannot borrow a reference, use & together with * to borrow what it points to");
    if (auto* index = dynamic_cast<IndexExpr*>(e->target)) {
        if (!index->target->type.isArray)
            error("Cannot borrow a single character of a string");
    }
    if (e->isMut)
        checkMutable(e->target);
    type.isRef = true;
    type.isMut = e->isMut;
    return type;
}
