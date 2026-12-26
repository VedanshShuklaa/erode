#pragma once
#include "../ast/program.h"
#include "../ast/function.h"
#include "../ast/statement.h"
#include "../ast/expression.h"
#include <algorithm>
#include <llvm-18/llvm/IR/Instructions.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Verifier.h>
#include <map>
#include <string>
#include <memory>

struct Variable {
    llvm::AllocaInst* alloca;
    Type type;
};

struct LoopBlocks {
    llvm::BasicBlock* breakBlock;
    llvm::BasicBlock* continueBlock;
    size_t scopeDepth;
};

class CodeGen {
    std::unique_ptr<llvm::LLVMContext> context;
    std::unique_ptr<llvm::IRBuilder<>> builder;
    std::unique_ptr<llvm::Module> module;

    std::vector<std::map<std::string, Variable>> namedValues;
    std::vector<LoopBlocks> loops;
    std::map<std::string, ExternDecl*> externs;

    llvm::Function* currentFunction; 

    llvm::Type* getLLVMType(const Type& type);
    llvm::Value* getElementSize(const Type& type);
    llvm::Value* callRuntime(const std::string& name, llvm::Type* returnType, std::vector<llvm::Value*> args);

    llvm::AllocaInst* createEntryBlockAlloca(llvm::Function* func, 
                                             const std::string& varName, 
                                             llvm::Type* type);

    // Code generation methods for each AST node type
    void generateProgram(Program* program);
    void generateGlobal(VarDeclStmt* varDecl);
    llvm::Function* declareFunction(FunctionDef* func);
    llvm::Function* generateFunction(FunctionDef* func);
    llvm::Function* generateExtern(ExternDecl* ext);
    void generateStatement(Statement* stmt);
    void generateBlock(BlockStmt* block, bool newScope = true);
    llvm::Value* generateExpression(Expression* expr);
    
    // Specific statement generators
    void generateVarDecl(VarDeclStmt* stmt);
    void generateReturn(ReturnStmt* stmt);
    void generateDiscarded(Expression* expr);
    void generateIf(IfStmt* stmt);
    void generateWhile(WhileStmt* stmt);
    void generateFor(ForStmt* stmt);
    
    // Specific expression generators
    llvm::Value* generateBinaryExpr(BinaryExpr* expr);
    llvm::Value* generateUnaryExpr(UnaryExpr* expr);
    llvm::Value* generateCallExpr(CallExpr* expr);
    llvm::Value* generateAssignExpr(AssignExpr* expr);
    llvm::Value* generateIdentifier(IdentifierExpr* expr);
    llvm::Value* generateLogical(BinaryExpr* expr);
    llvm::Value* generateStringExpr(BinaryExpr* expr);
    llvm::Value* generateOperation(Operator op, llvm::Value* left, llvm::Value* right);
    llvm::Value* generateBuiltin(CallExpr* expr);
    llvm::Value* generateSpawn(SpawnExpr* expr);
    llvm::Value* generateArray(ArrayExpr* expr);
    llvm::Value* generateIndex(IndexExpr* expr);

    // Ownership
    llvm::Value* generateAddress(Expression* place);
    llvm::Value* generateMove(Expression* expr);
    llvm::Value* generateLook(Expression* expr);
    void generateDrop(const Type& type, llvm::Value* value);
    void dropTemporary(Expression* expr, llvm::Value* value);
    void dropScopes(size_t depth);

    // Scope management
    void pushScope();
    void popScope();
    Variable* findVariable(const std::string& name);

public:
    CodeGen();
    void generate(Program* program);
    void dump();  // Print the generated IR
    llvm::Module* getModule() { return module.get(); }
};