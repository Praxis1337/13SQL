#include "executor/executor.hpp"
#include "page_ops.hpp"
#include "storage/pager/pager.hpp"

#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace executar {
Executor::Executor(catalog::Catalog* catalog, const string& data_dir)
    : catalog_(catalog), data_dir_(data_dir) {}

QueryResult Executor::Execute(planner::AbstractPlanNode* plan) {
	switch (plan->GetType()) {
	case planner::PlanNodeType::PROJECT:
		return ExecuteProject(static_cast<planner::ProjectPlanNode*>(plan));
	case planner::PlanNodeType::INSERT:
		return ExecuteInsert(static_cast<planner::InsertPlanNode*>(plan));
	case planner::PlanNodeType::CREATE_TABLE:
		return ExecuteCreateTable(static_cast<planner::CreateTablePlanNode*>(plan));
	case planner::PlanNodeType::SHOW:
		return ExecuteShow(static_cast<planner::ShowPlanNode*>(plan));
	case planner::PlanNodeType::DELETE:
		return ExecuteDelete(static_cast<planner::DeletePlanNode*>(plan));
	case planner::PlanNodeType::UPDATE:
		return ExecuteUpdate(static_cast<planner::UpdatePlanNode*>(plan));
	case planner::PlanNodeType::ALTER_TABLE:
		return ExecuteAlterTable(static_cast<planner::AlterTablePlanNode*>(plan));
	default:
		throw runtime_error("Unknown/unsupported plan node type: " +
		                    to_string(static_cast<int>(plan->GetType())));
	}
}

QueryResult Executor::ExecuteProject(planner::ProjectPlanNode* plan) {
	planner::AbstractPlanNode* child = const_cast<planner::AbstractPlanNode*>(plan->GetChildAt(0));
	if (!child) {
		throw runtime_error("Project node has no child");
	}
	if (child->GetType() == planner::PlanNodeType::SEQ_SCAN) {
		auto scan_node = static_cast<planner::SeqScanPlanNode*>(child);
		return ExecuteSeqScan(scan_node, plan->GetProjectColumns());
	}
	throw runtime_error("Unsupported child node type for Project: " +
	                    to_string(static_cast<int>(child->GetType())));
}

QueryResult Executor::ExecuteSeqScan(planner::SeqScanPlanNode*         scan_node,
                                     const vector<catalog::ColumnDef>& project_columns) {
	QueryResult result;
	for (const auto& col : project_columns) {
		result.column_names.push_back(col.name);
	}

	string                 table_name     = scan_node->GetTableName();
	const catalog::Schema* table_schema   = catalog_->GetTableSchema(table_name);
	const auto&            table_cols     = table_schema->GetColumns();
	Schema                 storage_schema = BuildStorageSchema(table_schema);
	pager::Pager&          pager          = GetTablePager(table_name);

	// Resolve projection column indices upfront to avoid leaking copies on error.
	vector<size_t> proj_indices;
	proj_indices.reserve(project_columns.size());
	for (const auto& proj_col : project_columns) {
		size_t col_idx = static_cast<size_t>(-1);
		for (size_t c = 0; c < table_cols.size(); ++c) {
			if (table_cols[c].name == proj_col.name) {
				col_idx = c;
				break;
			}
		}
		if (col_idx == static_cast<size_t>(-1)) {
			throw runtime_error("Projected column " + proj_col.name + " not found in schema");
		}
		proj_indices.push_back(col_idx);
	}

	uint32_t num_pages = pager.page_count();
	uint8_t  buffer[PAGE_SIZE];

	for (uint32_t page_id = 0; page_id < num_pages; ++page_id) {
		string err;
		if (!pager.read_page(page_id, buffer, &err)) {
			throw runtime_error("Failed to read page " + to_string(page_id) + ": " + err);
		}

		PageHeader* header = reinterpret_cast<PageHeader*>(buffer);
		if (header->magic != PAGE_MAGIC) {
			continue;
		}

		uint32_t num_slots = (header->slot_end_offset - sizeof(PageHeader)) / sizeof(Slot);
		Slot*    slots     = reinterpret_cast<Slot*>(buffer + sizeof(PageHeader));

		for (uint32_t i = 0; i < num_slots; ++i) {
			Slot& slot = slots[i];
			if (!(slot.offsetAndFlag & FLAG_MASK)) {
				continue;
			}

			uint32_t offset = slot.offsetAndFlag & OFFSET_MASK;
			Row      row_view;
			row_view.row_ptr  = buffer + offset;
			row_view.row_size = slot.size;

			vector<ColumnValue> deserialized_values = deserializeRow(storage_schema, row_view);

			if (scan_node->HasPredicates()) {
				bool matched = false;
				try {
					matched = EvaluatePredicate(deserialized_values, table_schema,
					                            scan_node->GetPredicates());
				} catch (...) {
					FreeValues(deserialized_values);
					throw;
				}
				if (!matched) {
					FreeValues(deserialized_values);
					continue;
				}
			}

			vector<ColumnValue> projected_row;
			projected_row.reserve(proj_indices.size());
			for (size_t col_idx : proj_indices) {
				projected_row.push_back(CloneColumnValue(deserialized_values[col_idx]));
			}

			FreeValues(deserialized_values);
			result.rows.push_back(std::move(projected_row));
		}
	}

	return result;
}

