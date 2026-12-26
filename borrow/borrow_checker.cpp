#include "borrow_checker.h"
#include "../semantics/builtins.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>

void BorrowChecker::error(const std::string& message) {
    std::cerr << "Borrow Error: line " << m_currentLine << ": " << message << std::endl;
    exit(1);
}

void BorrowChecker::checkProgram(Program* program) {
    for (Item* item : program->items) {
        if (auto* func = dynamic_cast<FunctionDef*>(item)) {
            m_functions[func->name] = func;
        } else if (auto* ext = dynamic_cast<ExternDecl*>(item)) {
            m_externs[ext->name] = ext;
        }
    }
    for (Item* item : program->items) {
        if (auto* func = dynamic_cast<FunctionDef*>(item)) {
            checkFunction(func);
        }
    }
}

void BorrowChecker::declareInfo(int id, const std::string& name, const Type& type) {
    VarInfo info;
    info.name = name;
    info.type = type;
    info.declaredAt = ++m_position;
    m_info[id] = info;
}

void BorrowChecker::numberStatement(Statement* stmt) {
    if (auto* varDecl = dynamic_cast<VarDeclStmt*>(stmt)) {
        if (varDecl->initializer)
            numberExpression(varDecl->initializer);
        declareInfo(varDecl->id, varDecl->name, varDecl->type);
    }
    else if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        numberExpression(exprStmt->expr);
    }
    else if (auto* retStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        if (retStmt->value)
            numberExpression(retStmt->value);
    }
    else if (auto* block = dynamic_cast<BlockStmt*>(stmt)) {
        for (Statement* s : block->statements) {
            numberStatement(s);
        }
    }
    else if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        numberExpression(ifStmt->condition);
        numberStatement(ifStmt->thenBlock);
        if (ifStmt->elseBlock)
            numberStatement(ifStmt->elseBlock);
    }
    else if (auto* whileStmt = dynamic_cast<WhileStmt*>(stmt)) {
        int start = m_position;
        numberExpression(whileStmt->condition);
        numberStatement(whileStmt->body);
        extendUses(start);
    }
    else if (auto* forStmt = dynamic_cast<ForStmt*>(stmt)) {
        if (forStmt->init)
            numberStatement(forStmt->init);
        int start = m_position;
        if (forStmt->condition)
            numberExpression(forStmt->condition);
        numberStatement(forStmt->body);
        if (forStmt->increment)
            numberExpression(forStmt->increment);
        extendUses(start);
    }
    stmt->position = ++m_position;
}

// The next iteration can use a variable again, so anything from outside the
// loop that is used inside has to stay alive until the loop is over
void BorrowChecker::extendUses(int loopStart) {
    int loopEnd = ++m_position;
    for (auto& [id, info] : m_info) {
        if (info.declaredAt <= loopStart && info.lastUse > loopStart)
            info.lastUse = loopEnd;
    }
}

void BorrowChecker::numberExpression(Expression* expr) {
    if (auto* e = dynamic_cast<IdentifierExpr*>(expr)) {
        e->position = ++m_position;
        if (e->id != 0)
            m_info[e->id].lastUse = e->position;
        return;
    }

    if (auto* e = dynamic_cast<BinaryExpr*>(expr)) {
        numberExpression(e->left);
        numberExpression(e->right);
    }
    else if (auto* e = dynamic_cast<UnaryExpr*>(expr)) {
        numberExpression(e->operand);
    }
    else if (auto* e = dynamic_cast<CallExpr*>(expr)) {
        for (Expression* arg : e->arguments) {
            numberExpression(arg);
        }
    }
    else if (auto* e = dynamic_cast<SpawnExpr*>(expr)) {
        numberExpression(e->call);
    }
    else if (auto* e = dynamic_cast<ArrayExpr*>(expr)) {
        for (Expression* element : e->elements) {
            numberExpression(element);
        }
    }
    else if (auto* e = dynamic_cast<IndexExpr*>(expr)) {
        numberExpression(e->index);
        numberExpression(e->target);
    }
    else if (auto* e = dynamic_cast<BorrowExpr*>(expr)) {
        numberExpression(e->target);
    }
    else if (auto* e = dynamic_cast<DerefExpr*>(expr)) {
        numberExpression(e->target);
    }
    else if (auto* e = dynamic_cast<AssignExpr*>(expr)) {
        numberExpression(e->value);
        // Overwriting a variable does not count as using it
        if (e->op == Operator::Equal && dynamic_cast<IdentifierExpr*>(e->target))
            e->target->position = ++m_position;
        else
            numberExpression(e->target);
    }
    expr->position = ++m_position;
}

