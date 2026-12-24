#ifndef SCHEMA_H
#define SCHEMA_H

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <memory>

namespace catalog {

/**
 * Supported physical data types in the storage engine.
 */
enum class DataType { INT32, FLOAT64, VARCHAR, BOOLEAN };

inline std::string DataTypeToString(DataType type) {
	switch (type) {
		case DataType::INT32: return "INT32";
		case DataType::FLOAT64: return "FLOAT64";
		case DataType::VARCHAR: return "VARCHAR";
		case DataType::BOOLEAN: return "BOOLEAN";
		default: return "UNKNOWN";
	}
}

inline DataType StringToDataType(const std::string& str) {
	if (str == "INT32") return DataType::INT32;
	if (str == "FLOAT64") return DataType::FLOAT64;
	if (str == "VARCHAR") return DataType::VARCHAR;
	if (str == "BOOLEAN") return DataType::BOOLEAN;
	throw std::runtime_error("Unknown type string: " + str);
}

/**
 * Definition of a single column within a schema.
 */
struct ColumnDef {
	std::string name;
	DataType    type;
	uint32_t    size;   // Fixed size for INT32/BOOLEAN, max size for VARCHAR
	uint32_t    offset; // Pre-calculated byte offset from the start of the row data

	ColumnDef(std::string name, DataType type, uint32_t size, uint32_t offset = 0)
	    : name(std::move(name)), type(type), size(size), offset(offset) {}

	std::string ToString() const {
		return name + " " + DataTypeToString(type) + " " + std::to_string(size);
	}

	static ColumnDef FromString(const std::string& str) {
		std::istringstream iss(str);
		std::string name, type_str;
		uint32_t size;
		if (!(iss >> name >> type_str >> size)) {
			throw std::runtime_error("Invalid column definition string: " + str);
		}
		return ColumnDef(name, StringToDataType(type_str), size);
	}
};

/**
 * Represents the physical layout of a row for a specific table.
 * It manages the columns and pre-calculates their offsets for O(1) access by the planner and
 * executor.
 */
class Schema {
  private:
	std::vector<ColumnDef> columns_;
	uint32_t               tuple_size_;

  public:
	/**
	 * Constructs a schema from a list of column definitions.
	 * Automatically calculates and sets the byte offset for each column.
	 */
	Schema(const std::vector<ColumnDef>& columns) : tuple_size_(0) {
		for (const auto& col : columns) {
			ColumnDef defined_col = col;
			defined_col.offset    = tuple_size_;
			tuple_size_ += defined_col.size;
			columns_.push_back(defined_col);
		}
	}

	const std::vector<ColumnDef>& GetColumns() const {
		return columns_;
	}

	uint32_t GetColumnCount() const {
		return columns_.size();
	}

	/**
	 * Total size of the row in bytes.
	 */
	uint32_t GetTupleSize() const {
		return tuple_size_;
	}

	/**
	 * Finds a column by name.
	 * Throws an exception if the column is not found.
	 */
	const ColumnDef& GetColumn(const std::string& col_name) const {
		for (const auto& col : columns_) {
			if (col.name == col_name) {
				return col;
			}
		}
		throw std::runtime_error("Column not found: " + col_name);
	}

	/**
	 * Saves the schema to a human-readable file.
	 */
	void SaveToFile(const std::string& filepath) const {
		std::ofstream out(filepath);
		if (!out) throw std::runtime_error("Could not open file for writing: " + filepath);
		for (const auto& col : columns_) {
			out << col.ToString() << "\n";
		}
	}

	/**
	 * Loads a schema from a human-readable file.
	 */
	static std::shared_ptr<Schema> LoadFromFile(const std::string& filepath) {
		std::ifstream in(filepath);
		if (!in) throw std::runtime_error("Could not open file for reading: " + filepath);
		std::vector<ColumnDef> columns;
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty()) {
				columns.push_back(ColumnDef::FromString(line));
			}
		}
		return std::make_shared<Schema>(columns);
	}
};

} // namespace catalog

#endif // SCHEMA_H
