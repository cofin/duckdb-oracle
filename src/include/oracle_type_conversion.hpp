#pragma once

#include "duckdb.hpp"
#include "duckdb/common/types.hpp"
#include "oracle_oci_api.hpp"

namespace duckdb {

//! Column buffer descriptor passed to PopulateOracleOutputColumn for binary or text decoding.
struct OracleColumnBatch {
	idx_t row_count = 0;
	ub2 define_type = SQLT_CHR;
	const char *data = nullptr;
	ub4 element_size = 0;
	const OCIDateTime *const *datetime_ptrs = nullptr;
	OCISession *session = nullptr;
	OCIError *errhp = nullptr;
	const sb2 *indicators = nullptr;
	const ub2 *return_lens = nullptr;
	bool all_valid = false;
	const LogicalType &target_type;
	const string &column_name;
	const string &oracle_type;
};

//! Populate a DuckDB output vector column from an OCI array-fetch batch (binary or text).
void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, const OracleColumnBatch &batch);

//! Locale-independent integer parser for Oracle catalog metadata columns.
bool TryParseOracleMetadataInt(const string &raw, int32_t &out);

//! Locale-independent non-negative index parser for Oracle catalog metadata columns.
bool TryParseOracleMetadataIndex(const string &raw, idx_t &out);

//! Parse a serialized Oracle VECTOR JSON array ("[v1, v2, ...]") into DuckDB element values.
void ParseOracleVectorElements(const string &text, const LogicalType &element_type, idx_t expected_dims,
                               vector<Value> &elements);

} // namespace duckdb