QueryResult Executor::ExecuteInsert(planner::InsertPlanNode* plan) {
	QueryResult            result;
	string                 table_name   = plan->GetTableName();
	const catalog::Schema* table_schema = catalog_->GetTableSchema(table_name);
	pager::Pager&          pager        = GetTablePager(table_name);

	const auto& columns        = table_schema->GetColumns();
	Schema      storage_schema = BuildStorageSchema(table_schema);

	int row_count = 0;

	for (const auto& row_strings : plan->GetRawValues()) {
		if (row_strings.size() != columns.size()) {
			throw runtime_error("Insert column count mismatch: expected " +
			                    to_string(columns.size()) + ", got " +
			                    to_string(row_strings.size()));
		}

		vector<ColumnValue> row_values;
		row_values.reserve(row_strings.size());
		try {
			for (size_t i = 0; i < row_strings.size(); ++i) {
				if (columns[i].type == catalog::DataType::VARCHAR &&
				    row_strings[i].size() > columns[i].size) {
					throw runtime_error("VARCHAR value for column '" + columns[i].name +
					                    "' exceeds max length " + to_string(columns[i].size));
				}
				row_values.push_back(StringToColumnValue(row_strings[i], columns[i].type));
			}
		} catch (...) {
			FreeValues(row_values);
			throw;
		}

		uint32_t size = GetRowSerializedSize(row_values);
		if (size + sizeof(Slot) + sizeof(PageHeader) > PAGE_SIZE) {
			FreeValues(row_values);
			throw runtime_error("Row size exceeds maximum page capacity");
		}

		uint8_t row_buffer[PAGE_SIZE];
		Row     free_row;
		free_row.row_ptr  = row_buffer;
		free_row.row_size = size;

		serializeRow(storage_schema, row_values, free_row);
		FreeValues(row_values);

		AppendSerializedRow(pager, row_buffer, size);
		++row_count;
	}

	result.column_names = {"rows_inserted"};
	vector<ColumnValue> row;
	row.emplace_back(row_count);
	result.rows.push_back(std::move(row));
	return result;
}

QueryResult Executor::ExecuteCreateTable(planner::CreateTablePlanNode* plan) {
	catalog_->CreateTable(plan->GetTableName(), plan->GetColumns());

	QueryResult result;
	result.column_names = {"success"};
	string msg          = "table '" + plan->GetTableName() + "' created";
	char*  buf          = new char[msg.size() + 1];
	std::memcpy(buf, msg.c_str(), msg.size() + 1);
	vector<ColumnValue> row;
	row.emplace_back(VarChar{buf, static_cast<uint16_t>(msg.size())});
	result.rows.push_back(std::move(row));
	return result;
}

