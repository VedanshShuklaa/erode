// codegen.cpp
#include "codegen.h"
#include "../semantics/builtins.h"
#include "../parser/parser_helper.h"
#include <llvm/IR/Constants.h>
#include <llvm/Support/raw_ostream.h>
#include <iostream>
#include <stdexcept>

CodeGen::CodeGen() {
    // Initialize LLVM components
    context = std::make_unique<llvm::LLVMContext>();
    module = std::make_unique<llvm::Module>("my_module", *context);
    builder = std::make_unique<llvm::IRBuilder<>>(*context);
    currentFunction = nullptr;
    
    // Start with global scope
    pushScope();
}

// Convert lexer provided typekind to LLVM types
llvm::Type* CodeGen::getLLVMType(const Type& type) {
    // References point at a variable, owned values point at the heap
    if (type.isRef || type.isOwned()) {
        return llvm::PointerType::getUnqual(*context);
    }
    switch (type.kind) {
        case TypeKind::INT:
            return llvm::Type::getInt32Ty(*context);
        case TypeKind::FLOAT:
            return llvm::Type::getFloatTy(*context);
        case TypeKind::BOOL:
            return llvm::Type::getInt1Ty(*context);
        case TypeKind::CHAR:
            return llvm::Type::getInt8Ty(*context);
        case TypeKind::VOID:
            return llvm::Type::getVoidTy(*context);
        default:
            std::cerr << "Unknown type kind\n";
            return nullptr;
    }
}

llvm::Value* CodeGen::getElementSize(const Type& type) {
    return builder->getInt32(module->getDataLayout().getTypeAllocSize(getLLVMType(type.kind)));
}

// Call a function from runtime/runtime.c, declaring it the first time
llvm::Value* CodeGen::callRuntime(const std::string& name, llvm::Type* returnType, std::vector<llvm::Value*> args) {
    std::vector<llvm::Type*> argTypes;
    for (llvm::Value*& arg : args) {
        // C passes small types as int
        if (arg->getType()->isIntegerTy(1))
            arg = builder->CreateZExt(arg, builder->getInt32Ty());
        else if (arg->getType()->isIntegerTy(8))
            arg = builder->CreateSExt(arg, builder->getInt32Ty());
        argTypes.push_back(arg->getType());
    }
    auto* funcType = llvm::FunctionType::get(returnType, argTypes, false);
    return builder->CreateCall(module->getOrInsertFunction(name, funcType), args);
}

// Create a stack allocation in the entry block of a function
llvm::AllocaInst* CodeGen::createEntryBlockAlloca(llvm::Function* func,
                                                   const std::string& varName,
                                                   llvm::Type* type) {
    llvm::IRBuilder<> tmpBuilder(&func->getEntryBlock(), 
                                 func->getEntryBlock().begin());
    return tmpBuilder.CreateAlloca(type, nullptr, varName);
}

// Scope management
void CodeGen::pushScope() {
    namedValues.push_back(std::map<std::string, Variable>());
}

void CodeGen::popScope() {
    if (!namedValues.empty()) {
        // After a return, break or continue everything is already dropped
        if (!builder->GetInsertBlock()->getTerminator()) {
            dropScopes(namedValues.size() - 1);
        }
        namedValues.pop_back();
    }
}

Variable* CodeGen::findVariable(const std::string& name) {
    for (auto it = namedValues.rbegin(); it != namedValues.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) {
            return &found->second;
        }
    }
    return nullptr;
}

// Free everything owned by the scopes from depth upwards
void CodeGen::dropScopes(size_t depth) {
    for (size_t i = namedValues.size(); i > depth; i--) {
        for (auto& [name, var] : namedValues[i - 1]) {
            if (var.type.isOwned()) {
                llvm::Value* value = builder->CreateLoad(var.alloca->getAllocatedType(), var.alloca, name);
                generateDrop(var.type, value);
            }
        }
    }
}

void CodeGen::generateDrop(const Type& type, llvm::Value* value) {
    std::string name = "erode_string_drop";
    if (type.isArray)
        name = "erode_array_drop";
    else if (type.kind == TypeKind::THREAD)
        name = "erode_thread_drop";
    callRuntime(name, builder->getVoidTy(), {value});
}

// Owned values that never made it into a variable have to be freed right after use
void CodeGen::dropTemporary(Expression* expr, llvm::Value* value) {
    if (expr->type.isOwned() && !isPlace(expr)) {
        generateDrop(expr->type, value);
    }
}

