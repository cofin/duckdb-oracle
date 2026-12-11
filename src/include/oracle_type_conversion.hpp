#pragma once

#include "duckdb.hpp"
#include "duckdb/common/types.hpp"
#include "oracle_oci_api.hpp"

namespace duckdb {

//! Populate a DuckDB output vector column from an OCI array-fetch buffer.
void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf,
                                ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens,
                                const LogicalType &target_type, const string &column_name, const string &oracle_type);

//! Locale-independent integer parser for Oracle catalog metadata columns.
bool TryParseOracleMetadataInt(const string &raw, int32_t &out);

//! Locale-independent non-negative index parser for Oracle catalog metadata columns.
bool TryParseOracleMetadataIndex(const string &raw, idx_t &out);

//! Parse a serialized Oracle VECTOR JSON array ("[v1, v2, ...]") into DuckDB element values.
void ParseOracleVectorElements(const string &text, const LogicalType &element_type, idx_t expected_dims,
                               vector<Value> &elements);

} // namespace duckdb