QueryResult Executor::ExecuteShow(planner::ShowPlanNode* plan) {
	QueryResult result;

	if (plan->IsShowTables()) {
		result.column_names = {"Table Name"};
		auto tables         = catalog_->GetTableNames();
		for (const auto& t : tables) {
			char* name = new char[t.size() + 1];
			std::memcpy(name, t.c_str(), t.size() + 1);
			vector<ColumnValue> row;
			row.emplace_back(VarChar{name, static_cast<uint16_t>(t.size())});
			result.rows.push_back(std::move(row));
		}
	} else {
		result.column_names = {"Column Name", "Type", "Size"};
		auto schema         = catalog_->GetTableSchema(plan->GetTableName());
		for (const auto& col : schema->GetColumns()) {
			string type_str = catalog::DataTypeToString(col.type);
			string size_str = to_string(col.size);

			char* cname = new char[col.name.size() + 1];
			std::memcpy(cname, col.name.c_str(), col.name.size() + 1);
			char* tname = new char[type_str.size() + 1];
			std::memcpy(tname, type_str.c_str(), type_str.size() + 1);
			char* sname = new char[size_str.size() + 1];
			std::memcpy(sname, size_str.c_str(), size_str.size() + 1);

			vector<ColumnValue> row;
			row.emplace_back(VarChar{cname, static_cast<uint16_t>(col.name.size())});
			row.emplace_back(VarChar{tname, static_cast<uint16_t>(type_str.size())});
			row.emplace_back(VarChar{sname, static_cast<uint16_t>(size_str.size())});
			result.rows.push_back(std::move(row));
		}
	}

	return result;
}

QueryResult Executor::ExecuteDelete(planner::DeletePlanNode* plan) {
	string                 table_name     = plan->GetTableName();
	const catalog::Schema* table_schema   = catalog_->GetTableSchema(table_name);
	Schema                 storage_schema = BuildStorageSchema(table_schema);
	pager::Pager&          pager          = GetTablePager(table_name);

	uint32_t num_pages = pager.page_count();
	uint8_t  buffer[PAGE_SIZE];
	int      deleted_count = 0;

	for (uint32_t page_id = 0; page_id < num_pages; ++page_id) {
		string err;
		if (!pager.read_page(page_id, buffer, &err)) {
			throw runtime_error("Failed to read page " + to_string(page_id) + ": " + err);
		}

		PageHeader* header = reinterpret_cast<PageHeader*>(buffer);
		if (header->magic != PAGE_MAGIC) {
			continue;
		}

		uint32_t num_slots  = (header->slot_end_offset - sizeof(PageHeader)) / sizeof(Slot);
		Slot*    slots      = reinterpret_cast<Slot*>(buffer + sizeof(PageHeader));
		bool     page_dirty = false;

		for (uint32_t i = 0; i < num_slots; ++i) {
			Slot& slot = slots[i];
			if (!(slot.offsetAndFlag & FLAG_MASK)) {
				continue;
			}

			uint32_t offset = slot.offsetAndFlag & OFFSET_MASK;
			Row      row_view;
			row_view.row_ptr  = buffer + offset;
			row_view.row_size = slot.size;

			vector<ColumnValue> row_values = deserializeRow(storage_schema, row_view);

			bool should_delete = true;
			if (plan->HasPredicates()) {
				try {
					should_delete =
					    EvaluatePredicate(row_values, table_schema, plan->GetPredicates());
				} catch (...) {
					FreeValues(row_values);
					throw;
				}
			}

			FreeValues(row_values);

			if (should_delete) {
				slot.offsetAndFlag &= ~FLAG_MASK;
				page_dirty = true;
				++deleted_count;
			}
		}

		if (page_dirty) {
			if (!pager.write_page(page_id, buffer, &err)) {
				throw runtime_error("Failed to write page after delete: " + err);
			}
		}
	}

	QueryResult result;
	result.column_names = {"rows_deleted"};
	vector<ColumnValue> row;
	row.emplace_back(deleted_count);
	result.rows.push_back(std::move(row));
	return result;
}