// Moving out of a variable leaves NULL behind, so dropping it later does nothing
llvm::Value* CodeGen::generateMove(Expression* expr) {
    llvm::Value* value = generateExpression(expr);
    if (expr->type.isOwned() && isPlace(expr)) {
        builder->CreateStore(llvm::Constant::getNullValue(value->getType()), generateAddress(expr));
    }
    return value;
}

// Get the value without taking it, reading through references
llvm::Value* CodeGen::generateLook(Expression* expr) {
    llvm::Value* value = generateExpression(expr);
    if (expr->type.isRef) {
        return builder->CreateLoad(getLLVMType(expr->type.pointee()), value, "deref");
    }
    return value;
}

llvm::Value* CodeGen::generateAddress(Expression* place) {
    if (auto* ident = dynamic_cast<IdentifierExpr*>(place)) {
        if (Variable* var = findVariable(ident->name)) {
            return var->alloca;
        }
        return module->getNamedGlobal(ident->name);
    }
    if (auto* deref = dynamic_cast<DerefExpr*>(place)) {
        return generateExpression(deref->target);
    }
    auto* index = dynamic_cast<IndexExpr*>(place);
    llvm::Value* indexValue = generateExpression(index->index);
    llvm::Value* array = generateLook(index->target);
    callRuntime("erode_array_check", builder->getVoidTy(), {array, indexValue});
    return builder->CreateGEP(getLLVMType(index->type), array, indexValue, "element");
}

void CodeGen::dump() {
    module->print(llvm::outs(), nullptr);
}

void CodeGen::generate(Program* program) {
    generateProgram(program);
    
    std::string errStr;
    llvm::raw_string_ostream os(errStr);
    if (llvm::verifyModule(*module, &os)) {
        throw std::runtime_error("Module verification failed:\n" + os.str());
    }
}

void CodeGen::generateProgram(Program* program) {
    // First pass: declare everything so functions can be used before they are defined
    for (Item* item : program->items) {
        if (auto* ext = dynamic_cast<ExternDecl*>(item)) {
            generateExtern(ext);
        } else if (auto* func = dynamic_cast<FunctionDef*>(item)) {
            declareFunction(func);
        } else if (auto* varDecl = dynamic_cast<VarDeclStmt*>(item)) {
            generateGlobal(varDecl);
        }
    }
    
    // Second pass: generate all functions
    for (Item* item : program->items) {
        if (auto* func = dynamic_cast<FunctionDef*>(item)) {
            generateFunction(func);
        }
    }
}

void CodeGen::generateGlobal(VarDeclStmt* varDecl) {
    auto* value = llvm::cast<llvm::Constant>(generateExpression(varDecl->initializer));
    new llvm::GlobalVariable(
        *module,
        value->getType(),
        true,
        llvm::GlobalValue::InternalLinkage,
        value,
        varDecl->name
    );
}

llvm::Function* CodeGen::generateExtern(ExternDecl* ext) {
    std::vector<llvm::Type*> paramTypes;
    for (const Param& param : ext->params) {
        paramTypes.push_back(getLLVMType(param.type));
    }
    
    llvm::Type* returnType = getLLVMType(ext->returnType);
    llvm::FunctionType* funcType = llvm::FunctionType::get(
        returnType,
        paramTypes,
        false
    );
    
    llvm::Function* func = llvm::Function::Create(
        funcType,
        llvm::Function::ExternalLinkage,
        ext->name,
        module.get()
    );
    
    unsigned idx = 0;
    for (auto& arg : func->args()) {
        arg.setName(ext->params[idx++].name);
    }
    
    externs[ext->name] = ext;
    return func;
}

llvm::Function* CodeGen::declareFunction(FunctionDef* funcDef) {
    std::vector<llvm::Type*> paramTypes;
    for (const Param& param : funcDef->params) {
        paramTypes.push_back(getLLVMType(param.type));
    }
    
    llvm::Type* returnType = getLLVMType(funcDef->returnType);
    llvm::FunctionType* funcType = llvm::FunctionType::get(
        returnType,
        paramTypes,
        false
    );
    
    // Only main is visible outside, so names like "write" cannot clash with C
    llvm::Function* func = llvm::Function::Create(
        funcType,
        funcDef->name == "main" ? llvm::Function::ExternalLinkage : llvm::Function::InternalLinkage,
        funcDef->name,
        module.get()
    );
    
    unsigned idx = 0;
    for (auto& arg : func->args()) {
        arg.setName(funcDef->params[idx++].name);
    }
    
    return func;
}

