#pragma once

#include "duckdb/common/types.hpp"
#include "duckdb/common/exception.hpp"
#include "oracle_connection_manager.hpp" // Include the manager
#include <memory>
#include <string>
#include <vector>

namespace duckdb {

struct OracleResult {
	std::vector<std::string> columns;
	std::vector<std::vector<std::string>> rows;
};

class OracleConnection {
public:
	OracleConnection();
	~OracleConnection();

	void Connect(const std::string &connection_string, const std::string &wallet_path, const OracleSettings &settings);

	//! Execute a query and return all rows as strings (used for metadata discovery).
	OracleResult Query(const std::string &query, ub4 release_mode = OCI_DEFAULT);
	//! Execute a metadata query with positional string bind values and return all rows as strings.
	OracleResult QueryWithStringBinds(const std::string &query, const std::vector<std::string> &bind_values,
	                                  ub4 release_mode = OCI_DEFAULT);

private:
	std::shared_ptr<OracleConnectionHandle> conn_handle;
	idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS;
};

} // namespace duckdb