QueryResult Executor::ExecuteUpdate(planner::UpdatePlanNode* plan) {
	string                 table_name     = plan->GetTableName();
	const catalog::Schema* table_schema   = catalog_->GetTableSchema(table_name);
	const auto&            col_defs       = table_schema->GetColumns();
	Schema                 storage_schema = BuildStorageSchema(table_schema);
	pager::Pager&          pager          = GetTablePager(table_name);

	struct ResolvedAssignment {
		size_t      col_idx;
		ColumnValue value;
	};

	vector<ResolvedAssignment> resolved;
	resolved.reserve(plan->GetAssignments().size());
	auto free_resolved = [&]() {
		for (auto& a : resolved) {
			if (a.value.type == DATA_TYPE::VARCHAR && a.value.value.VARCHAR.str) {
				delete[] a.value.value.VARCHAR.str;
				a.value.value.VARCHAR.str = nullptr;
			}
		}
	};

	try {
		for (const auto& assign : plan->GetAssignments()) {
			size_t col_idx = static_cast<size_t>(-1);
			for (size_t i = 0; i < col_defs.size(); ++i) {
				if (col_defs[i].name == assign.column_name) {
					col_idx = i;
					break;
				}
			}
			if (col_idx == static_cast<size_t>(-1)) {
				throw runtime_error("Unknown column in UPDATE SET: " + assign.column_name);
			}
			const auto& col_def = col_defs[col_idx];
			if (col_def.type == catalog::DataType::VARCHAR) {
				if (!assign.is_string_literal) {
					throw runtime_error("Type mismatch in UPDATE SET: VARCHAR column '" +
					                    col_def.name + "' requires string literal");
				}
				if (assign.literal_value.size() > col_def.size) {
					throw runtime_error("VARCHAR value for column '" + col_def.name +
					                    "' exceeds max length " + to_string(col_def.size));
				}
			}
			resolved.push_back(
			    {col_idx, StringToColumnValue(assign.literal_value, col_def.type)});
		}
	} catch (...) {
		free_resolved();
		throw;
	}

	uint32_t                num_pages = pager.page_count();
	uint8_t                 buffer[PAGE_SIZE];
	int                     updated_count = 0;
	vector<vector<uint8_t>> relocated_rows;

	try {
		for (uint32_t page_id = 0; page_id < num_pages; ++page_id) {
			string err;
			if (!pager.read_page(page_id, buffer, &err)) {
				throw runtime_error("Failed to read page " + to_string(page_id) + ": " + err);
			}

			PageHeader* header = reinterpret_cast<PageHeader*>(buffer);
			if (header->magic != PAGE_MAGIC) {
				continue;
			}

			uint32_t num_slots  = (header->slot_end_offset - sizeof(PageHeader)) / sizeof(Slot);
			Slot*    slots      = reinterpret_cast<Slot*>(buffer + sizeof(PageHeader));
			bool     page_dirty = false;

			for (uint32_t i = 0; i < num_slots; ++i) {
				Slot& slot = slots[i];
				if (!(slot.offsetAndFlag & FLAG_MASK)) {
					continue;
				}

				uint32_t offset = slot.offsetAndFlag & OFFSET_MASK;
				Row      row_view;
				row_view.row_ptr  = buffer + offset;
				row_view.row_size = slot.size;

				vector<ColumnValue> row_values = deserializeRow(storage_schema, row_view);

				bool should_update = true;
				if (plan->HasPredicates()) {
					try {
						should_update =
						    EvaluatePredicate(row_values, table_schema, plan->GetPredicates());
					} catch (...) {
						FreeValues(row_values);
						throw;
					}
				}

				if (!should_update) {
					FreeValues(row_values);
					continue;
				}

				for (const auto& assign : resolved) {
					ColumnValue& dst = row_values[assign.col_idx];
					if (dst.type == DATA_TYPE::VARCHAR && dst.value.VARCHAR.str) {
						delete[] dst.value.VARCHAR.str;
						dst.value.VARCHAR.str = nullptr;
					}
					dst = CloneColumnValue(assign.value);
				}

				uint32_t new_size = GetRowSerializedSize(row_values);
				if (new_size + sizeof(Slot) + sizeof(PageHeader) > PAGE_SIZE) {
					FreeValues(row_values);
					throw runtime_error("Updated row size exceeds maximum page capacity");
				}

				vector<uint8_t> new_row_bytes(new_size);
				Row             new_row;
				new_row.row_ptr  = new_row_bytes.data();
				new_row.row_size = new_size;
				serializeRow(storage_schema, row_values, new_row);
				FreeValues(row_values);

				if (new_size <= slot.size) {
					std::memcpy(buffer + offset, new_row_bytes.data(), new_size);
					slot.size = static_cast<uint16_t>(new_size);
				} else {
					slot.offsetAndFlag &= ~FLAG_MASK;
					relocated_rows.push_back(std::move(new_row_bytes));
				}

				page_dirty = true;
				++updated_count;
			}

			if (page_dirty) {
				if (!pager.write_page(page_id, buffer, &err)) {
					throw runtime_error("Failed to write page after update: " + err);
				}
			}
		}

		for (const auto& row_bytes : relocated_rows) {
			AppendSerializedRow(pager, row_bytes.data(), static_cast<uint32_t>(row_bytes.size()));
		}
	} catch (...) {
		free_resolved();
		throw;
	}

	free_resolved();

	QueryResult result;
	result.column_names = {"rows_updated"};
	vector<ColumnValue> row;
	row.emplace_back(updated_count);
	result.rows.push_back(std::move(row));
	return result;
}