llvm::Function* CodeGen::generateFunction(FunctionDef* funcDef) {
    llvm::Function* func = module->getFunction(funcDef->name);
    
    llvm::BasicBlock* entryBlock = llvm::BasicBlock::Create(
        *context,
        "entry",
        func
    );
    builder->SetInsertPoint(entryBlock);
    
    currentFunction = func;
    
    pushScope();
    
    unsigned idx = 0;
    for (auto& arg : func->args()) {
        llvm::AllocaInst* alloca = createEntryBlockAlloca(
            func,
            arg.getName().str(),
            arg.getType()
        );
        
        builder->CreateStore(&arg, alloca);
        namedValues.back()[arg.getName().str()] = {alloca, funcDef->params[idx++].type};
    }
    
    generateBlock(funcDef->body, false);
    popScope();
    
    llvm::BasicBlock* currentBlock = builder->GetInsertBlock();
    if (!currentBlock->getTerminator()) {
        if (funcDef->returnType == TypeKind::VOID) {
            builder->CreateRetVoid();
        } else {
            llvm::Type* retType = getLLVMType(funcDef->returnType);
            builder->CreateRet(llvm::Constant::getNullValue(retType));
        }
    }
    
    currentFunction = nullptr;
    
    std::string errStr;
    llvm::raw_string_ostream os(errStr);
    if (llvm::verifyFunction(*func, &os)) {
        std::cerr << "Error in function " << funcDef->name << ":\n" 
                  << os.str() << std::endl;
        func->print(llvm::errs());
    }
    
    return func;
}

void CodeGen::generateBlock(BlockStmt* block, bool newScope) {
    if (newScope) {
        pushScope();
    }
    
    for (Statement* stmt : block->statements) {
        generateStatement(stmt);
        
        if (builder->GetInsertBlock()->getTerminator()) {
            break;
        }
    }
    
    if (newScope) {
        popScope();
    }
}

void CodeGen::generateStatement(Statement* stmt) {
    if (auto* varDecl = dynamic_cast<VarDeclStmt*>(stmt)) {
        generateVarDecl(varDecl);
    }
    else if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        generateDiscarded(exprStmt->expr);
    }
    else if (auto* retStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        generateReturn(retStmt);
    }
    else if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        generateIf(ifStmt);
    }
    else if (auto* whileStmt = dynamic_cast<WhileStmt*>(stmt)) {
        generateWhile(whileStmt);
    }
    else if (auto* forStmt = dynamic_cast<ForStmt*>(stmt)) {
        generateFor(forStmt);
    }
    else if (auto* blockStmt = dynamic_cast<BlockStmt*>(stmt)) {
        generateBlock(blockStmt, true);
    }
    else if (dynamic_cast<BreakStmt*>(stmt)) {
        dropScopes(loops.back().scopeDepth);
        builder->CreateBr(loops.back().breakBlock);
    }
    else if (dynamic_cast<ContinueStmt*>(stmt)) {
        dropScopes(loops.back().scopeDepth);
        builder->CreateBr(loops.back().continueBlock);
    }
}

void CodeGen::generateDiscarded(Expression* expr) {
    llvm::Value* value = generateExpression(expr);
    dropTemporary(expr, value);
}

void CodeGen::generateVarDecl(VarDeclStmt* stmt) {
    llvm::Type* type = getLLVMType(stmt->type);
    llvm::AllocaInst* alloca = createEntryBlockAlloca(
        currentFunction,
        stmt->name,
        type
    );
    
    if (stmt->initializer) {
        llvm::Value* initVal = generateMove(stmt->initializer);
        builder->CreateStore(initVal, alloca);
    } else if (stmt->type.isOwned()) {
        builder->CreateStore(llvm::Constant::getNullValue(type), alloca);
    }
    
    namedValues.back()[stmt->name] = {alloca, stmt->type};
}

void CodeGen::generateReturn(ReturnStmt* stmt) {
    if (stmt->value) {
        llvm::Value* retVal = generateMove(stmt->value);
        dropScopes(1);
        builder->CreateRet(retVal);
    } else {
        dropScopes(1);
        builder->CreateRetVoid();
    }
}

