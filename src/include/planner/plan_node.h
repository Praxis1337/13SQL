#ifndef PLAN_NODE_H
#define PLAN_NODE_H

#include "../catalog/schema.h"
#include "../../parser/sql_defs.h"

#include <memory>
#include <string>
#include <vector>

using namespace std;

namespace planner
{
	enum class PlanNodeType 
	{
		SEQ_SCAN, PROJECT, INSERT, CREATE_TABLE, SHOW, DELETE, UPDATE, ALTER_TABLE
	};

	struct UpdateAssignment {
		string column_name;
		string literal_value;
		bool   is_string_literal;
	};

	enum class AlterOperation {
		ADD_COLUMN,
		DROP_COLUMN
	};

	/*
	* PredicateInfo: represents a single WHERE condition (column OP literal).
	* The executor uses this to filter rows during table scans.
	*/
	struct PredicateInfo {
		string  column_name;      // column to compare against
		SqlBinaryOp  op;               // =, !=, <, >, <=, >=
		string  literal_value;    // the literal as a string
		bool         is_string_literal; // true if original literal was a string
	};

	/**
	 * Abstract base class for all physical plan nodes.
	 */
	class AbstractPlanNode {
		protected:
			PlanNodeType                                   type_;
			std::vector<std::unique_ptr<AbstractPlanNode>> children_;
			const catalog::Schema*                         output_schema_;

		public:
			AbstractPlanNode(PlanNodeType type, const catalog::Schema* output_schema)
				: type_(type), output_schema_(output_schema) {}

			virtual ~AbstractPlanNode() = default;

			PlanNodeType GetType() const {
				return type_;
			}
			const catalog::Schema* GetOutputSchema() const {
				return output_schema_;
			}

			const AbstractPlanNode* GetChildAt(size_t index) const {
				if (index < children_.size()) {
					return children_[index].get();
				}
				return nullptr;
			}

			void AddChild(unique_ptr<AbstractPlanNode> child) {
				children_.push_back(std::move(child));
			}
	};

	/**
	 * Sequential Scan Node: Scans every row in a table.
	 */
	class SeqScanPlanNode : public AbstractPlanNode {
	private:
		std::string           table_name_;
		std::vector<PredicateInfo> predicates_;

	public:
		SeqScanPlanNode(const catalog::Schema* output_schema, string table_name)
			: AbstractPlanNode(PlanNodeType::SEQ_SCAN, output_schema),
			table_name_(std::move(table_name)) {}

		const std::string& GetTableName() const {
			return table_name_;
		}

		void SetPredicates(std::vector<PredicateInfo> predicates) {
			predicates_ = std::move(predicates);
		}

		const vector<PredicateInfo>& GetPredicates() const {
			return predicates_;
		}

		bool HasPredicates() const {
			return !predicates_.empty();
		}
	};

	/**
	 * Projection Node: Extracts specific byte-ranges (columns) from a row.
	 * Currently, we can represent the projected columns as a list of byte offsets and sizes,
	 * or simply rely on the output schema of the Project node to define what to extract.
	 * For simplicity, we keep the physical column definitions (offset, size) in a vector.
	 */
	class ProjectPlanNode : public AbstractPlanNode {
	private:
		// Physical columns to extract from the child's output row
		vector<catalog::ColumnDef> project_columns_;

	public:
		ProjectPlanNode(const catalog::Schema*          output_schema,
						std::vector<catalog::ColumnDef> project_columns)
			: AbstractPlanNode(PlanNodeType::PROJECT, output_schema),
			project_columns_(std::move(project_columns)) {}

		~ProjectPlanNode() override {
			delete output_schema_;
		}

		const std::vector<catalog::ColumnDef>& GetProjectColumns() const {
			return project_columns_;
		}
	};

	/**
	 * Insert Node: Inserts raw byte values into a table.
	 */
	class InsertPlanNode : public AbstractPlanNode {
	private:
		std::string table_name_;
		std::vector<std::vector<std::string>>
			raw_values_; // Simplified: string representation of values to insert

