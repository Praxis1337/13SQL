#include "database.hpp"

#include "parser/parser.h"

#include <sstream>
#include <sys/stat.h>

namespace db {

namespace {

void ensure_data_dir(const std::string& dir) {
	struct stat st;
	if (stat(dir.c_str(), &st) == -1) {
		mkdir(dir.c_str(), 0700);
	}
}

} // namespace

Database::Database(const std::string& data_dir)
    : data_dir_(data_dir), catalog_(data_dir_), planner_(&catalog_), executor_(&catalog_, data_dir_) {
	ensure_data_dir(data_dir_);
}

executor::QueryResult Database::ExecuteAst(const AstNode& ast) {
	auto           plan = planner_.Plan(ast);
	portal::Portal portal;
	portal.Start(std::move(plan));
	executor::QueryResult result;
	portal.Run(executor_, result);
	return result;
}

std::vector<executor::QueryResult> Database::Execute(const std::string& sql) {
	std::istringstream                 iss(sql);
	std::vector<SqlCommand>            commands = parse_commands(iss);
	std::vector<executor::QueryResult> results;
	results.reserve(commands.size());
	for (const auto& cmd : commands) {
		if (cmd.ast) {
			results.push_back(ExecuteAst(*cmd.ast));
		}
	}
	return results;
}

std::vector<SqlCommand> Database::ParseAndExecute(
    std::istream& in, const std::function<void(const SqlCommand&)>& on_command) {
	std::vector<SqlCommand> commands = parse_commands(in);
	for (const auto& cmd : commands) {
		if (on_command) {
			on_command(cmd);
		}
	}
	return commands;
}

std::vector<std::string> Database::GetTableNames() const {
	return catalog_.GetTableNames();
}

const catalog::Schema* Database::GetTableSchema(const std::string& table_name) const {
	return catalog_.GetTableSchema(table_name);
}

const std::string& Database::GetDataDir() const {
	return data_dir_;
}

} // namespace db