void CodeGen::generateIf(IfStmt* stmt) {
    llvm::Value* condValue = generateExpression(stmt->condition);
    
    // Convert to i1 if needed (comparison results are already i1)
    if (condValue->getType()->isIntegerTy(32)) {
        condValue = builder->CreateICmpNE(
            condValue,
            llvm::ConstantInt::get(*context, llvm::APInt(32, 0)),
            "ifcond"
        );
    } else if (!condValue->getType()->isIntegerTy(1)) {
        condValue = builder->CreateICmpNE(
            condValue,
            llvm::Constant::getNullValue(condValue->getType()),
            "ifcond"
        );
    }
    
    // Create blocks - initially without parent function for else and merge
    llvm::BasicBlock* thenBlock = llvm::BasicBlock::Create(
        *context, "then", currentFunction
    );
    llvm::BasicBlock* elseBlock = nullptr;
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(*context, "ifcont");
    
    if (stmt->elseBlock) {
        elseBlock = llvm::BasicBlock::Create(*context, "else");
        builder->CreateCondBr(condValue, thenBlock, elseBlock);
    } else {
        builder->CreateCondBr(condValue, thenBlock, mergeBlock);
    }
    
    // Generate then block
    builder->SetInsertPoint(thenBlock);
    generateBlock(stmt->thenBlock, true);
    if (!builder->GetInsertBlock()->getTerminator()) {
        builder->CreateBr(mergeBlock);
    }
    
    // Generate else block if it exists
    if (stmt->elseBlock) {
        // Insert else block into function (LLVM 16+ compatible)
        elseBlock->insertInto(currentFunction);
        builder->SetInsertPoint(elseBlock);

        // If the next statement is an if statement, generate it, else generate the block
        if(auto* b = dynamic_cast<BlockStmt*>(stmt->elseBlock)) {
            generateBlock(b, true);
        } else if(auto* i = dynamic_cast<IfStmt*>(stmt->elseBlock)) {
            generateIf(i);
        }
        
        if (!builder->GetInsertBlock()->getTerminator()) {
            builder->CreateBr(mergeBlock);
        }
    }
    
    // Insert merge block into function
    mergeBlock->insertInto(currentFunction);
    builder->SetInsertPoint(mergeBlock);
}

void CodeGen::generateWhile(WhileStmt* stmt) {
    llvm::BasicBlock* condBlock = llvm::BasicBlock::Create(
        *context, "whilecond", currentFunction
    );
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(*context, "whilebody");
    llvm::BasicBlock* afterBlock = llvm::BasicBlock::Create(*context, "afterwhile");
    
    builder->CreateBr(condBlock);
    
    // Generate condition block
    builder->SetInsertPoint(condBlock);
    llvm::Value* condValue = generateExpression(stmt->condition);
    
    // Convert to i1 if needed
    if (condValue->getType()->isIntegerTy(32)) {
        condValue = builder->CreateICmpNE(
            condValue,
            llvm::ConstantInt::get(*context, llvm::APInt(32, 0)),
            "whilecond"
        );
    } else if (!condValue->getType()->isIntegerTy(1)) {
        condValue = builder->CreateICmpNE(
            condValue,
            llvm::Constant::getNullValue(condValue->getType()),
            "whilecond"
        );
    }
    builder->CreateCondBr(condValue, bodyBlock, afterBlock);
    
    // Generate body block
    bodyBlock->insertInto(currentFunction);
    builder->SetInsertPoint(bodyBlock);
    loops.push_back({afterBlock, condBlock, namedValues.size()});
    generateBlock(stmt->body, true);
    loops.pop_back();
    if (!builder->GetInsertBlock()->getTerminator()) {
        builder->CreateBr(condBlock);
    }
    
    // Continue with after block
    afterBlock->insertInto(currentFunction);
    builder->SetInsertPoint(afterBlock);
}

void CodeGen::generateFor(ForStmt* stmt) {
    pushScope();
    
    // Generate initialization
    if (stmt->init) {
        generateStatement(stmt->init);
    }
    
    llvm::BasicBlock* condBlock = llvm::BasicBlock::Create(
        *context, "forcond", currentFunction
    );
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(*context, "forbody");
    llvm::BasicBlock* incBlock = llvm::BasicBlock::Create(*context, "forinc");
    llvm::BasicBlock* afterBlock = llvm::BasicBlock::Create(*context, "afterfor");
    
    builder->CreateBr(condBlock);
    
    // Generate condition block
    builder->SetInsertPoint(condBlock);
    if (stmt->condition) {
        llvm::Value* condValue = generateExpression(stmt->condition);
        
        // Convert to i1 if needed
        if (condValue->getType()->isIntegerTy(32)) {
            condValue = builder->CreateICmpNE(
                condValue,
                llvm::ConstantInt::get(*context, llvm::APInt(32, 0)),
                "forcond"
            );
        } else if (!condValue->getType()->isIntegerTy(1)) {
            condValue = builder->CreateICmpNE(
                condValue,
                llvm::Constant::getNullValue(condValue->getType()),
                "forcond"
            );
        }
        builder->CreateCondBr(condValue, bodyBlock, afterBlock);
    } else {
        builder->CreateBr(bodyBlock);
    }
    
    // Generate body block
    bodyBlock->insertInto(currentFunction);
    builder->SetInsertPoint(bodyBlock);
    loops.push_back({afterBlock, incBlock, namedValues.size()});
    generateBlock(stmt->body, true);
    loops.pop_back();
    if (!builder->GetInsertBlock()->getTerminator()) {
        builder->CreateBr(incBlock);
    }
    
    // Generate increment block
    incBlock->insertInto(currentFunction);
    builder->SetInsertPoint(incBlock);
    if (stmt->increment) {
        generateDiscarded(stmt->increment);
    }
    builder->CreateBr(condBlock);
    
    // Continue with after block
    afterBlock->insertInto(currentFunction);
    builder->SetInsertPoint(afterBlock);
    
    popScope();
}