	public:
		InsertPlanNode(const catalog::Schema* output_schema, std::string table_name,
					std::vector<std::vector<std::string>> raw_values)
			: AbstractPlanNode(PlanNodeType::INSERT, output_schema), table_name_(std::move(table_name)),
			raw_values_(std::move(raw_values)) {}

		const std::string& GetTableName() const {
			return table_name_;
		}
		const std::vector<std::vector<std::string>>& GetRawValues() const {
			return raw_values_;
		}
	};

	/**
	 * Create Table Node: Creates a new table and registers its schema in the catalog.
	 */
	class CreateTablePlanNode : public AbstractPlanNode {
	private:
		std::string table_name_;
		std::vector<catalog::ColumnDef> columns_;

	public:
		CreateTablePlanNode(std::string table_name, std::vector<catalog::ColumnDef> columns)
			: AbstractPlanNode(PlanNodeType::CREATE_TABLE, nullptr),
			table_name_(std::move(table_name)), columns_(std::move(columns)) {}

		const std::string& GetTableName() const { return table_name_; }
		const std::vector<catalog::ColumnDef>& GetColumns() const { return columns_; }
	};

	/**
	 * Show Node: Retrieves metadata about tables or columns.
	 */
	class ShowPlanNode : public AbstractPlanNode {
	private:
		bool show_tables_;
		std::string table_name_;

	public:
		ShowPlanNode(bool show_tables, std::string table_name = "")
			: AbstractPlanNode(PlanNodeType::SHOW, nullptr),
			show_tables_(show_tables), table_name_(std::move(table_name)) {}

		bool IsShowTables() const { return show_tables_; }
		const std::string& GetTableName() const { return table_name_; }
	};

	class DeletePlanNode : public AbstractPlanNode {
	private:
		string           table_name_;
		vector<PredicateInfo> predicates_;

	public:
		DeletePlanNode(const catalog::Schema* output_schema, string table_name)
			: AbstractPlanNode(PlanNodeType::DELETE, output_schema),
			table_name_(std::move(table_name)) {}

		const string& GetTableName() const { return table_name_; }

		void SetPredicates(vector<PredicateInfo> predicates) {
			predicates_ = std::move(predicates);
		}

		const vector<PredicateInfo>& GetPredicates() const { return predicates_; }

		bool HasPredicates() const { return !predicates_.empty(); }
	};

	class UpdatePlanNode : public AbstractPlanNode {
	private:
		string                   table_name_;
		vector<UpdateAssignment> assignments_;
		vector<PredicateInfo>    predicates_;

	public:
		UpdatePlanNode(const catalog::Schema* output_schema, string table_name,
		               vector<UpdateAssignment> assignments)
		    : AbstractPlanNode(PlanNodeType::UPDATE, output_schema),
		      table_name_(std::move(table_name)),
		      assignments_(std::move(assignments)) {}

		const string& GetTableName() const { return table_name_; }
		const vector<UpdateAssignment>& GetAssignments() const { return assignments_; }

		void SetPredicates(vector<PredicateInfo> predicates) {
			predicates_ = std::move(predicates);
		}

		const vector<PredicateInfo>& GetPredicates() const { return predicates_; }
		bool HasPredicates() const { return !predicates_.empty(); }
	};

	class AlterTablePlanNode : public AbstractPlanNode {
	private:
		string            table_name_;
		AlterOperation    operation_;
		string            column_name_;
		catalog::DataType column_type_;
		uint32_t          column_size_;

	public:
		AlterTablePlanNode(string table_name, AlterOperation operation, string column_name,
		                   catalog::DataType column_type = catalog::DataType::INT32,
		                   uint32_t column_size          = 0)
		    : AbstractPlanNode(PlanNodeType::ALTER_TABLE, nullptr),
		      table_name_(std::move(table_name)),
		      operation_(operation),
		      column_name_(std::move(column_name)),
		      column_type_(column_type),
		      column_size_(column_size) {}

		const string&     GetTableName() const { return table_name_; }
		AlterOperation    GetOperation() const { return operation_; }
		const string&     GetColumnName() const { return column_name_; }
		catalog::DataType GetColumnType() const { return column_type_; }
		uint32_t          GetColumnSize() const { return column_size_; }
	};

} // namespace planner

#endif // PLAN_NODE_H