QueryResult Executor::ExecuteAlterTable(planner::AlterTablePlanNode* plan) {
	string                 table_name     = plan->GetTableName();
	const catalog::Schema* old_cat_schema = catalog_->GetTableSchema(table_name);
	const auto&            old_cols       = old_cat_schema->GetColumns();
	Schema                 old_storage    = BuildStorageSchema(old_cat_schema);

	vector<catalog::ColumnDef> new_cols = old_cols;
	size_t                     drop_idx = static_cast<size_t>(-1);

	if (plan->GetOperation() == planner::AlterOperation::ADD_COLUMN) {
		for (const auto& col : old_cols) {
			if (col.name == plan->GetColumnName()) {
				throw runtime_error("Duplicate column name: " + plan->GetColumnName());
			}
		}
		new_cols.emplace_back(plan->GetColumnName(), plan->GetColumnType(), plan->GetColumnSize());
	} else {
		for (size_t i = 0; i < old_cols.size(); ++i) {
			if (old_cols[i].name == plan->GetColumnName()) {
				drop_idx = i;
				break;
			}
		}
		if (drop_idx == static_cast<size_t>(-1)) {
			throw runtime_error("Column not found for DROP COLUMN: " + plan->GetColumnName());
		}
		if (old_cols.size() <= 1) {
			throw runtime_error("Cannot drop the last remaining column in table: " + table_name);
		}
		new_cols.erase(new_cols.begin() + static_cast<std::ptrdiff_t>(drop_idx));
	}

	catalog::Schema new_cat_schema(new_cols);
	Schema          new_storage = BuildStorageSchema(&new_cat_schema);
	pager::Pager&   pager       = GetTablePager(table_name);

	uint32_t old_page_count = pager.page_count();
	uint8_t  read_buf[PAGE_SIZE];

	vector<array<uint8_t, PAGE_SIZE>> new_pages;
	auto start_new_page = [&]() -> uint8_t* {
		new_pages.emplace_back();
		InitPageHeader(new_pages.back().data(), static_cast<uint64_t>(new_pages.size() - 1));
		return new_pages.back().data();
	};

	for (uint32_t page_id = 0; page_id < old_page_count; ++page_id) {
		string err;
		if (!pager.read_page(page_id, read_buf, &err)) {
			throw runtime_error("Failed to read page " + to_string(page_id) + ": " + err);
		}

		PageHeader* header = reinterpret_cast<PageHeader*>(read_buf);
		if (header->magic != PAGE_MAGIC) {
			continue;
		}

		uint32_t num_slots = (header->slot_end_offset - sizeof(PageHeader)) / sizeof(Slot);
		Slot*    slots     = reinterpret_cast<Slot*>(read_buf + sizeof(PageHeader));

		for (uint32_t i = 0; i < num_slots; ++i) {
			Slot& slot = slots[i];
			if (!(slot.offsetAndFlag & FLAG_MASK)) {
				continue;
			}

			uint32_t offset = slot.offsetAndFlag & OFFSET_MASK;
			Row      row_view;
			row_view.row_ptr  = read_buf + offset;
			row_view.row_size = slot.size;

			vector<ColumnValue> old_values = deserializeRow(old_storage, row_view);
			vector<ColumnValue> new_values;
			new_values.reserve(new_cols.size());

			if (plan->GetOperation() == planner::AlterOperation::ADD_COLUMN) {
				new_values = std::move(old_values);
				new_values.push_back(DefaultColumnValue(plan->GetColumnType()));
			} else {
				for (size_t c = 0; c < old_values.size(); ++c) {
					if (c == drop_idx) {
						if (old_values[c].type == DATA_TYPE::VARCHAR &&
						    old_values[c].value.VARCHAR.str) {
							delete[] old_values[c].value.VARCHAR.str;
							old_values[c].value.VARCHAR.str = nullptr;
						}
						continue;
					}
					new_values.push_back(old_values[c]);
				}
			}

			uint32_t new_size = GetRowSerializedSize(new_values);
			if (new_size + sizeof(Slot) + sizeof(PageHeader) > PAGE_SIZE) {
				FreeValues(new_values);
				throw runtime_error("Altered row exceeds maximum page capacity");
			}

			uint8_t row_buf[PAGE_SIZE];
			Row     out_row;
			out_row.row_ptr  = row_buf;
			out_row.row_size = new_size;
			serializeRow(new_storage, new_values, out_row);
			FreeValues(new_values);

			uint32_t needed = new_size + sizeof(Slot);
			if (new_pages.empty() || GetPageFreeSpace(new_pages.back().data()) < needed) {
				start_new_page();
			}
			InsertRowIntoPage(new_pages.back().data(), row_buf, new_size);
		}
	}

	string err;
	for (uint32_t i = 0; i < static_cast<uint32_t>(new_pages.size()); ++i) {
		if (!pager.write_page(i, new_pages[i].data(), &err)) {
			throw runtime_error("Failed to write migrated page " + to_string(i) + ": " + err);
		}
	}

	array<uint8_t, PAGE_SIZE> zero_page{};
	for (uint32_t i = static_cast<uint32_t>(new_pages.size()); i < old_page_count; ++i) {
		if (!pager.write_page(i, zero_page.data(), &err)) {
			throw runtime_error("Failed to clear stale page " + to_string(i) + ": " + err);
		}
	}

	catalog_->UpdateTableSchema(table_name, new_cols);

	QueryResult result;
	result.column_names = {"success"};
	string msg          = "table '" + table_name + "' altered";
	char*  buf          = new char[msg.size() + 1];
	std::memcpy(buf, msg.c_str(), msg.size() + 1);
	vector<ColumnValue> row;
	row.emplace_back(VarChar{buf, static_cast<uint16_t>(msg.size())});
	result.rows.push_back(std::move(row));
	return result;
}