llvm::Value* CodeGen::generateExpression(Expression* expr) {
    if (auto* intExpr = dynamic_cast<IntExpr*>(expr)) {
        return llvm::ConstantInt::get(
            *context,
            llvm::APInt(32, intExpr->value, true)
        );
    }
    else if (auto* floatExpr = dynamic_cast<FloatExpr*>(expr)) {
        return llvm::ConstantFP::get(*context, llvm::APFloat(floatExpr->value));
    }
    else if (auto* boolExpr = dynamic_cast<BoolExpr*>(expr)) {
        return llvm::ConstantInt::get(
            *context,
            llvm::APInt(1, boolExpr->value ? 1 : 0)
        );
    }
    else if (auto* charExpr = dynamic_cast<CharExpr*>(expr)) {
        return llvm::ConstantInt::get(
            *context,
            llvm::APInt(8, charExpr->value)
        );
    }
    else if (auto* stringExpr = dynamic_cast<StringExpr*>(expr)) {
        llvm::Value* text = builder->CreateGlobalStringPtr(stringExpr->value);
        return callRuntime("erode_string_new", builder->getPtrTy(), {text});
    }
    else if (auto* identExpr = dynamic_cast<IdentifierExpr*>(expr)) {
        return generateIdentifier(identExpr);
    }
    else if (auto* binaryExpr = dynamic_cast<BinaryExpr*>(expr)) {
        return generateBinaryExpr(binaryExpr);
    }
    else if (auto* unaryExpr = dynamic_cast<UnaryExpr*>(expr)) {
        return generateUnaryExpr(unaryExpr);
    }
    else if (auto* callExpr = dynamic_cast<CallExpr*>(expr)) {
        return generateCallExpr(callExpr);
    }
    else if (auto* assignExpr = dynamic_cast<AssignExpr*>(expr)) {
        return generateAssignExpr(assignExpr);
    }
    else if (auto* spawnExpr = dynamic_cast<SpawnExpr*>(expr)) {
        return generateSpawn(spawnExpr);
    }
    else if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        return generateArray(arrayExpr);
    }
    else if (auto* indexExpr = dynamic_cast<IndexExpr*>(expr)) {
        return generateIndex(indexExpr);
    }
    else if (auto* borrowExpr = dynamic_cast<BorrowExpr*>(expr)) {
        return generateAddress(borrowExpr->target);
    }
    else if (auto* derefExpr = dynamic_cast<DerefExpr*>(expr)) {
        return generateLook(derefExpr->target);
    }
    
    std::cerr << "Unknown expression type\n";
    return nullptr;
}

llvm::Value* CodeGen::generateIdentifier(IdentifierExpr* expr) {
    return builder->CreateLoad(getLLVMType(expr->type), generateAddress(expr), expr->name);
}

llvm::Value* CodeGen::generateAssignExpr(AssignExpr* expr) {
    const Type& type = expr->target->type;
    
    if (expr->op == Operator::Equal) {
        llvm::Value* val = generateMove(expr->value);
        llvm::Value* address = generateAddress(expr->target);
        if (type.isOwned()) {
            generateDrop(type, builder->CreateLoad(getLLVMType(type), address, "old"));
        }
        builder->CreateStore(val, address);
        return val;
    }
    
    llvm::Value* val = generateLook(expr->value);
    llvm::Value* address = generateAddress(expr->target);
    llvm::Value* old = builder->CreateLoad(getLLVMType(type), address, "old");
    llvm::Value* result;
    if (type.isOwned()) {
        result = callRuntime("erode_string_concat", builder->getPtrTy(), {old, val});
        generateDrop(type, old);
        dropTemporary(expr->value, val);
    } else {
        Operator op = expr->op == Operator::PlusEqual ? Operator::Plus : Operator::Minus;
        result = generateOperation(op, old, val);
    }
    builder->CreateStore(result, address);
    return result;
}

