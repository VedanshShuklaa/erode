#pragma once

#include <map>
#include <string>
#include <vector>
#include "../ast/program.h"
#include "../ast/function.h"
#include "../ast/statement.h"
#include "../ast/expression.h"

enum class LoanKind {
    LOCAL,    // borrows a variable of this function
    REBORROW, // borrows through another reference
    PARAM     // borrows something the caller owns
};

struct Loan {
    int owner;
    bool isMut;
    LoanKind kind;

    bool operator==(const Loan& t_other) const {
        return owner == t_other.owner && isMut == t_other.isMut && kind == t_other.kind;
    }
};

enum class Status {
    VALID,
    UNINITIALIZED,
    MOVED
};

// What we know about a variable at one point of the program
struct VarState {
    Status status = Status::VALID;
    std::vector<Loan> loans; // only references hold loans

    bool operator==(const VarState& t_other) const {
        return status == t_other.status && loans == t_other.loans;
    }
};

struct FlowState {
    bool reachable = true;
    std::map<int, VarState> vars;

    bool operator==(const FlowState& t_other) const {
        return reachable == t_other.reachable && vars == t_other.vars;
    }
};

struct VarInfo {
    std::string name;
    Type type;
    int declaredAt = 0;
    int lastUse = 0;
};

struct LoopInfo {
    size_t scopeDepth;
    FlowState breakState;
    FlowState continueState;
};

class BorrowChecker {
public:
    void checkProgram(Program* t_program);

private:
    [[noreturn]] void error(const std::string& t_message);

    // First pass: number everything in the order it runs and find the last use of each variable
    void numberStatement(Statement* t_stmt);
    void numberExpression(Expression* t_expr);
    void extendUses(int t_loopStart);
    void declareInfo(int t_id, const std::string& t_name, const Type& t_type);

    // Second pass: follow the control flow and check the rules
    void checkFunction(FunctionDef* t_func);
    void checkStatement(Statement* t_stmt);
    void checkBlock(BlockStmt* t_block);
    void checkIf(IfStmt* t_stmt);
    void checkLoop(Expression* t_condition, BlockStmt* t_body, Expression* t_increment);
    void checkReturn(ReturnStmt* t_stmt);
    void declareVariable(int t_id, Status t_status, const std::vector<Loan>& t_loans);

    std::vector<Loan> checkExpression(Expression* t_expr);
    std::vector<Loan> checkCall(CallExpr* t_expr);
    void checkBuiltin(CallExpr* t_expr);
    void checkBinary(BinaryExpr* t_expr);
    void checkAssign(AssignExpr* t_expr);

    std::vector<Loan> takeValue(Expression* t_expr, const Type& t_target, bool t_isArgument = false);
    std::vector<Loan> lookAt(Expression* t_expr);
    std::vector<Loan> borrowPlace(Expression* t_place, bool t_isMut, const std::string& t_action);
    std::vector<Loan> borrowThrough(Expression* t_ref, bool t_isMut, const std::string& t_action);

    void checkUsable(int t_id);
    void checkConflict(int t_id, bool t_isMut, const std::string& t_action, bool t_ignoreReborrows = false);

    void endScopes(FlowState& t_state, size_t t_depth);
    FlowState merge(const FlowState& t_a, const FlowState& t_b);

private:
    std::map<std::string, FunctionDef*> m_functions;
    std::map<std::string, ExternDecl*> m_externs;
    std::map<int, VarInfo> m_info;

    FlowState m_state;
    std::vector<std::vector<int>> m_scopes;
    std::vector<LoopInfo> m_loops;
    std::vector<Loan> m_tempLoans; // held by values that are not in a variable yet
    Type m_returnType;
    int m_position = 0;
    int m_currentLine = 0;
};
