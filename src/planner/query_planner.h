#ifndef QUERY_PLANNER_H
#define QUERY_PLANNER_H

#include <memory>
#include "../parser/ast_node.h"
#include "../include/planner/plan_node.h"
#include "../include/catalog/catalog.h"

namespace planner {

class QueryPlanner {
private:
    catalog::Catalog* catalog_;

    std::unique_ptr<AbstractPlanNode> PlanSelect(const AstSelectStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanInsert(const AstInsertStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanCreateTable(const AstCreateTableStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanShow(const AstShowStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanDelete(const AstDeleteStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanUpdate(const AstUpdateStmt& stmt);
    std::unique_ptr<AbstractPlanNode> PlanAlterTable(const AstAlterTableStmt& stmt);

public:
    explicit QueryPlanner(catalog::Catalog* catalog) : catalog_(catalog) {}

    /**
     * Transforms an AST node into a physical plan tree.
     */
    std::unique_ptr<AbstractPlanNode> Plan(const AstNode& ast);
};

} // namespace planner

#endif // QUERY_PLANNER_H