Schema Executor::BuildStorageSchema(const catalog::Schema* cat_schema) {
	Schema storage_schema;
	storage_schema.id   = 0;
	storage_schema.name = "table";

	for (const auto& col : cat_schema->GetColumns()) {
		DATA_TYPE stype;
		uint16_t  max_size = 0;
		switch (col.type) {
		case catalog::DataType::INT32:
			stype = DATA_TYPE::INT32;
			break;
		case catalog::DataType::FLOAT64:
			stype = DATA_TYPE::FLOAT64;
			break;
		case catalog::DataType::VARCHAR:
			stype    = DATA_TYPE::VARCHAR;
			max_size = static_cast<uint16_t>(col.size);
			break;
		case catalog::DataType::BOOLEAN:
			stype = DATA_TYPE::BOOL;
			break;
		}
		storage_schema.columns.emplace_back(col.name, stype, max_size);
	}

	return storage_schema;
}

ColumnValue Executor::StringToColumnValue(const string& str, catalog::DataType type) {
	switch (type) {
	case catalog::DataType::INT32: {
		size_t pos = 0;
		int    val = 0;
		try {
			val = stoi(str, &pos);
		} catch (...) {
			throw runtime_error("Invalid integer value: '" + str + "'");
		}
		if (pos != str.size()) {
			throw runtime_error("Invalid integer value: '" + str + "'");
		}
		return ColumnValue(val);
	}
	case catalog::DataType::FLOAT64: {
		size_t pos = 0;
		double val = 0.0;
		try {
			val = stod(str, &pos);
		} catch (...) {
			throw runtime_error("Invalid float value: '" + str + "'");
		}
		if (pos != str.size() || !std::isfinite(val)) {
			throw runtime_error("Invalid float value: '" + str + "'");
		}
		return ColumnValue(val);
	}
	case catalog::DataType::VARCHAR: {
		uint16_t len = static_cast<uint16_t>(str.size());
		char*    buf = new char[len + 1];
		std::memcpy(buf, str.c_str(), len);
		buf[len] = '\0';
		return ColumnValue(VarChar{buf, len});
	}
	case catalog::DataType::BOOLEAN: {
		string lower;
		lower.reserve(str.size());
		for (unsigned char c : str) {
			lower.push_back(static_cast<char>(std::tolower(c)));
		}
		if (lower == "true" || lower == "1")
			return ColumnValue(true);
		if (lower == "false" || lower == "0")
			return ColumnValue(false);
		throw runtime_error("Invalid boolean value: '" + str + "'");
	}
	default:
		throw runtime_error("Unknown data type for conversion");
	}
}

