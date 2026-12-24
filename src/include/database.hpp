#ifndef THIRTEEN_SQL_DATABASE_HPP
#define THIRTEEN_SQL_DATABASE_HPP

#include "catalog/catalog.h"
#include "executor/executor.hpp"
#include "executor/portal.hpp"
#include "parser/parser.h"
#include "planner/query_planner.h"

#include <functional>
#include <istream>
#include <memory>
#include <string>
#include <vector>

namespace db {

namespace catalog = ::catalog;
namespace planner = ::planner;
namespace executor = ::executar;
namespace storage {
namespace pager = ::pager;
} // namespace storage

class Database {
  public:
	explicit Database(const std::string& data_dir = "./data");

	std::vector<executor::QueryResult> Execute(const std::string& sql);
	executor::QueryResult              ExecuteAst(const AstNode& ast);
	std::vector<SqlCommand>            ParseAndExecute(
	               std::istream& in, const std::function<void(const SqlCommand&)>& on_command = {});

	std::vector<std::string> GetTableNames() const;
	const catalog::Schema*   GetTableSchema(const std::string& table_name) const;
	const std::string&       GetDataDir() const;

  private:
	std::string             data_dir_;
	catalog::DiskCatalog    catalog_;
	planner::QueryPlanner   planner_;
	executor::Executor      executor_;
};

} // namespace db

#endif // THIRTEEN_SQL_DATABASE_HPP
