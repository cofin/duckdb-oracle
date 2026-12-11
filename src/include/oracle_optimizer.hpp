#pragma once

#include "duckdb/main/config.hpp"

namespace duckdb {

//! Register the DuckDB v2.0.1 OptimizerExtension for Oracle scan plan rewrites.
void RegisterOracleOptimizerExtension(DBConfig &config);

} // namespace duckdb