llvm::Value* CodeGen::generateIndex(IndexExpr* expr) {
    if (expr->target->type.isArray) {
        return builder->CreateLoad(getLLVMType(expr->type), generateAddress(expr), "elementval");
    }
    llvm::Value* index = generateExpression(expr->index);
    llvm::Value* text = generateLook(expr->target);
    llvm::Value* c = callRuntime("erode_string_at", builder->getInt32Ty(), {text, index});
    return builder->CreateTrunc(c, builder->getInt8Ty(), "chartmp");
}

llvm::Value* CodeGen::generateArray(ArrayExpr* expr) {
    Type elementType = expr->type.kind;
    if (expr->elements.empty()) {
        return callRuntime("erode_array_new", builder->getPtrTy(), {builder->getInt32(0), builder->getInt32(0)});
    }
    
    std::vector<llvm::Value*> values;
    for (Expression* element : expr->elements) {
        values.push_back(generateExpression(element));
    }
    llvm::Value* array = callRuntime(
        "erode_array_new",
        builder->getPtrTy(),
        {builder->getInt32(values.size()), getElementSize(elementType)}
    );
    for (size_t i = 0; i < values.size(); i++) {
        llvm::Value* address = builder->CreateGEP(getLLVMType(elementType), array, builder->getInt32(i), "element");
        builder->CreateStore(values[i], address);
    }
    return array;
}

// The right side of && and || only runs when the left side did not decide the result
llvm::Value* CodeGen::generateLogical(BinaryExpr* expr) {
    llvm::Value* left = generateExpression(expr->left);
    llvm::BasicBlock* leftBlock = builder->GetInsertBlock();
    llvm::BasicBlock* rightBlock = llvm::BasicBlock::Create(*context, "logicright", currentFunction);
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(*context, "logicend");
    
    if (expr->op == Operator::AndAnd) {
        builder->CreateCondBr(left, rightBlock, mergeBlock);
    } else {
        builder->CreateCondBr(left, mergeBlock, rightBlock);
    }
    
    builder->SetInsertPoint(rightBlock);
    llvm::Value* right = generateExpression(expr->right);
    rightBlock = builder->GetInsertBlock();
    builder->CreateBr(mergeBlock);
    
    mergeBlock->insertInto(currentFunction);
    builder->SetInsertPoint(mergeBlock);
    llvm::PHINode* result = builder->CreatePHI(builder->getInt1Ty(), 2, "logictmp");
    result->addIncoming(left, leftBlock);
    result->addIncoming(right, rightBlock);
    return result;
}

llvm::Value* CodeGen::generateStringExpr(BinaryExpr* expr) {
    llvm::Value* left = generateExpression(expr->left);
    llvm::Value* right = generateExpression(expr->right);
    
    llvm::Value* result;
    if (expr->op == Operator::Plus) {
        result = callRuntime("erode_string_concat", builder->getPtrTy(), {left, right});
    } else {
        llvm::Value* order = callRuntime("erode_string_compare", builder->getInt32Ty(), {left, right});
        result = generateOperation(expr->op, order, builder->getInt32(0));
    }
    dropTemporary(expr->left, left);
    dropTemporary(expr->right, right);
    return result;
}

llvm::Value* CodeGen::generateBinaryExpr(BinaryExpr* expr) {
    if (expr->op == Operator::AndAnd || expr->op == Operator::OrOr) {
        return generateLogical(expr);
    }
    if (expr->left->type == TypeKind::STRING) {
        return generateStringExpr(expr);
    }
    llvm::Value* left = generateExpression(expr->left);
    llvm::Value* right = generateExpression(expr->right);
    return generateOperation(expr->op, left, right);
}