void BorrowChecker::checkFunction(FunctionDef* func) {
    m_info.clear();
    m_scopes.clear();
    m_state = FlowState();
    m_position = 0;
    m_returnType = func->returnType;
    m_currentLine = func->line;

    for (Param& param : func->params) {
        declareInfo(param.id, param.name, param.type);
    }
    numberStatement(func->body);

    m_position = 0;
    m_scopes.push_back({});
    for (Param& param : func->params) {
        std::vector<Loan> loans;
        if (param.type.isRef)
            loans.push_back({param.id, param.type.isMut, LoanKind::PARAM});
        declareVariable(param.id, Status::VALID, loans);
    }
    checkBlock(func->body);
}

void BorrowChecker::declareVariable(int id, Status status, const std::vector<Loan>& loans) {
    VarState var;
    var.status = status;
    var.loans = loans;
    m_state.vars[id] = var;
    m_scopes.back().push_back(id);
}

void BorrowChecker::checkBlock(BlockStmt* block) {
    m_scopes.push_back({});
    for (Statement* stmt : block->statements) {
        checkStatement(stmt);
    }
    if (m_state.reachable)
        m_position = block->position;
    endScopes(m_state, m_scopes.size() - 1);
    m_scopes.pop_back();
}

void BorrowChecker::checkStatement(Statement* stmt) {
    // Nothing after a return, break or continue can run
    if (!m_state.reachable)
        return;
    if (stmt->line)
        m_currentLine = stmt->line;

    if (auto* varDecl = dynamic_cast<VarDeclStmt*>(stmt)) {
        if (varDecl->initializer) {
            std::vector<Loan> loans = takeValue(varDecl->initializer, varDecl->type);
            declareVariable(varDecl->id, Status::VALID, loans);
        } else {
            declareVariable(varDecl->id, Status::UNINITIALIZED, {});
        }
    }
    else if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        lookAt(exprStmt->expr);
    }
    else if (auto* retStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        checkReturn(retStmt);
    }
    else if (auto* block = dynamic_cast<BlockStmt*>(stmt)) {
        checkBlock(block);
    }
    else if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        checkIf(ifStmt);
    }
    else if (auto* whileStmt = dynamic_cast<WhileStmt*>(stmt)) {
        checkLoop(whileStmt->condition, whileStmt->body, nullptr);
    }
    else if (auto* forStmt = dynamic_cast<ForStmt*>(stmt)) {
        m_scopes.push_back({});
        if (forStmt->init)
            checkStatement(forStmt->init);
        checkLoop(forStmt->condition, forStmt->body, forStmt->increment);
        m_position = forStmt->position;
        endScopes(m_state, m_scopes.size() - 1);
        m_scopes.pop_back();
    }
    else if (dynamic_cast<BreakStmt*>(stmt) || dynamic_cast<ContinueStmt*>(stmt)) {
        m_position = stmt->position;
        LoopInfo& loop = m_loops.back();
        FlowState jump = m_state;
        endScopes(jump, loop.scopeDepth);
        if (dynamic_cast<BreakStmt*>(stmt))
            loop.breakState = merge(loop.breakState, jump);
        else
            loop.continueState = merge(loop.continueState, jump);
        m_state.reachable = false;
    }
}

