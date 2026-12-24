#ifndef CATALOG_H
#define CATALOG_H

#include "schema.h"
#include <string>
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <cstdio>
#include <filesystem>

namespace catalog {

/**
 * Interface for the System Catalog.
 * Responsible for managing table schemas and metadata.
 */
class Catalog {
public:
    virtual ~Catalog() = default;

    /**
     * Retrieves the schema for a given table name.
     * Returns a pointer to the Schema, or throws an exception if the table doesn't exist.
     */
    virtual const Schema* GetTableSchema(const std::string& table_name) const = 0;

    /**
     * Retrieves a list of all table names in the catalog.
     */
    virtual std::vector<std::string> GetTableNames() const = 0;
    virtual void CreateTable(const std::string& table_name, const std::vector<ColumnDef>& columns) = 0;
    virtual void UpdateTableSchema(const std::string& table_name,
                                   const std::vector<ColumnDef>& columns) = 0;
};

/**
 * A simple in-memory implementation of the Catalog for testing and initial development.
 */
class InMemoryCatalog : public Catalog {
private:
    std::unordered_map<std::string, std::shared_ptr<Schema>> tables_;

public:
    const Schema* GetTableSchema(const std::string& table_name) const override {
        auto it = tables_.find(table_name);
        if (it != tables_.end()) {
            return it->second.get();
        }
        throw std::runtime_error("Table not found in catalog: " + table_name);
    }

    std::vector<std::string> GetTableNames() const override {
        std::vector<std::string> names;
        for (const auto& pair : tables_) {
            names.push_back(pair.first);
        }
        return names;
    }

    /**
     * Registers a new table and its schema in the catalog.
     */
    void CreateTable(const std::string& table_name, const std::vector<ColumnDef>& columns) override {
        if (tables_.find(table_name) != tables_.end()) {
            throw std::runtime_error("Table already exists: " + table_name);
        }
        tables_[table_name] = std::make_shared<Schema>(columns);
    }

    void UpdateTableSchema(const std::string& table_name,
                           const std::vector<ColumnDef>& columns) override {
        auto it = tables_.find(table_name);
        if (it == tables_.end()) {
            throw std::runtime_error("Table not found in catalog: " + table_name);
        }
        it->second = std::make_shared<Schema>(columns);
    }
};

/**
 * A disk-backed catalog that saves schemas to a directory as .schema files.
 */
class DiskCatalog : public Catalog {
private:
    std::string directory_;
    mutable std::unordered_map<std::string, std::shared_ptr<Schema>> cache_;

public:
    explicit DiskCatalog(std::string directory) : directory_(std::move(directory)) {}

    const Schema* GetTableSchema(const std::string& table_name) const override {
        // Check memory cache first
        auto it = cache_.find(table_name);
        if (it != cache_.end()) {
            return it->second.get();
        }

        // Try loading from disk
        std::string filepath = directory_ + "/" + table_name + ".schema";
        try {
            auto schema = Schema::LoadFromFile(filepath);
            cache_[table_name] = schema;
            return schema.get();
        } catch (...) {
            throw std::runtime_error("Table not found in catalog or on disk: " + table_name);
        }
    }

    std::vector<std::string> GetTableNames() const override {
        std::vector<std::string> tables;
        for (const auto& entry : std::filesystem::directory_iterator(directory_)) {
            if (entry.path().extension() == ".schema") {
                tables.push_back(entry.path().stem().string());
            }
        }
        return tables;
    }

    void CreateTable(const std::string& table_name, const std::vector<ColumnDef>& columns) override {
        if (cache_.find(table_name) != cache_.end()) {
            throw std::runtime_error("Table already exists: " + table_name);
        }

        auto schema = std::make_shared<Schema>(columns);
        std::string filepath = directory_ + "/" + table_name + ".schema";
        
        // Check if file exists to prevent overwriting
        std::ifstream check_file(filepath);
        if (check_file.good()) {
            throw std::runtime_error("Table schema file already exists on disk: " + table_name);
        }
        check_file.close();

        schema->SaveToFile(filepath);
        cache_[table_name] = schema;
    }

    void UpdateTableSchema(const std::string& table_name,
                           const std::vector<ColumnDef>& columns) override {
        // Verify table exists first
        (void)GetTableSchema(table_name);

        auto        schema   = std::make_shared<Schema>(columns);
        std::string filepath = directory_ + "/" + table_name + ".schema";
        std::string tmp_path = filepath + ".tmp";

        schema->SaveToFile(tmp_path);
        if (std::rename(tmp_path.c_str(), filepath.c_str()) != 0) {
            std::remove(tmp_path.c_str());
            throw std::runtime_error("Failed to replace schema file for table: " + table_name);
        }
        cache_[table_name] = schema;
    }
};

} // namespace catalog

#endif // CATALOG_H