llvm::Value* CodeGen::generateOperation(Operator op, llvm::Value* left, llvm::Value* right) {
    bool isFloat = left->getType()->isFloatingPointTy() || 
                   right->getType()->isFloatingPointTy();
    
    switch (op) {
        case Operator::Plus:
            return isFloat ? builder->CreateFAdd(left, right, "addtmp")
                          : builder->CreateAdd(left, right, "addtmp");
        
        case Operator::Minus:
            return isFloat ? builder->CreateFSub(left, right, "subtmp")
                          : builder->CreateSub(left, right, "subtmp");
        
        case Operator::Multiply:
            return isFloat ? builder->CreateFMul(left, right, "multmp")
                          : builder->CreateMul(left, right, "multmp");
        
        case Operator::Divide:
            return isFloat ? builder->CreateFDiv(left, right, "divtmp")
                          : builder->CreateSDiv(left, right, "divtmp");
        
        case Operator::Modulo:
            return builder->CreateSRem(left, right, "modtmp");
        
        case Operator::Less:
            return isFloat ? builder->CreateFCmpOLT(left, right, "cmptmp")
                          : builder->CreateICmpSLT(left, right, "cmptmp");
        
        case Operator::Greater:
            return isFloat ? builder->CreateFCmpOGT(left, right, "cmptmp")
                          : builder->CreateICmpSGT(left, right, "cmptmp");
        
        case Operator::LessEqual:
            return isFloat ? builder->CreateFCmpOLE(left, right, "cmptmp")
                          : builder->CreateICmpSLE(left, right, "cmptmp");
        
        case Operator::GreaterEqual:
            return isFloat ? builder->CreateFCmpOGE(left, right, "cmptmp")
                          : builder->CreateICmpSGE(left, right, "cmptmp");
        
        case Operator::EqualEqual:
            return isFloat ? builder->CreateFCmpOEQ(left, right, "cmptmp")
                          : builder->CreateICmpEQ(left, right, "cmptmp");
        
        case Operator::NotEqual:
            return isFloat ? builder->CreateFCmpUNE(left, right, "cmptmp")
                          : builder->CreateICmpNE(left, right, "cmptmp");
        
        default:
            std::cerr << "Unknown binary operator\n";
            return nullptr;
    }
}

llvm::Value* CodeGen::generateUnaryExpr(UnaryExpr* expr) {
    if (expr->op == Operator::PlusPlus || expr->op == Operator::MinusMinus) {
        llvm::Value* address = generateAddress(expr->operand);
        llvm::Value* old = builder->CreateLoad(builder->getInt32Ty(), address, "old");
        Operator op = expr->op == Operator::PlusPlus ? Operator::Plus : Operator::Minus;
        llvm::Value* result = generateOperation(op, old, builder->getInt32(1));
        builder->CreateStore(result, address);
        return expr->isPostfix ? old : result;
    }
    
    llvm::Value* operand = generateExpression(expr->operand);
    
    if (!operand) {
        return nullptr;
    }
    
    switch (expr->op) {
        case Operator::Minus:
            if (operand->getType()->isFloatingPointTy()) {
                return builder->CreateFNeg(operand, "negtmp");
            } else {
                return builder->CreateNeg(operand, "negtmp");
            }
        
        case Operator::Not:
            return builder->CreateNot(operand, "nottmp");
        
        default:
            std::cerr << "Unknown unary operator\n";
            return nullptr;
    }
}

llvm::Value* CodeGen::generateCallExpr(CallExpr* expr) {
    if (isBuiltin(expr->callee)) {
        return generateBuiltin(expr);
    }
    
    llvm::Function* calleeFunc = module->getFunction(expr->callee);
    
    if (!calleeFunc) {
        std::cerr << "Unknown function: " << expr->callee << std::endl;
        return nullptr;
    }
    
    std::vector<llvm::Value*> args;
    for (Expression* argExpr : expr->arguments) {
        // C expects the characters or elements, not a pointer to our variable
        if (externs.count(expr->callee) && argExpr->type.isRef && argExpr->type.pointee().isOwned()) {
            args.push_back(generateLook(argExpr));
        } else {
            args.push_back(generateMove(argExpr));
        }
    }
    
    if (calleeFunc->getReturnType()->isVoidTy()) {
        return builder->CreateCall(calleeFunc, args);
    }
    return builder->CreateCall(calleeFunc, args, "calltmp");
}