void BorrowChecker::checkIf(IfStmt* stmt) {
    lookAt(stmt->condition);

    FlowState before = m_state;
    checkBlock(stmt->thenBlock);
    FlowState afterThen = m_state;

    m_state = before;
    if (stmt->elseBlock)
        checkStatement(stmt->elseBlock);
    m_state = merge(afterThen, m_state);
}

void BorrowChecker::checkLoop(Expression* condition, BlockStmt* body, Expression* increment) {
    int line = m_currentLine;
    FlowState entry = m_state;

    // Go over the loop again until another iteration teaches us nothing new,
    // this is how we notice things like moving a variable twice
    while (true) {
        m_currentLine = line;
        m_state = entry;

        LoopInfo loop;
        loop.scopeDepth = m_scopes.size();
        loop.breakState.reachable = false;
        loop.continueState.reachable = false;
        m_loops.push_back(loop);

        FlowState after;
        after.reachable = false;
        if (condition) {
            lookAt(condition);
            after = m_state;
        }

        checkBlock(body);
        m_state = merge(m_state, m_loops.back().continueState);
        m_currentLine = line;
        if (increment && m_state.reachable)
            lookAt(increment);

        after = merge(after, m_loops.back().breakState);
        m_loops.pop_back();

        FlowState next = merge(entry, m_state);
        if (next == entry) {
            m_state = after;
            return;
        }
        entry = next;
    }
}

void BorrowChecker::checkReturn(ReturnStmt* stmt) {
    if (stmt->value) {
        std::vector<Loan> loans = takeValue(stmt->value, m_returnType);
        for (const Loan& loan : loans) {
            // The loans behind a reborrow are in the list as well
            if (loan.kind == LoanKind::REBORROW)
                continue;
            const VarInfo& owner = m_info[loan.owner];
            if (loan.kind == LoanKind::LOCAL)
                error("Cannot return a reference to " + owner.name + ", it is destroyed when the function ends");
            if (owner.type.lifetime != m_returnType.lifetime)
                error("Returned reference comes from " + owner.name + ", but the return type has lifetime '" + m_returnType.lifetime);
        }
    }
    m_state.reachable = false;
}

// Uses a value without taking ownership of it
std::vector<Loan> BorrowChecker::lookAt(Expression* expr) {
    if (isPlace(expr))
        return borrowPlace(expr, false, "use");
    return checkExpression(expr);
}

// Takes the value for good: owned values are moved, everything else is copied
std::vector<Loan> BorrowChecker::takeValue(Expression* expr, const Type& target, bool isArgument) {
    auto* ident = dynamic_cast<IdentifierExpr*>(expr);

    if (ident && expr->type.isRef) {
        // Handing a mutable reference to a function only lends it for the call
        if (expr->type.isMut && (isArgument || !target.isMut))
            return borrowThrough(expr, target.isMut, "use");

        m_position = expr->position;
        checkUsable(ident->id);
        VarState& var = m_state.vars[ident->id];
        std::vector<Loan> loans = var.loans;
        if (expr->type.isMut) {
            checkConflict(ident->id, true, "move");
            var.status = Status::MOVED;
            var.loans.clear();
        }
        return loans;
    }

    if (isPlace(expr) && expr->type.isOwned()) {
        if (!ident)
            error("Cannot move a value out of a reference, use clone() to copy it");
        m_position = expr->position;
        checkUsable(ident->id);
        checkConflict(ident->id, true, "move");
        m_state.vars[ident->id].status = Status::MOVED;
        return {};
    }

    std::vector<Loan> loans = lookAt(expr);
    if (expr->type.isRef)
        return loans;
    return {};
}

std::vector<Loan> BorrowChecker::borrowPlace(Expression* place, bool isMut, const std::string& action) {
    if (auto* e = dynamic_cast<IndexExpr*>(place)) {
        lookAt(e->index);
        return borrowPlace(e->target, isMut, action);
    }
    if (auto* e = dynamic_cast<DerefExpr*>(place)) {
        return borrowThrough(e->target, isMut, action);
    }
    if (place->type.isRef) {
        return borrowThrough(place, isMut, action);
    }

    auto* ident = dynamic_cast<IdentifierExpr*>(place);
    if (ident->id == 0)
        return {};
    m_position = ident->position;
    checkUsable(ident->id);
    checkConflict(ident->id, isMut, action);
    return {{ident->id, isMut, LoanKind::LOCAL}};
}