ColumnValue Executor::CloneColumnValue(const ColumnValue& val) {
	if (val.type == DATA_TYPE::VARCHAR) {
		uint16_t len = val.value.VARCHAR.size;
		char*    buf = new char[len + 1];
		if (len > 0 && val.value.VARCHAR.str != nullptr) {
			std::memcpy(buf, val.value.VARCHAR.str, len);
		}
		buf[len] = '\0';
		return ColumnValue(VarChar{buf, len});
	}
	return val;
}

ColumnValue Executor::DefaultColumnValue(catalog::DataType type) {
	switch (type) {
	case catalog::DataType::INT32:
		return ColumnValue(0);
	case catalog::DataType::FLOAT64:
		return ColumnValue(0.0);
	case catalog::DataType::BOOLEAN:
		return ColumnValue(false);
	case catalog::DataType::VARCHAR: {
		char* buf = new char[1];
		buf[0]    = '\0';
		return ColumnValue(VarChar{buf, 0});
	}
	default:
		throw runtime_error("Unknown data type for default value");
	}
}

void Executor::AppendSerializedRow(pager::Pager& pager, const uint8_t* row_data, uint32_t size) {
	string   err;
	bool     inserted   = false;
	uint32_t page_count = pager.page_count();

	if (page_count > 0) {
		uint32_t last_page_id = page_count - 1;
		uint8_t  page_buffer[PAGE_SIZE];
		if (!pager.read_page(last_page_id, page_buffer, &err)) {
			throw runtime_error("Failed to read last page: " + err);
		}

		uint32_t space_needed    = size + sizeof(Slot);
		uint32_t space_available = GetPageFreeSpace(page_buffer);

		if (IsPageInitialized(page_buffer) && space_available >= space_needed) {
			InsertRowIntoPage(page_buffer, row_data, size);
			if (!pager.write_page(last_page_id, page_buffer, &err)) {
				throw runtime_error("Failed to write page: " + err);
			}
			inserted = true;
		}
	}

	if (!inserted) {
		uint32_t new_page_id = 0;
		if (!pager.allocate_page(new_page_id, &err)) {
			throw runtime_error("Failed to allocate new page: " + err);
		}

		uint8_t page_buffer[PAGE_SIZE];
		InitPageHeader(page_buffer, new_page_id);
		InsertRowIntoPage(page_buffer, row_data, size);

		if (!pager.write_page(new_page_id, page_buffer, &err)) {
			throw runtime_error("Failed to write new page: " + err);
		}
	}
}

