#ifndef EXECUTOR_H
#define EXECUTOR_H

#include "../catalog/catalog.h"
#include "../planner/plan_node.h"
#include "storage_engine/row_storage.hpp"

#include <map>
#include <cctype>
#include <cstring>
#include <stdexcept>

namespace executar
{

	/*
	- QueryResult: structured output from the executor.
	- column_names: projected column names in order.
	- rows: vector of projected row values.

	- The executor returns this to the caller (CLI).
	- The CLI decides how to display it.

	- VarChar strings in ColumnValue are heap-allocated.
	- QueryResult destructor frees them automatically.
	*/

	struct QueryResult
	{
		vector<string>                 column_names;
		vector<vector<ColumnValue>>    rows;

		QueryResult() = default;
		~QueryResult() {
			for (auto& r : rows) {
				for (auto& val : r) {
					if (val.type == DATA_TYPE::VARCHAR && val.value.VARCHAR.str) {
						delete[] val.value.VARCHAR.str;
						val.value.VARCHAR.str = nullptr;
					}
				}
			}
		}
		QueryResult(QueryResult&&) = default;
		QueryResult& operator=(QueryResult&&) = default;
		QueryResult(const QueryResult&) = delete;
		QueryResult& operator=(const QueryResult&) = delete;
	};

	/*
	- Executor: takes a plan tree and executes it against the storage engine.
	# Responsibilities:
	   - Execute INSERT, SELECT, CREATE TABLE, SHOW, DELETE, UPDATE, ALTER TABLE plans
	   - Coordinate with catalog for schema resolution
	   - Manage page-level I/O via Pager
	   - Serialize/deserialize rows
	   - Evaluate WHERE predicates during scans
	
	# Out of scope:
	   - No parsing or tokenization
	   - No direct buffer pool management
	   - No query optimization
	*/

	class Executor {
		public:
			Executor(catalog::Catalog* catalog, const string& data_dir);

			/*
			- Execute a plan and return structured results.
			- Throws runtime_error on errors.
			*/
			QueryResult Execute(planner::AbstractPlanNode* plan);

		private:
			QueryResult ExecuteProject(planner::ProjectPlanNode* plan);
			QueryResult ExecuteSeqScan(planner::SeqScanPlanNode*     scan_node,
									const vector<catalog::ColumnDef>& project_columns);
			QueryResult ExecuteInsert(planner::InsertPlanNode* plan);
			QueryResult ExecuteCreateTable(planner::CreateTablePlanNode* plan);
			QueryResult ExecuteShow(planner::ShowPlanNode* plan);
			QueryResult ExecuteDelete(planner::DeletePlanNode* plan);
			QueryResult ExecuteUpdate(planner::UpdatePlanNode* plan);
			QueryResult ExecuteAlterTable(planner::AlterTablePlanNode* plan);

			// Storage engine helpers
			Schema BuildStorageSchema(const catalog::Schema* cat_schema);
			ColumnValue StringToColumnValue(const string& str, catalog::DataType type);
			ColumnValue CloneColumnValue(const ColumnValue& val);
			ColumnValue DefaultColumnValue(catalog::DataType type);
			void AppendSerializedRow(pager::Pager& pager, const uint8_t* row_data, uint32_t size);

			// Predicate evaluation
			bool EvaluatePredicate(const vector<ColumnValue>&        row_values,
								const catalog::Schema*              schema,
								const vector<planner::PredicateInfo>& predicates);

			// Page-level helpers
			pager::Pager& GetTablePager(const string& table_name);
			string   TableDataPath(const string& table_name) const;

			catalog::Catalog*                        catalog_;
			string                               data_dir_;
			map<string, unique_ptr<pager::Pager>> pagers_;
	};
}

#endif
