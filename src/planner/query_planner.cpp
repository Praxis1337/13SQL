#include "query_planner.h"
#include <cctype>
#include <stdexcept>
#include <iostream>

namespace planner {

static void ParseColumnType(const std::string& raw_type, catalog::DataType& out_type,
                            uint32_t& out_size) {
    std::string type_name = raw_type;
    for (auto& c : type_name)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    if (type_name == "INT" || type_name == "INT32" || type_name == "INTEGER") {
        out_type = catalog::DataType::INT32;
        out_size = 4;
    } else if (type_name == "FLOAT" || type_name == "FLOAT64" || type_name == "DOUBLE" ||
               type_name == "REAL") {
        out_type = catalog::DataType::FLOAT64;
        out_size = 8;
    } else if (type_name == "VARCHAR" || type_name == "TEXT") {
        out_type = catalog::DataType::VARCHAR;
        out_size = 255;
    } else if (type_name == "BOOLEAN" || type_name == "BOOL") {
        out_type = catalog::DataType::BOOLEAN;
        out_size = 1;
    } else {
        throw std::runtime_error("Unsupported data type: " + raw_type);
    }
}

static void ExtractPredicates(const AstNode* expr, std::vector<PredicateInfo>& predicates) {
    if (!expr) return;
    if (expr->kind != AstNodeKind::EXPR_BINARY_OP) {
        throw std::runtime_error("Invalid WHERE condition: expected binary comparison.");
    }
    const auto& binary_expr = ast_cast<AstBinaryExpr>(*expr);
    if (binary_expr.op == SqlBinaryOp::OP_AND) {
        ExtractPredicates(binary_expr.left.get(), predicates);
        ExtractPredicates(binary_expr.right.get(), predicates);
        return;
    }

    PredicateInfo pred;
    pred.op = binary_expr.op;

    if (binary_expr.left->kind == AstNodeKind::EXPR_IDENTIFIER &&
        binary_expr.right->kind == AstNodeKind::EXPR_LITERAL) {
        pred.column_name       = ast_cast<AstIdentifier>(*binary_expr.left).name;
        const auto& lit        = ast_cast<AstLiteral>(*binary_expr.right);
        pred.literal_value     = lit.value;
        pred.is_string_literal = (lit.tag == AstLiteral::Tag::STRING);
        predicates.push_back(pred);
    } else if (binary_expr.left->kind == AstNodeKind::NODE_COLUMN_REF &&
               binary_expr.right->kind == AstNodeKind::EXPR_LITERAL) {
        pred.column_name       = ast_cast<AstColumnRef>(*binary_expr.left).column;
        const auto& lit        = ast_cast<AstLiteral>(*binary_expr.right);
        pred.literal_value     = lit.value;
        pred.is_string_literal = (lit.tag == AstLiteral::Tag::STRING);
        predicates.push_back(pred);
    } else if (binary_expr.right->kind == AstNodeKind::EXPR_IDENTIFIER &&
               binary_expr.left->kind == AstNodeKind::EXPR_LITERAL) {
        pred.column_name       = ast_cast<AstIdentifier>(*binary_expr.right).name;
        const auto& lit        = ast_cast<AstLiteral>(*binary_expr.left);
        pred.literal_value     = lit.value;
        pred.is_string_literal = (lit.tag == AstLiteral::Tag::STRING);
        if (binary_expr.op == SqlBinaryOp::OP_LT) pred.op = SqlBinaryOp::OP_GT;
        else if (binary_expr.op == SqlBinaryOp::OP_LE) pred.op = SqlBinaryOp::OP_GE;
        else if (binary_expr.op == SqlBinaryOp::OP_GT) pred.op = SqlBinaryOp::OP_LT;
        else if (binary_expr.op == SqlBinaryOp::OP_GE) pred.op = SqlBinaryOp::OP_LE;
        predicates.push_back(pred);
    } else if (binary_expr.right->kind == AstNodeKind::NODE_COLUMN_REF &&
               binary_expr.left->kind == AstNodeKind::EXPR_LITERAL) {
        pred.column_name       = ast_cast<AstColumnRef>(*binary_expr.right).column;
        const auto& lit        = ast_cast<AstLiteral>(*binary_expr.left);
        pred.literal_value     = lit.value;
        pred.is_string_literal = (lit.tag == AstLiteral::Tag::STRING);
        if (binary_expr.op == SqlBinaryOp::OP_LT) pred.op = SqlBinaryOp::OP_GT;
        else if (binary_expr.op == SqlBinaryOp::OP_LE) pred.op = SqlBinaryOp::OP_GE;
        else if (binary_expr.op == SqlBinaryOp::OP_GT) pred.op = SqlBinaryOp::OP_LT;
        else if (binary_expr.op == SqlBinaryOp::OP_GE) pred.op = SqlBinaryOp::OP_LE;
        predicates.push_back(pred);
    } else {
        throw std::runtime_error("Invalid WHERE condition: expected column OP literal.");
    }
}

static void ValidatePredicateColumns(const catalog::Schema*            schema,
                                     const std::vector<PredicateInfo>& predicates) {
    for (const auto& pred : predicates) {
        (void)schema->GetColumn(pred.column_name);
    }
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::Plan(const AstNode& ast) {
    switch (ast.kind) {
        case AstNodeKind::STMT_SELECT:
            return PlanSelect(ast_cast<AstSelectStmt>(ast));
        case AstNodeKind::STMT_INSERT:
            return PlanInsert(ast_cast<AstInsertStmt>(ast));
        case AstNodeKind::STMT_CREATE_TABLE:
            return PlanCreateTable(ast_cast<AstCreateTableStmt>(ast));
        case AstNodeKind::STMT_SHOW:
            return PlanShow(ast_cast<AstShowStmt>(ast));
        case AstNodeKind::STMT_DELETE:
            return PlanDelete(ast_cast<AstDeleteStmt>(ast));
        case AstNodeKind::STMT_UPDATE:
            return PlanUpdate(ast_cast<AstUpdateStmt>(ast));
        case AstNodeKind::STMT_ALTER_TABLE:
            return PlanAlterTable(ast_cast<AstAlterTableStmt>(ast));
        default:
            throw std::runtime_error("Unsupported AST node kind for planning.");
    }
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanSelect(const AstSelectStmt& stmt) {
    // 1. Catalog Binding
    if (!stmt.from) {
        throw std::runtime_error("SELECT without FROM is not supported yet.");
    }
    
    const auto& table_ref = ast_cast<AstTableRef>(*stmt.from);
    std::string table_name = table_ref.name;
    const catalog::Schema* table_schema = catalog_->GetTableSchema(table_name);
    
    // 2. Schema Resolution & Plan Generation
    // Base node is a sequential scan
    auto scan_node = std::make_unique<SeqScanPlanNode>(table_schema, table_name);

    if (stmt.where_clause) {
        std::vector<PredicateInfo> predicates;
        ExtractPredicates(stmt.where_clause.get(), predicates);
        ValidatePredicateColumns(table_schema, predicates);
        scan_node->SetPredicates(std::move(predicates));
    }

    // If it's SELECT *, project all columns
    std::vector<catalog::ColumnDef> project_columns;
    if (stmt.select_all) {
        project_columns = table_schema->GetColumns();
    } else {
        // Resolve specific columns
        for (const auto& col_node : stmt.columns) {
            const auto& select_col = ast_cast<AstSelectCol>(*col_node);
            
            // For now, we assume simple identifier columns:
            if (select_col.expr->kind == AstNodeKind::EXPR_IDENTIFIER) {
                const auto& identifier = ast_cast<AstIdentifier>(*select_col.expr);
                const catalog::ColumnDef& col_def = table_schema->GetColumn(identifier.name);
                project_columns.push_back(col_def);
            } else {
                throw std::runtime_error("Only direct column references are supported in SELECT currently.");
            }
        }
    }

    // Wrap in a project node
    // Memory note: This dynamic allocation of Schema is temporary. 
    // In a fully integrated system, the Catalog should own and manage all Schema objects.
    auto project_schema = new catalog::Schema(project_columns); 
    auto project_node = std::make_unique<ProjectPlanNode>(project_schema, project_columns);
    project_node->AddChild(std::move(scan_node));

    return project_node;
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanInsert(const AstInsertStmt& stmt) {
    // 1. Catalog Binding
    std::string table_name = stmt.table_name;
    const catalog::Schema* table_schema = catalog_->GetTableSchema(table_name);

    // 2. Extract Values (Constant Folding placeholder)
    std::vector<std::vector<std::string>> raw_values;
    std::vector<std::string> row_vals;
    
    for (const auto& val_node : stmt.values) {
        if (val_node->kind == AstNodeKind::EXPR_LITERAL) {
            const auto& literal = ast_cast<AstLiteral>(*val_node);
            row_vals.push_back(literal.value);
        } else {
            throw std::runtime_error("Only literal values are supported in INSERT currently.");
        }
    }
    raw_values.push_back(row_vals);

    // Generate Insert node
    return std::make_unique<InsertPlanNode>(table_schema, table_name, raw_values);
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanCreateTable(const AstCreateTableStmt& stmt) {
    std::vector<catalog::ColumnDef> columns;
    for (const auto& col_ast : stmt.columns) {
        const auto&       col_def = ast_cast<AstColumnDef>(*col_ast);
        catalog::DataType type;
        uint32_t          size = 0;
        ParseColumnType(col_def.type_name, type, size);
        columns.emplace_back(col_def.col_name, type, size);
    }

    return std::make_unique<CreateTablePlanNode>(stmt.table_name, std::move(columns));
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanShow(const AstShowStmt& stmt) {
    return std::make_unique<ShowPlanNode>(stmt.show_tables, stmt.table_name);
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanDelete(const AstDeleteStmt& stmt) {
    const catalog::Schema* table_schema = catalog_->GetTableSchema(stmt.table_name);
    auto delete_node = std::make_unique<DeletePlanNode>(table_schema, stmt.table_name);

    if (stmt.where_clause) {
        std::vector<PredicateInfo> predicates;
        ExtractPredicates(stmt.where_clause.get(), predicates);
        ValidatePredicateColumns(table_schema, predicates);
        delete_node->SetPredicates(std::move(predicates));
    }

    return delete_node;
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanUpdate(const AstUpdateStmt& stmt) {
    const catalog::Schema* table_schema = catalog_->GetTableSchema(stmt.table_name);

    std::vector<UpdateAssignment> assignments;
    for (const auto& assign_node : stmt.assignments) {
        const auto& assign = ast_cast<AstAssignment>(*assign_node);
        if (!assign.value || assign.value->kind != AstNodeKind::EXPR_LITERAL) {
            throw std::runtime_error("Only literal values are supported in UPDATE SET.");
        }
        const auto& lit = ast_cast<AstLiteral>(*assign.value);
        assignments.push_back(
            UpdateAssignment{assign.column, lit.value, lit.tag == AstLiteral::Tag::STRING});
    }

    auto update_node =
        std::make_unique<UpdatePlanNode>(table_schema, stmt.table_name, std::move(assignments));

    if (stmt.where_clause) {
        std::vector<PredicateInfo> predicates;
        ExtractPredicates(stmt.where_clause.get(), predicates);
        ValidatePredicateColumns(table_schema, predicates);
        update_node->SetPredicates(std::move(predicates));
    }

    return update_node;
}

std::unique_ptr<AbstractPlanNode> QueryPlanner::PlanAlterTable(const AstAlterTableStmt& stmt) {
    const catalog::Schema* table_schema = catalog_->GetTableSchema(stmt.table_name);
    const auto&            cols         = table_schema->GetColumns();

    if (stmt.operation == AstAlterTableStmt::Operation::ADD_COLUMN) {
        for (const auto& col : cols) {
            if (col.name == stmt.column_name) {
                throw std::runtime_error("Duplicate column name: " + stmt.column_name);
            }
        }
        catalog::DataType type;
        uint32_t          size = 0;
        ParseColumnType(stmt.column_type, type, size);
        return std::make_unique<AlterTablePlanNode>(stmt.table_name, AlterOperation::ADD_COLUMN,
                                                    stmt.column_name, type, size);
    }

    bool found = false;
    for (const auto& col : cols) {
        if (col.name == stmt.column_name) {
            found = true;
            break;
        }
    }
    if (!found) {
        throw std::runtime_error("Column not found for DROP COLUMN: " + stmt.column_name);
    }
    if (cols.size() <= 1) {
        throw std::runtime_error("Cannot drop the last remaining column in table: " +
                                 stmt.table_name);
    }
    return std::make_unique<AlterTablePlanNode>(stmt.table_name, AlterOperation::DROP_COLUMN,
                                                stmt.column_name);
}

} // namespace planner
