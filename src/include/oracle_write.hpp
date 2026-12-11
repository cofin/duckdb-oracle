#pragma once

#include "duckdb.hpp"
#include "oracle_connection.hpp"
#include "oracle_utils.hpp"
#include "oracle_settings.hpp"
#include "duckdb/common/vector.hpp"
#include <mutex>
#include <vector>

namespace duckdb {

struct OracleWriteBindData {
	string connection_string;
	string wallet_path;
	OracleSettings settings;

	// Helper to reconstruct SQL
	string schema_name;
	string object_name;

	vector<string> column_names;
	vector<LogicalType> column_types;

	// Oracle metadata for smart binding
	vector<string> oracle_types; // e.g., "NUMBER", "BLOB", "SDO_GEOMETRY"
	vector<ub2> bind_types;      // OCI bind type (e.g., SQLT_INT)
	vector<ub1> charset_forms;   // OCI charset form (SQLCS_IMPLICIT or SQLCS_NCHAR)
};

struct OracleWriteColumnBuffer {
	std::vector<char> char_buffer;
	std::vector<OCIDate> date_values;
	std::vector<sb2> indicators;
	std::vector<ub2> lengths;
	OCIBind *bind_handle = nullptr;
	size_t element_size = 0;
};

class OracleWriteGlobalState {
public:
	OracleWriteGlobalState(std::shared_ptr<OracleConnectionHandle> conn, const string &query, idx_t max_batch_size,
	                       idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS);
	~OracleWriteGlobalState();

	void MarkUncommittedWork() {
		has_uncommitted_work = true;
	}
	void MarkCommitted() {
		has_uncommitted_work = false;
		committed = true;
	}
	bool ShouldCommit() const {
		return has_uncommitted_work && !committed && !aborted;
	}
	void RollbackUncommitted() noexcept;
	void Sink(DataChunk &chunk, const vector<string> &column_names, const vector<string> &oracle_types,
	          const vector<ub2> &bind_types, const vector<ub1> &charset_forms);

	// Keep connection declared before stmthp so OCIStmtRelease runs while ctx->errhp and ctx->svchp are alive.
	std::shared_ptr<OracleConnectionHandle> connection;
	OCIStmtPtr stmthp;

private:
	void BindColumn(Vector &col, const UnifiedVectorFormat &format, idx_t col_idx, idx_t offset, idx_t count,
	                const string &column_name, ub2 bind_type, const vector<string> &col_strings,
	                bool use_direct_string_slice);
	void ExecuteBatch(idx_t count);

	std::mutex sink_lock;
	bool has_uncommitted_work = false;
	bool committed = false;
	bool aborted = false;

	std::vector<OracleWriteColumnBuffer> column_buffers;
	vector<UnifiedVectorFormat> unified_formats;
	vector<vector<string>> converted_strings;

	idx_t max_batch_size = STANDARD_VECTOR_SIZE;
};

void RejectOracleWriteInExplicitTransaction(ClientContext &context);
//! Populate writer-owned bind metadata and resolve Oracle target names/types.
void PrepareOracleWriteBindData(OracleWriteBindData &data);

unique_ptr<OracleWriteGlobalState> OracleWriteInitGlobal(ClientContext &context, OracleWriteBindData &bind_data);

void OracleWriteSink(ExecutionContext &context, OracleWriteBindData &bind_data, OracleWriteGlobalState &gstate,
                     DataChunk &input);

void OracleWriteFinalize(OracleWriteGlobalState &gstate);

} // namespace duckdb
