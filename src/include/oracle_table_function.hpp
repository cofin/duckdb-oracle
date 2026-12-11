#pragma once

#include "duckdb.hpp"
#include "duckdb/common/insertion_order_preserving_map.hpp"
#include "duckdb/execution/expression_executor.hpp"
#include "duckdb/planner/logical_operator.hpp"
#include "duckdb/planner/operator/logical_get.hpp"
#include "duckdb/storage/statistics/node_statistics.hpp"
#include "oracle_oci_api.hpp"
#include "oracle_settings.hpp"
#include "oracle_connection_manager.hpp"
#include "oracle_utils.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace duckdb {

class OracleCatalogState;
class TableCatalogEntry;

struct OracleBindData : public FunctionData {
	string connection_string;
	string wallet_path;
	string base_query;
	string query;
	string direct_from_sql;
	string direct_select_list_sql;
	vector<ub2> oci_types;
	vector<ub4> oci_sizes;
	vector<ub1> charset_forms;
	vector<string> oracle_type_names;
	vector<bool> pushdown_eligible;
	vector<string> pushdown_clauses;
	vector<string> column_names;
	vector<LogicalType> original_types;
	vector<string> original_names;
	vector<string> converted_select_exprs;
	OracleSettings settings;
	optional_ptr<TableCatalogEntry> table_entry;
	optional_idx estimated_rows;
	optional_idx pushed_limit;
	optional_idx pushed_offset;
	vector<string> pushed_order_by;
	vector<string> pushed_select_exprs;
	vector<string> pushed_group_by;
	bool pushed_distinct = false;
	bool has_pushed_aggregate = false;
	bool is_base_table = false;
	bool owner_is_session_user = false;
	string schema_name;
	string table_name;
	shared_ptr<OracleCatalogState> catalog_state;

	OracleBindData();

	unique_ptr<FunctionData> Copy() const override;
	bool Equals(const FunctionData &other) const override;
};

struct OracleParallelSplit {
	string from_sql;
	string extra_where;
};

struct OracleScanDefinePlan {
	ub2 define_type = SQLT_CHR;
	ub4 element_size = 0;
	ub4 datetime_dtype = 0;
	ub1 charset_form = SQLCS_IMPLICIT;
};

struct OracleScanBufferSlot {
	vector<vector<char>> buffers;
	vector<OCIDateTimeArray> datetime_arrays;
	vector<vector<sb2>> indicators;
	vector<vector<ub2>> return_lens;
	sword fetch_status = OCI_SUCCESS;
	ub4 rows_fetched = 0;
	bool truncation_ora1406 = false;
	bool has_error = false;
	string error_message;
	bool allocated = false;
};

struct OracleScanStreamState {
	OracleScanStreamState() = default;
	~OracleScanStreamState();

	void AllocateBufferSlot(idx_t slot_idx);
	void BindSlotDefines(idx_t slot_idx);
	void StartPrefetchForSlot(idx_t slot_idx);
	void WaitForPrefetch();
	void StopPrefetchThread() noexcept;

	// RAII destruction order (members destroy bottom-to-top):
	// prefetch_thread joins in ~OracleScanStreamState() first, then stmt releases,
	// then slots destroy OCIDateTimeArrays, then worker_err frees, then conn_handle releases last.
	std::shared_ptr<OracleConnectionHandle> conn_handle;
	OCIHandlePtr<OCIError> worker_err;
	std::array<OracleScanBufferSlot, 2> slots;
	OCIStmtPtr stmt;
	OCIError *err = nullptr;
	vector<OCIDefine *> defines;
	vector<OracleScanDefinePlan> define_plans;
	string executed_query;
	idx_t fetch_size = STANDARD_VECTOR_SIZE;
	idx_t full_batches = 0;
	bool executed = false;
	bool finished = false;
	bool prefetch_pending = false;

	std::mutex prefetch_mutex;
	std::condition_variable prefetch_cv;
	std::thread prefetch_thread;
	bool prefetch_worker_started = false;
	bool prefetch_in_flight = false;
	bool prefetch_stop = false;
	idx_t prefetch_target_slot = 1;
};

struct OracleScanState : public GlobalTableFunctionState {
	OracleScanState() = default;
	~OracleScanState() override = default;

	bool IsParallel() const noexcept {
		return max_threads > 1 && !parallel_splits.empty();
	}

	idx_t MaxThreads() const override {
		return max_threads;
	}

	// Shared read-only scan layout across single and parallel streams
	vector<OracleScanDefinePlan> define_plans;
	vector<idx_t> column_mapping;
	vector<idx_t> active_bind_cols;
	vector<idx_t> output_to_active_idx;
	vector<string> active_col_names;
	vector<string> active_oracle_types;
	vector<string> dynamic_where_clauses;
	idx_t fetch_size = STANDARD_VECTOR_SIZE;
	idx_t prefetch_rows = DEFAULT_ORACLE_PREFETCH_ROWS;

	// Fallback static filter expression (template for parallel workers; owned by
	// single-stream executor when max_threads == 1). Declare fallback_filter_expr
	// before fallback_filter_executor so the expression outlives its executor.
	unique_ptr<Expression> fallback_filter_expr;
	unique_ptr<ExpressionExecutor> fallback_filter_executor;
	SelectionVector fallback_filter_sel;

	// Single-stream execution state (non-null ONLY when max_threads == 1)
	unique_ptr<OracleScanStreamState> single_stream;

	// Parallel coordination state
	vector<OracleParallelSplit> parallel_splits;
	std::atomic<idx_t> next_split_idx {0};
	idx_t max_threads = 1;
};

struct OracleScanLocalState : public LocalTableFunctionState {
	OracleScanLocalState() = default;
	~OracleScanLocalState() override = default;

	// RAII destruction order: fallback_filter_executor destroys before
	// fallback_filter_expr; stream destroys last (joining its prefetch thread
	// before releasing stmt, slots, worker_err, and pooled conn_handle).
	unique_ptr<OracleScanStreamState> stream;
	unique_ptr<Expression> fallback_filter_expr;
	unique_ptr<ExpressionExecutor> fallback_filter_executor;
	SelectionVector fallback_filter_sel;
};

string BuildOracleScanQuery(const OracleBindData &bind, const vector<idx_t> &active_bind_cols,
                            const vector<string> &extra_where_clauses = {}, const string &from_override = "");

BindInfo OracleGetBindInfo(TableFunctionGetBindInfoInput &input);

optional_ptr<TableCatalogEntry> OracleGetTableEntry(optional_ptr<const FunctionData> bind_data);

unique_ptr<NodeStatistics> OracleCardinality(ClientContext &context, const FunctionData *bind_data);

InsertionOrderPreservingMap<string> OracleToString(TableFunctionToStringInput &input);

void OracleQueryFunction(ClientContext &context, TableFunctionInput &data, DataChunk &output);

unique_ptr<GlobalTableFunctionState> OracleInitGlobal(ClientContext &context, TableFunctionInitInput &input);

unique_ptr<LocalTableFunctionState> OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &input,
                                                    GlobalTableFunctionState *global_state);

unique_ptr<FunctionData> OracleScanBind(ClientContext &context, TableFunctionBindInput &input,
                                        vector<LogicalType> &return_types, vector<Identifier> &names);

unique_ptr<FunctionData> OracleQueryBind(ClientContext &context, TableFunctionBindInput &input,
                                         vector<LogicalType> &return_types, vector<Identifier> &names);

} // namespace duckdb