// Borrows whatever the reference points at
std::vector<Loan> BorrowChecker::borrowThrough(Expression* ref, bool isMut, const std::string& action) {
    auto* ident = dynamic_cast<IdentifierExpr*>(ref);
    if (!ident)
        return checkExpression(ref);

    m_position = ident->position;
    checkUsable(ident->id);
    std::vector<Loan> loans = m_state.vars[ident->id].loans;
    if (ident->type.isMut) {
        checkConflict(ident->id, isMut, action);
        loans.push_back({ident->id, isMut, LoanKind::REBORROW});
    }
    return loans;
}

std::vector<Loan> BorrowChecker::checkExpression(Expression* expr) {
    if (auto* e = dynamic_cast<BorrowExpr*>(expr)) {
        return borrowPlace(e->target, e->isMut, "borrow");
    }
    if (auto* e = dynamic_cast<CallExpr*>(expr)) {
        return checkCall(e);
    }

    if (auto* e = dynamic_cast<SpawnExpr*>(expr)) {
        checkCall(e->call);
    }
    else if (auto* e = dynamic_cast<BinaryExpr*>(expr)) {
        checkBinary(e);
    }
    else if (auto* e = dynamic_cast<UnaryExpr*>(expr)) {
        if (e->op == Operator::PlusPlus || e->op == Operator::MinusMinus)
            borrowPlace(e->operand, true, "change");
        else
            lookAt(e->operand);
    }
    else if (auto* e = dynamic_cast<ArrayExpr*>(expr)) {
        for (Expression* element : e->elements) {
            lookAt(element);
        }
    }
    else if (auto* e = dynamic_cast<AssignExpr*>(expr)) {
        checkAssign(e);
    }
    return {};
}

void BorrowChecker::checkBinary(BinaryExpr* expr) {
    std::vector<Loan> loans = lookAt(expr->left);

    if (expr->op == Operator::AndAnd || expr->op == Operator::OrOr) {
        // The right side may not run at all
        FlowState before = m_state;
        lookAt(expr->right);
        m_state = merge(before, m_state);
        return;
    }

    // Keep the left string borrowed so the right side cannot free it
    size_t tempCount = m_tempLoans.size();
    if (expr->left->type.isOwned())
        m_tempLoans.insert(m_tempLoans.end(), loans.begin(), loans.end());
    lookAt(expr->right);
    m_tempLoans.resize(tempCount);
}

void BorrowChecker::checkAssign(AssignExpr* expr) {
    std::vector<Loan> loans;
    if (expr->op == Operator::Equal)
        loans = takeValue(expr->value, expr->target->type);
    else
        lookAt(expr->value);

    auto* ident = dynamic_cast<IdentifierExpr*>(expr->target);
    if (!ident || expr->op != Operator::Equal) {
        borrowPlace(expr->target, true, "change");
        return;
    }

    m_position = ident->position;
    checkConflict(ident->id, true, "change", true);
    VarState& var = m_state.vars[ident->id];
    var.status = Status::VALID;
    var.loans = loans;
}

std::vector<Loan> BorrowChecker::checkCall(CallExpr* expr) {
    if (isBuiltin(expr->callee)) {
        checkBuiltin(expr);
        return {};
    }

    std::vector<Param> params;
    Type returnType;
    if (m_functions.count(expr->callee)) {
        params = m_functions[expr->callee]->params;
        returnType = m_functions[expr->callee]->returnType;
    } else {
        params = m_externs[expr->callee]->params;
        returnType = m_externs[expr->callee]->returnType;
    }

    std::vector<Loan> result;
    size_t tempCount = m_tempLoans.size();
    for (size_t i = 0; i < params.size(); i++) {
        std::vector<Loan> loans = takeValue(expr->arguments[i], params[i].type, true);
        m_tempLoans.insert(m_tempLoans.end(), loans.begin(), loans.end());

        // The result keeps borrowing from every argument that shares its lifetime
        if (returnType.isRef && params[i].type.isRef && params[i].type.lifetime == returnType.lifetime)
            result.insert(result.end(), loans.begin(), loans.end());
    }
    m_tempLoans.resize(tempCount);
    return result;
}

