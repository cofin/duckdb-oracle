#pragma once

#include "duckdb.hpp"
#include "oracle_connection.hpp"
#include "oracle_settings.hpp"
#include "oracle_type_registry.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/vector.hpp"
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace duckdb {

enum class OracleWriteColumnKind : uint8_t {
	INT64_BINARY,
	DOUBLE_BINARY,
	DATE_BINARY,
	DATETIME_BINARY,
	DIRECT_STRING_BYTES,
	FLOAT_DECIMAL_TEXT,
	DECIMAL_TEXT,
	VECTOR_TEXT,
	GENERIC_TEXT
};

struct OracleWriteColumnPlan {
	OracleWriteColumnKind kind = OracleWriteColumnKind::GENERIC_TEXT;
	ub2 bind_type = SQLT_CHR;
	ub4 datetime_dtype = 0;
	ub1 charset_form = SQLCS_IMPLICIT;
	bool is_vector = false;
	bool vector_is_float64 = false;
	idx_t vector_expected_dim = 0;
	bool vector_unsupported_format = false;
};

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

	vector<OracleColumnMetadata> cached_column_metadata;
	vector<OracleWriteColumnPlan> column_plans;
};

struct OracleFormattedColumn {
	OracleWriteColumnKind kind = OracleWriteColumnKind::GENERIC_TEXT;
	vector<sb2> indicators;
	vector<int64_t> int_values;
	vector<double> double_values;
	vector<OCIDate> date_values;
	vector<timestamp_t> timestamp_values;
	vector<char> bytes;
	vector<uint32_t> byte_offsets;
	vector<ub2> lengths;
	size_t max_len = 0;
};

struct OracleWriteLocalState {
	vector<UnifiedVectorFormat> unified_formats;
	vector<OracleFormattedColumn> columns;
	idx_t row_count = 0;
};

struct OracleWriteColumnBuffer {
	std::vector<char> char_buffer;
	std::vector<OCIDate> date_values;
	OCIDateTimeArray datetime_values;
	std::vector<sb2> indicators;
	std::vector<ub2> lengths;
	OCIBind *bind_handle = nullptr;
	size_t element_size = 0;
	bool needs_rebind = true;
};

struct OracleWriteBufferSet {
	std::vector<OracleWriteColumnBuffer> columns;
	idx_t staged_rows = 0;
};

class OracleWriteGlobalState {
public:
	OracleWriteGlobalState(std::shared_ptr<OracleConnectionHandle> conn, const string &query, idx_t max_batch_size,
	                       idx_t call_timeout_ms = DEFAULT_ORACLE_CALL_TIMEOUT_MS);
	~OracleWriteGlobalState();

	void SinkFormatted(const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate);
	void FinalizeAndCommit();
	void RollbackUncommitted() noexcept;
	bool ShouldCommit() const {
		return has_uncommitted_work && !committed && !aborted;
	}
	void MarkUncommittedWork() {
		has_uncommitted_work = true;
	}
	void MarkCommitted() {
		has_uncommitted_work = false;
		committed = true;
	}

private:
	void EnsureBufferSetInitialized(idx_t buf_idx, const OracleWriteBindData &bind_data);
	void EnsureColumnCapacity(OracleWriteColumnBuffer &col_buf, const OracleWriteColumnPlan &plan, size_t required_size,
	                          idx_t staged_rows);
	void BindBufferSetIfNeeded(idx_t buf_idx);
	void StageRows(idx_t buf_idx, const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate,
	               idx_t src_offset, idx_t row_count);
	void FlushBufferSet(idx_t buf_idx, bool allow_async, ub4 execute_mode);
	void ExecuteBoundStatement(OCIError *errhp, idx_t count, ub4 execute_mode);
	void WaitForAsyncWorkerLocked(bool rethrow_error);
	void StopAsyncWorkerNoThrow() noexcept;
	void AsyncWorkerLoop();

	// Keep connection declared first so ctx->envhp, ctx->errhp, and ctx->svchp outlive worker_errhp,
	// buffer_sets (OCIDateTimeArray descriptors), and stmthp during bottom-to-top destruction.
	std::shared_ptr<OracleConnectionHandle> connection;
	OCIHandlePtr<OCIError> worker_errhp;
	std::array<OracleWriteBufferSet, 2> buffer_sets;
	OCIStmtPtr stmthp;

	vector<OracleWriteColumnPlan> active_plans;

	std::mutex sink_lock;
	bool has_uncommitted_work = false;
	bool committed = false;
	bool aborted = false;
	bool has_datetime_columns = false;
	idx_t max_batch_size = STANDARD_VECTOR_SIZE;
	idx_t active_buffer_idx = 0;
	idx_t last_bound_buffer_idx = DConstants::INVALID_INDEX;
	idx_t submitted_batches = 0;

	std::mutex worker_lock;
	std::condition_variable worker_cv;
	std::thread worker_thread;
	bool worker_started = false;
	bool worker_busy = false;
	bool worker_stop = false;
	idx_t worker_pending_rows = 0;
	ub4 worker_pending_mode = OCI_DEFAULT;
	std::exception_ptr worker_exception;
};

void RejectOracleWriteInExplicitTransaction(ClientContext &context);
//! Populate writer-owned bind metadata and resolve Oracle target names/types.
void PrepareOracleWriteBindData(OracleWriteBindData &data);

unique_ptr<OracleWriteGlobalState> OracleWriteInitGlobal(ClientContext &context, OracleWriteBindData &bind_data);

void OracleWritePrepareChunk(ClientContext &context, const OracleWriteBindData &bind_data,
                             OracleWriteLocalState &lstate, DataChunk &input);

void OracleWriteSinkFormatted(ExecutionContext &context, OracleWriteBindData &bind_data, OracleWriteGlobalState &gstate,
                              OracleWriteLocalState &lstate);

void OracleWriteFinalize(OracleWriteGlobalState &gstate);

} // namespace duckdb