llvm::Value* CodeGen::generateBuiltin(CallExpr* expr) {
    llvm::Type* intType = builder->getInt32Ty();
    llvm::Type* floatType = builder->getFloatTy();
    llvm::Type* voidType = builder->getVoidTy();
    llvm::Type* ptrType = builder->getPtrTy();
    
    if (expr->callee == "input") {
        return callRuntime("erode_input", ptrType, {});
    }
    
    Expression* arg = expr->arguments[0];
    Type type = arg->type.pointee();
    
    if (expr->callee == "join") {
        return callRuntime("erode_thread_join", intType, {generateMove(arg)});
    }
    if (expr->callee == "push") {
        llvm::Value* address = generateExpression(arg);
        llvm::Value* value = generateExpression(expr->arguments[1]);
        llvm::Value* array = builder->CreateLoad(ptrType, address, "array");
        array = callRuntime("erode_array_grow", ptrType, {array, getElementSize(type)});
        builder->CreateStore(array, address);
        llvm::Value* last = builder->CreateSub(callRuntime("erode_array_len", intType, {array}), builder->getInt32(1));
        return builder->CreateStore(value, builder->CreateGEP(value->getType(), array, last, "element"));
    }
    if (expr->callee == "pop") {
        llvm::Value* array = generateLook(arg);
        llvm::Value* last = callRuntime("erode_array_shrink", intType, {array});
        llvm::Type* elementType = getLLVMType(type.kind);
        return builder->CreateLoad(elementType, builder->CreateGEP(elementType, array, last, "element"), "poptmp");
    }
    
    // The rest only looks at its argument
    llvm::Value* value = generateLook(arg);
    llvm::Value* result = nullptr;
    std::string typeName = type.isArray ? "array" : type_to_string(type);
    
    if (expr->callee == "print" || expr->callee == "println") {
        result = callRuntime("erode_print_" + typeName, voidType, {value});
        if (expr->callee == "println") {
            callRuntime("erode_print_newline", voidType, {});
        }
    }
    else if (expr->callee == "len") {
        result = callRuntime("erode_" + typeName + "_len", intType, {value});
    }
    else if (expr->callee == "clone") {
        if (type.isArray)
            result = callRuntime("erode_array_clone", ptrType, {value, getElementSize(type)});
        else
            result = callRuntime("erode_string_new", ptrType, {value});
    }
    else if (expr->callee == "to_string") {
        if (type == TypeKind::STRING)
            result = callRuntime("erode_string_new", ptrType, {value});
        else
            result = callRuntime("erode_" + typeName + "_to_string", ptrType, {value});
    }
    else if (type == TypeKind::STRING) {
        result = callRuntime("erode_string_" + expr->callee, expr->callee == "to_int" ? intType : floatType, {value});
    }
    else if (expr->callee == "to_int") {
        if (type == TypeKind::FLOAT)
            result = builder->CreateFPToSI(value, intType, "inttmp");
        else
            result = builder->CreateIntCast(value, intType, type != TypeKind::BOOL, "inttmp");
    }
    else if (expr->callee == "to_float") {
        if (type == TypeKind::FLOAT)
            result = value;
        else if (type == TypeKind::BOOL)
            result = builder->CreateUIToFP(value, floatType, "floattmp");
        else
            result = builder->CreateSIToFP(value, floatType, "floattmp");
    }
    
    dropTemporary(arg, value);
    return result;
}

// A thread starts with a single pointer, so the arguments are packed into a
// struct and a small wrapper function unpacks them on the other side
llvm::Value* CodeGen::generateSpawn(SpawnExpr* expr) {
    llvm::Function* callee = module->getFunction(expr->call->callee);
    llvm::StructType* argsType = llvm::StructType::get(*context, callee->getFunctionType()->params());
    llvm::Type* ptrType = builder->getPtrTy();
    
    std::vector<llvm::Value*> values;
    for (Expression* arg : expr->call->arguments) {
        values.push_back(generateMove(arg));
    }
    int size = module->getDataLayout().getTypeAllocSize(argsType);
    llvm::Value* packed = callRuntime("erode_alloc", ptrType, {builder->getInt32(size)});
    for (size_t i = 0; i < values.size(); i++) {
        builder->CreateStore(values[i], builder->CreateStructGEP(argsType, packed, i));
    }
    
    llvm::Function* wrapper = llvm::Function::Create(
        llvm::FunctionType::get(builder->getInt32Ty(), {ptrType}, false),
        llvm::Function::InternalLinkage,
        expr->call->callee + ".thread",
        module.get()
    );
    llvm::BasicBlock* callerBlock = builder->GetInsertBlock();
    builder->SetInsertPoint(llvm::BasicBlock::Create(*context, "entry", wrapper));
    
    std::vector<llvm::Value*> args;
    for (size_t i = 0; i < values.size(); i++) {
        llvm::Value* address = builder->CreateStructGEP(argsType, wrapper->getArg(0), i);
        args.push_back(builder->CreateLoad(argsType->getElementType(i), address));
    }
    callRuntime("erode_free", builder->getVoidTy(), {wrapper->getArg(0)});
    llvm::Value* result = builder->CreateCall(callee, args);
    if (callee->getReturnType()->isVoidTy()) {
        result = builder->getInt32(0);
    }
    builder->CreateRet(result);
    
    builder->SetInsertPoint(callerBlock);
    return callRuntime("erode_thread_spawn", ptrType, {wrapper, packed});
}