void BorrowChecker::checkBuiltin(CallExpr* expr) {
    if (expr->callee == "join") {
        takeValue(expr->arguments[0], TypeKind::THREAD);
        return;
    }

    size_t tempCount = m_tempLoans.size();
    for (size_t i = 0; i < expr->arguments.size(); i++) {
        Expression* arg = expr->arguments[i];
        std::vector<Loan> loans;
        if (i == 0 && (expr->callee == "push" || expr->callee == "pop"))
            loans = takeValue(arg, arg->type, true);
        else
            lookAt(arg);
        m_tempLoans.insert(m_tempLoans.end(), loans.begin(), loans.end());
    }
    m_tempLoans.resize(tempCount);
}

void BorrowChecker::checkUsable(int id) {
    Status status = m_state.vars[id].status;
    if (status == Status::MOVED)
        error("Use of moved variable " + m_info[id].name);
    if (status == Status::UNINITIALIZED)
        error("Use of uninitialized variable " + m_info[id].name);
}

// The core rule: many readers or one writer, but never both. A loan only
// counts while the reference holding it is going to be used again.
void BorrowChecker::checkConflict(int id, bool isMut, const std::string& action, bool ignoreReborrows) {
    auto conflicts = [&](const Loan& loan) {
        if (loan.owner != id || loan.kind == LoanKind::PARAM)
            return false;
        if (ignoreReborrows && loan.kind == LoanKind::REBORROW)
            return false;
        return isMut || loan.isMut;
    };
    std::string message = "Cannot " + action + " " + m_info[id].name + " while it is ";

    for (const Loan& loan : m_tempLoans) {
        if (conflicts(loan))
            error(message + (loan.isMut ? "mutably " : "") + "borrowed in the same expression");
    }
    for (auto& [holder, var] : m_state.vars) {
        if (m_info[holder].lastUse <= m_position)
            continue;
        for (const Loan& loan : var.loans) {
            if (conflicts(loan))
                error(message + (loan.isMut ? "mutably " : "") + "borrowed by " + m_info[holder].name);
        }
    }
}

// Destroys every variable declared in the scopes from depth upwards
void BorrowChecker::endScopes(FlowState& state, size_t depth) {
    std::vector<int> dying;
    for (size_t i = depth; i < m_scopes.size(); i++) {
        dying.insert(dying.end(), m_scopes[i].begin(), m_scopes[i].end());
    }
    for (int id : dying) {
        state.vars.erase(id);
    }
    if (!state.reachable)
        return;

    for (auto& [holder, var] : state.vars) {
        if (m_info[holder].lastUse <= m_position)
            continue;
        for (const Loan& loan : var.loans) {
            bool isDying = std::find(dying.begin(), dying.end(), loan.owner) != dying.end();
            if (isDying && loan.kind == LoanKind::LOCAL)
                error(m_info[loan.owner].name + " does not live long enough, " + m_info[holder].name + " still borrows it");
        }
    }
}

// Joins two paths, a variable is only usable if it is usable on both of them
FlowState BorrowChecker::merge(const FlowState& a, const FlowState& b) {
    if (!a.reachable)
        return b;
    if (!b.reachable)
        return a;

    FlowState result = a;
    for (auto& [id, var] : result.vars) {
        auto other = b.vars.find(id);
        if (other == b.vars.end())
            continue;
        var.status = std::max(var.status, other->second.status);
        for (const Loan& loan : other->second.loans) {
            if (std::find(var.loans.begin(), var.loans.end(), loan) == var.loans.end())
                var.loans.push_back(loan);
        }
    }
    return result;
}