bool Executor::EvaluatePredicate(const vector<ColumnValue>&            row_values,
                                 const catalog::Schema*                schema,
                                 const vector<planner::PredicateInfo>& predicates) {
	const auto& col_defs = schema->GetColumns();

	for (const auto& pred : predicates) {
		size_t col_idx = static_cast<size_t>(-1);
		for (size_t i = 0; i < col_defs.size(); ++i) {
			if (col_defs[i].name == pred.column_name) {
				col_idx = i;
				break;
			}
		}
		if (col_idx == static_cast<size_t>(-1)) {
			throw runtime_error("Unknown column in WHERE: " + pred.column_name);
		}

		const ColumnValue& col_val = row_values[col_idx];
		bool               matched = false;

		switch (col_val.type) {
		case DATA_TYPE::INT32: {
			int    lhs = col_val.value.INT32;
			int    rhs = 0;
			size_t pos = 0;
			try {
				rhs = stoi(pred.literal_value, &pos);
			} catch (...) {
				throw runtime_error("Type mismatch in WHERE: INT32 column vs '" +
				                    pred.literal_value + "'");
			}
			if (pos != pred.literal_value.size()) {
				throw runtime_error("Type mismatch in WHERE: INT32 column vs '" +
				                    pred.literal_value + "'");
			}
			switch (pred.op) {
			case OP_EQ:
				matched = (lhs == rhs);
				break;
			case OP_NE:
				matched = (lhs != rhs);
				break;
			case OP_LT:
				matched = (lhs < rhs);
				break;
			case OP_LE:
				matched = (lhs <= rhs);
				break;
			case OP_GT:
				matched = (lhs > rhs);
				break;
			case OP_GE:
				matched = (lhs >= rhs);
				break;
			default:
				throw runtime_error("Unsupported operator for INT32");
			}
			break;
		}
		case DATA_TYPE::FLOAT64: {
			double lhs = col_val.value.FLOAT64;
			double rhs = 0.0;
			size_t pos = 0;
			try {
				rhs = stod(pred.literal_value, &pos);
			} catch (...) {
				throw runtime_error("Type mismatch in WHERE: FLOAT64 column vs '" +
				                    pred.literal_value + "'");
			}
			if (pos != pred.literal_value.size() || !std::isfinite(rhs)) {
				throw runtime_error("Type mismatch in WHERE: FLOAT64 column vs '" +
				                    pred.literal_value + "'");
			}
			switch (pred.op) {
			case OP_EQ:
				matched = (lhs == rhs);
				break;
			case OP_NE:
				matched = (lhs != rhs);
				break;
			case OP_LT:
				matched = (lhs < rhs);
				break;
			case OP_LE:
				matched = (lhs <= rhs);
				break;
			case OP_GT:
				matched = (lhs > rhs);
				break;
			case OP_GE:
				matched = (lhs >= rhs);
				break;
			default:
				throw runtime_error("Unsupported operator for FLOAT64");
			}
			break;
		}
		case DATA_TYPE::BOOL: {
			bool   lhs = col_val.value.BOOL;
			bool   rhs = false;
			string lower;
			lower.reserve(pred.literal_value.size());
			for (unsigned char c : pred.literal_value)
				lower.push_back(static_cast<char>(std::tolower(c)));
			if (lower == "true" || lower == "1")
				rhs = true;
			else if (lower == "false" || lower == "0")
				rhs = false;
			else
				throw runtime_error("Invalid boolean literal in WHERE");
			switch (pred.op) {
			case OP_EQ:
				matched = (lhs == rhs);
				break;
			case OP_NE:
				matched = (lhs != rhs);
				break;
			default:
				throw runtime_error("Unsupported operator for BOOL");
			}
			break;
		}
		case DATA_TYPE::VARCHAR: {
			if (!pred.is_string_literal)
				throw runtime_error("Type mismatch: VARCHAR column compared with non-string");
			string lhs(col_val.value.VARCHAR.str, col_val.value.VARCHAR.size);
			int    cmp = lhs.compare(pred.literal_value);
			switch (pred.op) {
			case OP_EQ:
				matched = (cmp == 0);
				break;
			case OP_NE:
				matched = (cmp != 0);
				break;
			case OP_LT:
				matched = (cmp < 0);
				break;
			case OP_LE:
				matched = (cmp <= 0);
				break;
			case OP_GT:
				matched = (cmp > 0);
				break;
			case OP_GE:
				matched = (cmp >= 0);
				break;
			default:
				throw runtime_error("Unsupported operator for VARCHAR");
			}
			break;
		}
		default:
			throw runtime_error("Unsupported data type in WHERE");
		}

		if (!matched) {
			return false;
		}
	}

	return true;
}

pager::Pager& Executor::GetTablePager(const string& table_name) {
	auto it = pagers_.find(table_name);
	if (it != pagers_.end())
		return *it->second;

	auto pager = make_unique<pager::Pager>(TableDataPath(table_name));
	if (!pager->is_open())
		throw runtime_error("Failed to open data file for table: " + table_name);
	pager::Pager* ptr   = pager.get();
	pagers_[table_name] = std::move(pager);
	return *ptr;
}

string Executor::TableDataPath(const string& table_name) const {
	return data_dir_ + "/" + table_name + ".db";
}
} // namespace executar
