#include "oracle_table_function.hpp"
#include "oracle_catalog_state.hpp"
#include "oracle_connection.hpp"
#include "oracle_connection_manager.hpp"
#include "oracle_connection_resolver.hpp"
#include "oracle_debug_stats.hpp"
#include "oracle_pushdown.hpp"
#include "oracle_type_conversion.hpp"
#include "oracle_type_registry.hpp"
#include "oracle_utils.hpp"
#include "duckdb/catalog/catalog_entry/table_catalog_entry.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include "duckdb/execution/execution_context.hpp"
#include "duckdb/execution/expression_executor.hpp"
#include "duckdb/execution/operator/scan/physical_table_scan.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/planner/expression/bound_conjunction_expression.hpp"
#include "duckdb/planner/expression/bound_reference_expression.hpp"
#include "duckdb/planner/expression_iterator.hpp"
#include "duckdb/planner/filter/expression_filter.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <mutex>
#include <thread>

namespace duckdb {

namespace {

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
	vector<idx_t> active_bind_cols;
	vector<idx_t> output_to_active_idx;
	vector<string> active_col_names;
	vector<string> active_oracle_types;
	vector<string> dynamic_where_clauses;
	idx_t fetch_size = STANDARD_VECTOR_SIZE;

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

string TryGetParamStringAttr(OCIParam *param, OCIError *errhp, ub4 attr) {
	OraText *text = nullptr;
	ub4 text_len = 0;
	auto status = OCIAttrGet(param, OCI_DTYPE_PARAM, reinterpret_cast<dvoid *>(&text), &text_len, attr, errhp);
	if (status != OCI_SUCCESS || !text || text_len == 0) {
		return string();
	}
	return string(reinterpret_cast<char *>(text), text_len);
}

vector<string> SplitTopLevelSelectExpressions(const string &select_list_sql) {
	vector<string> result;
	if (select_list_sql.empty()) {
		return result;
	}
	int paren_depth = 0;
	bool in_single_quote = false;
	bool in_double_quote = false;
	idx_t token_start = 0;
	for (idx_t i = 0; i < select_list_sql.size(); i++) {
		char c = select_list_sql[i];
		if (c == '\'' && !in_double_quote) {
			in_single_quote = !in_single_quote;
		} else if (c == '"' && !in_single_quote) {
			in_double_quote = !in_double_quote;
		} else if (!in_single_quote && !in_double_quote) {
			if (c == '(') {
				paren_depth++;
			} else if (c == ')' && paren_depth > 0) {
				paren_depth--;
			} else if (c == ',' && paren_depth == 0) {
				auto item = select_list_sql.substr(token_start, i - token_start);
				StringUtil::Trim(item);
				result.push_back(std::move(item));
				token_start = i + 1;
			}
		}
	}
	auto last_item = select_list_sql.substr(token_start);
	StringUtil::Trim(last_item);
	if (!last_item.empty()) {
		result.push_back(std::move(last_item));
	}
	return result;
}

vector<idx_t> BuildOutputColumnMapping(const vector<idx_t> &column_ids, const vector<idx_t> &projection_ids,
                                       idx_t projected_column_count) {
	vector<idx_t> mapping;
	if (!projection_ids.empty()) {
		mapping.reserve(projection_ids.size());
		for (auto projection_id : projection_ids) {
			if (projection_id < column_ids.size()) {
				mapping.push_back(column_ids[projection_id]);
			} else {
				mapping.push_back(projection_id);
			}
		}
		return mapping;
	}
	if (!column_ids.empty()) {
		mapping.reserve(column_ids.size());
		for (auto column_id : column_ids) {
			mapping.push_back(column_id);
		}
		return mapping;
	}
	mapping.reserve(projected_column_count);
	for (idx_t i = 0; i < projected_column_count; i++) {
		mapping.push_back(i);
	}
	return mapping;
}

vector<string> ResolveColumnSelectExprs(const OracleBindData &bind) {
	vector<string> col_select_exprs = bind.converted_select_exprs;
	if (col_select_exprs.size() != bind.original_names.size()) {
		auto split_exprs = SplitTopLevelSelectExpressions(bind.direct_select_list_sql);
		if (split_exprs.size() == bind.original_names.size()) {
			col_select_exprs = std::move(split_exprs);
		} else {
			col_select_exprs.clear();
			col_select_exprs.reserve(bind.original_names.size());
			for (const auto &name : bind.original_names) {
				col_select_exprs.push_back(KeywordHelper::WriteQuotedAndEscaped(name, '"'));
			}
		}
	}
	return col_select_exprs;
}

void ApplyScanStatementAttributes(OCIStmt *stmt, OCIError *errhp, const OracleSettings &settings,
                                  optional_idx pushed_limit = optional_idx()) {
	ub4 call_timeout_ms = static_cast<ub4>(OracleEffectiveCallTimeoutMs(settings));
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(stmt, OCI_HTYPE_STMT, &call_timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, errhp), errhp,
	    "Failed to set OCI statement call timeout");

	idx_t effective_prefetch = OracleEffectivePrefetchRows(settings);
	if (pushed_limit.IsValid()) {
		const idx_t limit_rows = pushed_limit.GetIndex();
		const idx_t limit_plus_one = (limit_rows < NumericLimits<idx_t>::Maximum()) ? (limit_rows + 1) : limit_rows;
		effective_prefetch = MaxValue<idx_t>(1, MinValue<idx_t>(effective_prefetch, limit_plus_one));
	}
	ub4 prefetch_rows = static_cast<ub4>(MinValue<idx_t>(effective_prefetch, NumericLimits<ub4>::Maximum()));
	CheckOCIError(OCIAttrSet(stmt, OCI_HTYPE_STMT, &prefetch_rows, 0, OCI_ATTR_PREFETCH_ROWS, errhp), errhp,
	              "Failed to set OCI prefetch rows");

	ub4 prefetch_mem = static_cast<ub4>(OracleEffectivePrefetchMemory(settings));
	CheckOCIError(OCIAttrSet(stmt, OCI_HTYPE_STMT, &prefetch_mem, 0, OCI_ATTR_PREFETCH_MEMORY, errhp), errhp,
	              "Failed to set OCI prefetch memory");
}

void InitializeFallbackFilterExpression(const TableFunctionInitInput &input, OracleScanState &state) {
	if (!input.op || input.op->type != PhysicalOperatorType::TABLE_SCAN) {
		return;
	}
	const auto &scan = input.op->Cast<PhysicalTableScan>();
	if (!scan.table_filters || (!scan.table_filters->HasFilters() && !scan.table_filters->HasMultiColumnFilters())) {
		return;
	}

	vector<unique_ptr<Expression>> static_filter_exprs;
	for (const auto &entry : *scan.table_filters) {
		const auto proj_idx = entry.GetIndex();
		if (!proj_idx.IsValid()) {
			continue;
		}
		const idx_t output_col_idx = proj_idx.GetIndex();
		if (output_col_idx >= scan.types.size()) {
			continue;
		}
		const BoundReferenceExpression col_ref(scan.types[output_col_idx], output_col_idx);
		auto expr = entry.Filter().ToExpression(col_ref);
		if (expr) {
			StripOptionalAndCollectStaticExpressions(*expr, static_filter_exprs);
		}
	}

	for (const auto &mc_filter : scan.table_filters->GetMultiColumnFilters()) {
		if (!mc_filter || mc_filter->filter_type != TableFilterType::EXPRESSION_FILTER) {
			continue;
		}
		const auto &ef = mc_filter->Cast<ExpressionFilter>();
		if (!ef.expr) {
			continue;
		}
		auto expr_copy = ef.expr->Copy();
		bool valid_remap = true;
		ExpressionIterator::EnumerateExpression(expr_copy, [&](Expression &node) {
			if (node.GetExpressionClass() == ExpressionClass::BOUND_REF) {
				auto &ref = node.Cast<BoundReferenceExpression>();
				const idx_t ref_idx = ref.Index();
				if (ref_idx >= ef.column_indexes.size() || !ef.column_indexes[ref_idx].IsValid()) {
					valid_remap = false;
					return;
				}
				const idx_t mapped_idx = ef.column_indexes[ref_idx].GetIndex();
				if (mapped_idx >= scan.types.size()) {
					valid_remap = false;
					return;
				}
				ref.IndexMutable() = mapped_idx;
			}
		});
		if (valid_remap) {
			StripOptionalAndCollectStaticExpressions(*expr_copy, static_filter_exprs);
		}
	}

	if (static_filter_exprs.empty()) {
		return;
	}
	if (static_filter_exprs.size() == 1) {
		state.fallback_filter_expr = std::move(static_filter_exprs[0]);
	} else {
		auto conj = make_uniq<BoundConjunctionExpression>(ExpressionType::CONJUNCTION_AND);
		for (auto &expr : static_filter_exprs) {
			conj->GetChildrenMutable().push_back(std::move(expr));
		}
		state.fallback_filter_expr = std::move(conj);
	}
}

void ApplyNCharDefineAttributes(OCIDefine *define, OCIError *errhp) {
	ub1 csform = SQLCS_NCHAR;
	CheckOCIError(OCIAttrSet(define, OCI_HTYPE_DEFINE, &csform, 0, OCI_ATTR_CHARSET_FORM, errhp), errhp,
	              "Failed to set OCI define charset form");

	ub2 csid = OCI_CHARSET_AL32UTF8;
	CheckOCIError(OCIAttrSet(define, OCI_HTYPE_DEFINE, &csid, 0, OCI_ATTR_CHARSET_ID, errhp), errhp,
	              "Failed to set OCI define charset ID");
}

OracleScanDefinePlan ChooseScanDefinePlan(const LogicalType &target_type, ub2 oracle_oci_type,
                                          const string &oracle_type_name, ub4 fallback_size, ub1 charset_form) {
	switch (target_type.id()) {
	case LogicalTypeId::BIGINT:
		return {SQLT_INT, static_cast<ub4>(sizeof(int64_t)), 0, SQLCS_IMPLICIT};
	case LogicalTypeId::FLOAT:
		return {SQLT_BFLOAT, static_cast<ub4>(sizeof(float)), 0, SQLCS_IMPLICIT};
	case LogicalTypeId::DOUBLE:
		return {SQLT_BDOUBLE, static_cast<ub4>(sizeof(double)), 0, SQLCS_IMPLICIT};
	case LogicalTypeId::DECIMAL:
		return {SQLT_NUM, 21, 0, SQLCS_IMPLICIT};
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ:
		if (oracle_oci_type == SQLT_DAT || (oracle_oci_type == 0 && oracle_type_name == "DATE")) {
			return {SQLT_DAT, 7, 0, SQLCS_IMPLICIT};
		}
		if (oracle_oci_type == SQLT_TIMESTAMP) {
			return {SQLT_TIMESTAMP, static_cast<ub4>(sizeof(OCIDateTime *)), OCI_DTYPE_TIMESTAMP, SQLCS_IMPLICIT};
		}
		if (oracle_oci_type == SQLT_TIMESTAMP_TZ) {
			return {SQLT_TIMESTAMP_TZ, static_cast<ub4>(sizeof(OCIDateTime *)), OCI_DTYPE_TIMESTAMP_TZ, SQLCS_IMPLICIT};
		}
		if (oracle_oci_type == SQLT_TIMESTAMP_LTZ) {
			return {SQLT_TIMESTAMP_LTZ, static_cast<ub4>(sizeof(OCIDateTime *)), OCI_DTYPE_TIMESTAMP_LTZ,
			        SQLCS_IMPLICIT};
		}
		return {SQLT_CHR, fallback_size, 0, SQLCS_IMPLICIT};
	case LogicalTypeId::BLOB:
		return {SQLT_BIN, fallback_size, 0, SQLCS_IMPLICIT};
	default:
		return {SQLT_CHR, fallback_size, 0, charset_form};
	}
}

unique_ptr<FunctionData> OracleBindInternal(ClientContext &context, const string &connection_string,
                                            const string &query, vector<LogicalType> &return_types,
                                            vector<string> &names, const char *surface) {
	auto result = make_uniq<OracleBindData>();
	auto resolved = ResolveOracleConnection(context, connection_string, nullptr, true, surface);
	result->connection_string = resolved.connection_string;
	result->wallet_path = resolved.wallet_path;

	names.clear();
	return_types.clear();
	result->base_query = query;
	result->query = query;
	result->settings = resolved.settings;
	if (OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] resolved connection reference for %s\n", surface);
	}
	OracleVersionInfo conversion_version;
	if (resolved.catalog_state) {
		conversion_version = resolved.catalog_state->GetVersionInfo();
	} else {
		conversion_version.supports_json_type = true;
		conversion_version.supports_vector = true;
		conversion_version.supports_vector_serialize = true;
	}

	auto conn_handle =
	    OracleConnectionManager::Instance().Acquire(result->connection_string, result->wallet_path, result->settings);
	auto ctx = conn_handle->Get();

	OracleDebugRecordSettings(result->settings);
	if (result->settings.debug_show_queries || OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] prepare (bind): %s\n", result->query.c_str());
	}
	auto stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, result->query, "Failed to prepare OCI statement");
	ApplyScanStatementAttributes(stmt.get(), ctx->errhp, result->settings);

	sword status = OCIStmtExecute(ctx->svchp, stmt.get(), ctx->errhp, 0, 0, nullptr, nullptr, OCI_DESCRIBE_ONLY);
	CheckOCIError(status, ctx->errhp, "Failed to execute OCI statement (Describe)");

	ub4 param_count = 0;
	CheckOCIError(OCIAttrGet(stmt.get(), OCI_HTYPE_STMT, &param_count, nullptr, OCI_ATTR_PARAM_COUNT, ctx->errhp),
	              ctx->errhp, "Failed to get OCI parameter count");

	vector<OracleTypeDecision> type_decisions;
	type_decisions.reserve(param_count);

	for (ub4 i = 1; i <= param_count; i++) {
		OCIParam *param_raw = nullptr;
		CheckOCIError(OCIParamGet(stmt.get(), OCI_HTYPE_STMT, ctx->errhp, reinterpret_cast<dvoid **>(&param_raw), i),
		              ctx->errhp, "Failed to get OCI parameter");
		OCIDescriptorPtr<OCIParam> param(param_raw, OCIDescriptorFreeDeleter {OCI_DTYPE_PARAM});

		ub2 data_type = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &data_type, nullptr, OCI_ATTR_DATA_TYPE, ctx->errhp),
		              ctx->errhp, "Failed to get OCI data type");

		OraText *col_name = nullptr;
		ub4 col_name_len = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, reinterpret_cast<dvoid *>(&col_name), &col_name_len,
		                         OCI_ATTR_NAME, ctx->errhp),
		              ctx->errhp, "Failed to get OCI column name");

		names.emplace_back(reinterpret_cast<const char *>(col_name), col_name_len);
		result->column_names.emplace_back(reinterpret_cast<const char *>(col_name), col_name_len);
		result->oci_types.push_back(data_type);

		ub2 precision = 0;
		sb1 scale = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &precision, nullptr, OCI_ATTR_PRECISION, ctx->errhp),
		              ctx->errhp, "Failed to get OCI precision");
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &scale, nullptr, OCI_ATTR_SCALE, ctx->errhp), ctx->errhp,
		              "Failed to get OCI scale");

		ub2 char_len = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &char_len, nullptr, OCI_ATTR_CHAR_SIZE, ctx->errhp),
		              ctx->errhp, "Failed to get OCI char size");
		ub2 data_size = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &data_size, nullptr, OCI_ATTR_DATA_SIZE, ctx->errhp),
		              ctx->errhp, "Failed to get OCI data size");
		ub1 raw_charset_form = SQLCS_IMPLICIT;
		if (OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &raw_charset_form, nullptr, OCI_ATTR_CHARSET_FORM, ctx->errhp) !=
		    OCI_SUCCESS) {
			raw_charset_form = SQLCS_IMPLICIT;
		}
		ub1 charset_form = (raw_charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;

		OracleTypeMetadata type_metadata;
		type_metadata.column_name = result->column_names.back();
		type_metadata.oci_type = data_type;
		type_metadata.has_oci_type = true;
		type_metadata.type_name = TryGetParamStringAttr(param.get(), ctx->errhp, OCI_ATTR_TYPE_NAME);
		type_metadata.oracle_data_type = type_metadata.type_name;
		type_metadata.type_owner = TryGetParamStringAttr(param.get(), ctx->errhp, OCI_ATTR_SCHEMA_NAME);
		type_metadata.precision = precision;
		type_metadata.has_precision = precision != 0;
		type_metadata.scale = scale;
		type_metadata.has_scale = precision != 0;
		type_metadata.char_length = char_len;
		type_metadata.data_length = data_size;
		type_metadata.charset_form = charset_form;

		if (data_type == SQLT_VEC) {
			ub1 vec_format = 0;
			if (OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &vec_format, nullptr, OCI_ATTR_VECTOR_DATA_FORMAT,
			               ctx->errhp) == OCI_SUCCESS) {
				if (vec_format == 3) {
					type_metadata.oracle_data_type = "VECTOR(*, FLOAT64)";
				} else if (vec_format == 4) {
					type_metadata.oracle_data_type = "VECTOR(*, INT8)";
				} else if (vec_format == 5) {
					type_metadata.oracle_data_type = "VECTOR(*, BINARY)";
				}
			}
		}

		auto decision = OracleTypeRegistry::ResolveOciDescribe(type_metadata, result->settings);
		OracleTypeRegistry::ValidateSupported(decision, type_metadata);
		const bool rewrites = decision.RequiresQueryRewrite(conversion_version);
		result->oracle_type_names.push_back(decision.normalized_type);
		result->pushdown_eligible.push_back(decision.pushdown_eligible);
		result->oci_sizes.push_back(ComputeOracleFetchBufferSize(decision.category, rewrites, data_size, char_len));
		result->charset_forms.push_back(rewrites ? SQLCS_IMPLICIT : decision.charset_form);
		return_types.push_back(decision.duckdb_type);
		type_decisions.push_back(decision);
	}

	result->converted_select_exprs.reserve(result->column_names.size());
	bool needs_wrapper = false;
	for (idx_t i = 0; i < result->column_names.size(); i++) {
		auto quoted_col = KeywordHelper::WriteQuotedAndEscaped(result->column_names[i], '"');
		auto &decision = type_decisions[i];
		if (decision.RequiresQueryRewrite(conversion_version)) {
			needs_wrapper = true;
			result->pushdown_eligible[i] = false;
			result->converted_select_exprs.push_back(StringUtil::Format(
			    "%s AS %s", decision.ConversionExpression(quoted_col, conversion_version).c_str(), quoted_col.c_str()));
		} else {
			result->converted_select_exprs.push_back(quoted_col);
		}
	}
	if (needs_wrapper) {
		result->base_query =
		    "SELECT " + StringUtil::Join(result->converted_select_exprs, ", ") + " FROM (\n" + query + "\n)";
		result->query = result->base_query;
	}

	result->original_types = return_types;
	result->original_names = names;

	return result;
}

constexpr idx_t PARALLEL_SCAN_MIN_ROWS = 100000;
constexpr idx_t PARALLEL_SCAN_MAX_WORKERS = 8;
constexpr idx_t PARALLEL_SCAN_MAX_CHUNKS = 16;

struct OracleExtentRun {
	uint64_t relative_fno = 0;
	uint64_t start_block = 0;
	uint64_t blocks = 0;
};

struct OracleRowidRange {
	uint64_t lo_rfno = 0;
	uint64_t lo_block = 0;
	uint64_t hi_rfno = 0;
	uint64_t hi_block = 0;
};

bool IsPositiveIntegerString(const string &value) {
	if (value.empty()) {
		return false;
	}
	bool has_nonzero = false;
	for (const char c : value) {
		if (c < '0' || c > '9') {
			return false;
		}
		if (c != '0') {
			has_nonzero = true;
		}
	}
	return has_nonzero;
}

bool IsValidRowidString(const string &value) {
	if (value.empty() || value.size() > 64) {
		return false;
	}
	for (const char c : value) {
		const bool is_alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
		const bool is_digit = (c >= '0' && c <= '9');
		if (!is_alpha && !is_digit && c != '+' && c != '/') {
			return false;
		}
	}
	return true;
}

OracleScanStreamState::~OracleScanStreamState() {
	StopPrefetchThread();
}

void OracleScanStreamState::AllocateBufferSlot(idx_t slot_idx) {
	auto &slot = slots[slot_idx];
	if (slot.allocated) {
		return;
	}
	auto ctx = conn_handle->Get();
	const idx_t col_count = define_plans.size();
	slot.buffers.resize(col_count);
	slot.datetime_arrays.resize(col_count);
	slot.indicators.resize(col_count);
	slot.return_lens.resize(col_count);

	for (idx_t i = 0; i < col_count; i++) {
		const auto &plan = define_plans[i];
		slot.indicators[i].resize(fetch_size);
		slot.return_lens[i].resize(fetch_size);
		if (plan.datetime_dtype != 0) {
			slot.datetime_arrays[i] = OCIDateTimeArray(ctx->envhp, plan.datetime_dtype, fetch_size);
		} else {
			slot.buffers[i].resize(static_cast<size_t>(plan.element_size) * static_cast<size_t>(fetch_size));
		}
	}
	slot.allocated = true;
}

void OracleScanStreamState::BindSlotDefines(idx_t slot_idx) {
	auto &slot = slots[slot_idx];
	const idx_t col_count = define_plans.size();
	for (idx_t i = 0; i < col_count; i++) {
		const auto &plan = define_plans[i];
		dvoid *valuep = plan.datetime_dtype != 0 ? reinterpret_cast<dvoid *>(slot.datetime_arrays[i].Data())
		                                         : static_cast<dvoid *>(slot.buffers[i].data());
		CheckOCIError(OCIDefineByPos(stmt.get(), &defines[i], err, static_cast<ub4>(i + 1), valuep,
		                             static_cast<sb4>(plan.element_size), plan.define_type, slot.indicators[i].data(),
		                             slot.return_lens[i].data(), nullptr, OCI_DEFAULT),
		              err, "Failed to define OCI column");
		if (plan.define_type == SQLT_CHR && plan.charset_form == SQLCS_NCHAR) {
			ApplyNCharDefineAttributes(defines[i], err);
		}
		CheckOCIError(OCIDefineArrayOfStruct(defines[i], err, plan.element_size, sizeof(sb2), sizeof(ub2), 0), err,
		              "Failed to set OCI array of struct");
	}
}

void OracleScanStreamState::StartPrefetchForSlot(idx_t slot_idx) {
	if (!prefetch_worker_started) {
		if (!worker_err) {
			auto ctx = conn_handle->Get();
			OCIError *raw_worker_err = nullptr;
			CheckOCIAllocStatus(
			    OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&raw_worker_err), OCI_HTYPE_ERROR, 0, nullptr),
			    "Failed to allocate OCI prefetch error handle");
			worker_err = OCIHandlePtr<OCIError>(raw_worker_err, OCIHandleFreeDeleter {OCI_HTYPE_ERROR});
		}
		prefetch_stop = false;

		prefetch_thread = std::thread([this]() {
			while (true) {
				idx_t target_slot = 0;
				{
					std::unique_lock<std::mutex> lock(prefetch_mutex);
					prefetch_cv.wait(lock, [this]() { return prefetch_stop || prefetch_in_flight; });
					if (prefetch_stop) {
						return;
					}
					target_slot = prefetch_target_slot;
				}

				auto &slot = slots[target_slot];
				slot.has_error = false;
				slot.error_message.clear();
				slot.truncation_ora1406 = false;
				slot.rows_fetched = 0;
				slot.fetch_status = OCI_SUCCESS;

				try {
					const sword status = OCIStmtFetch2(stmt.get(), worker_err.get(), static_cast<ub4>(fetch_size),
					                                   OCI_FETCH_NEXT, 0, OCI_DEFAULT);
					slot.fetch_status = status;
					if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA) {
						slot.has_error = true;
						slot.error_message =
						    FormatOCIErrorMessage(status, worker_err.get(), "Failed to fetch OCI data");
					} else {
						slot.truncation_ora1406 =
						    (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(worker_err.get(), 1406));
						ub4 rows_fetched = 0;
						const sword attr_status = OCIAttrGet(stmt.get(), OCI_HTYPE_STMT, &rows_fetched, nullptr,
						                                     OCI_ATTR_ROWS_FETCHED, worker_err.get());
						if (attr_status != OCI_SUCCESS && attr_status != OCI_SUCCESS_WITH_INFO) {
							slot.has_error = true;
							slot.error_message =
							    FormatOCIErrorMessage(attr_status, worker_err.get(), "Failed to get rows fetched");
						} else {
							slot.rows_fetched = rows_fetched;
						}
					}
				} catch (const std::exception &ex) {
					slot.has_error = true;
					slot.error_message = ex.what();
				} catch (...) {
					slot.has_error = true;
					slot.error_message = "Unknown error during OCI background prefetch";
				}

				{
					std::lock_guard<std::mutex> lock(prefetch_mutex);
					prefetch_in_flight = false;
				}
				prefetch_cv.notify_one();
			}
		});
		prefetch_worker_started = true;
	}

	{
		std::lock_guard<std::mutex> lock(prefetch_mutex);
		prefetch_target_slot = slot_idx;
		prefetch_in_flight = true;
	}
	prefetch_cv.notify_one();
	prefetch_pending = true;
}

void OracleScanStreamState::WaitForPrefetch() {
	{
		std::unique_lock<std::mutex> lock(prefetch_mutex);
		prefetch_cv.wait(lock, [this]() { return !prefetch_in_flight || prefetch_stop; });
	}
	prefetch_pending = false;
}

void OracleScanStreamState::StopPrefetchThread() noexcept {
	if (!prefetch_worker_started && !prefetch_thread.joinable()) {
		return;
	}
	try {
		{
			std::lock_guard<std::mutex> lock(prefetch_mutex);
			prefetch_stop = true;
		}
		prefetch_cv.notify_all();
		if (prefetch_thread.joinable()) {
			prefetch_thread.join();
		}
		prefetch_worker_started = false;
		prefetch_in_flight = false;
		prefetch_pending = false;
	} catch (...) {
	}
}

void PrepareScanStream(OracleScanStreamState &stream, const OracleBindData &bind, const OracleScanState &gstate,
                       const string &sql, bool reuse_existing_connection, ub4 release_mode = OCI_DEFAULT) {
	stream.StopPrefetchThread();
	stream.stmt.reset();
	stream.define_plans = gstate.define_plans;
	stream.defines.assign(stream.define_plans.size(), nullptr);
	stream.fetch_size = gstate.fetch_size;
	stream.executed_query = sql;
	stream.executed = false;
	stream.finished = false;
	stream.full_batches = 0;
	stream.prefetch_pending = false;
	stream.prefetch_worker_started = false;
	stream.prefetch_in_flight = false;
	stream.prefetch_stop = false;
	stream.prefetch_target_slot = 1;

	if (!reuse_existing_connection || !stream.conn_handle) {
		for (auto &slot : stream.slots) {
			slot = OracleScanBufferSlot();
		}
		stream.worker_err.reset();
		stream.err = nullptr;
		stream.conn_handle =
		    OracleConnectionManager::Instance().Acquire(bind.connection_string, bind.wallet_path, bind.settings);
	} else {
		for (auto &slot : stream.slots) {
			slot.fetch_status = OCI_SUCCESS;
			slot.rows_fetched = 0;
			slot.truncation_ora1406 = false;
			slot.has_error = false;
			slot.error_message.clear();
		}
	}

	auto ctx = stream.conn_handle->Get();
	stream.err = ctx->errhp;

	if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] PrepareScanStream: preparing query: %s\n", stream.executed_query.c_str());
	}

	stream.stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, stream.executed_query, "Failed to prepare OCI statement",
	                                  release_mode);
	ApplyScanStatementAttributes(stream.stmt.get(), ctx->errhp, bind.settings, bind.pushed_limit);
	stream.AllocateBufferSlot(0);
	stream.BindSlotDefines(0);

	idx_t scan_buffer_bytes = 0;
	const auto &slot0 = stream.slots[0];
	for (const auto &buffer : slot0.buffers) {
		scan_buffer_bytes += buffer.size();
	}
	for (const auto &dt_array : slot0.datetime_arrays) {
		scan_buffer_bytes += dt_array.Size() * sizeof(OCIDateTime *);
	}
	OracleDebugRecordScanBufferBytes(scan_buffer_bytes);
}

void FetchNextChunkFromStream(ClientContext &context, const OracleBindData &bind, const OracleScanState &gstate,
                              OracleScanStreamState &stream, DataChunk &output) {
	if (stream.finished) {
		output.SetChildCardinality(0);
		return;
	}

	auto ctx = stream.conn_handle->Get();
	idx_t current_slot_idx = 0;

	if (!stream.executed) {
		auto &slot0 = stream.slots[0];
		slot0.has_error = false;
		slot0.error_message.clear();
		slot0.truncation_ora1406 = false;
		slot0.rows_fetched = 0;

		const auto &sql_to_execute = stream.executed_query.empty() ? bind.query : stream.executed_query;
		if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] executing SQL (once): %s\n", sql_to_execute.c_str());
		}
		OracleDebugRecordQuery(sql_to_execute);
		const sword status = OCIStmtExecute(ctx->svchp, stream.stmt.get(), ctx->errhp,
		                                    static_cast<ub4>(stream.fetch_size), 0, nullptr, nullptr, OCI_DEFAULT);
		if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA) {
			CheckOCIError(status, ctx->errhp, "Failed to execute OCI statement");
		}
		slot0.fetch_status = status;
		slot0.truncation_ora1406 = (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(ctx->errhp, 1406));
		ub4 rows_fetched = 0;
		CheckOCIError(
		    OCIAttrGet(stream.stmt.get(), OCI_HTYPE_STMT, &rows_fetched, nullptr, OCI_ATTR_ROWS_FETCHED, ctx->errhp),
		    ctx->errhp, "Failed to get rows fetched");
		slot0.rows_fetched = rows_fetched;
		stream.executed = true;
		if (status != OCI_NO_DATA && slot0.rows_fetched == stream.fetch_size) {
			stream.full_batches = 1;
		}
	} else if (stream.prefetch_pending) {
		stream.WaitForPrefetch();
		current_slot_idx = stream.prefetch_target_slot;
		if (stream.slots[current_slot_idx].has_error) {
			throw IOException("%s", stream.slots[current_slot_idx].error_message.c_str());
		}
	} else {
		auto &slot0 = stream.slots[0];
		slot0.has_error = false;
		slot0.error_message.clear();
		slot0.truncation_ora1406 = false;
		slot0.rows_fetched = 0;

		const sword status = OCIStmtFetch2(stream.stmt.get(), ctx->errhp, static_cast<ub4>(stream.fetch_size),
		                                   OCI_FETCH_NEXT, 0, OCI_DEFAULT);
		if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA) {
			CheckOCIError(status, ctx->errhp, "Failed to fetch OCI data");
		}
		slot0.fetch_status = status;
		slot0.truncation_ora1406 = (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(ctx->errhp, 1406));
		ub4 rows_fetched = 0;
		CheckOCIError(
		    OCIAttrGet(stream.stmt.get(), OCI_HTYPE_STMT, &rows_fetched, nullptr, OCI_ATTR_ROWS_FETCHED, ctx->errhp),
		    ctx->errhp, "Failed to get rows fetched");
		slot0.rows_fetched = rows_fetched;
		if (status != OCI_NO_DATA && slot0.rows_fetched == stream.fetch_size) {
			stream.full_batches++;
		}
	}

	const auto &slot = stream.slots[current_slot_idx];
	OracleDebugRecordFetch(slot.rows_fetched);
	if (OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] fetch status=%d rows=%u\n", slot.fetch_status,
		        static_cast<uint32_t>(slot.rows_fetched));
	}

	vector<bool> col_all_valid(gstate.active_bind_cols.size(), true);
	for (idx_t active_idx = 0; active_idx < gstate.active_bind_cols.size(); active_idx++) {
		const auto &inds = slot.indicators[active_idx];
		uint16_t ind_mask = 0;
		for (idx_t r = 0; r < slot.rows_fetched; r++) {
			ind_mask = static_cast<uint16_t>(ind_mask | static_cast<uint16_t>(inds[r]));
		}
		col_all_valid[active_idx] = (ind_mask == 0);
		if (ind_mask != 0) {
			for (idx_t r = 0; r < slot.rows_fetched; r++) {
				const sb2 ind = inds[r];
				if (ind == -2 || ind > 0) {
					const auto &col_name = gstate.active_col_names[active_idx];
					throw IOException("Oracle value for column \"%s\" exceeds the bounded fetch buffer",
					                  col_name.c_str());
				}
			}
		}
	}
	if (slot.truncation_ora1406) {
		throw IOException("Oracle fetch returned diagnostic information; a value may exceed the bounded fetch buffer");
	}

	if (slot.fetch_status == OCI_NO_DATA && slot.rows_fetched == 0) {
		stream.finished = true;
		output.SetChildCardinality(0);
		return;
	}

	const auto &output_types = output.GetTypes();
	auto populate_output_column = [&](idx_t col_idx, idx_t active_idx) {
		const auto &plan = gstate.define_plans[active_idx];
		const bool is_datetime = plan.datetime_dtype != 0;
		const OracleColumnBatch batch {
		    slot.rows_fetched,
		    plan.define_type,
		    is_datetime ? nullptr : slot.buffers[active_idx].data(),
		    plan.element_size,
		    is_datetime ? slot.datetime_arrays[active_idx].Data() : nullptr,
		    ctx->authp,
		    ctx->errhp,
		    slot.indicators[active_idx].data(),
		    slot.return_lens[active_idx].data(),
		    col_all_valid[active_idx],
		    output_types[col_idx],
		    gstate.active_col_names[active_idx],
		    gstate.active_oracle_types[active_idx],
		};
		PopulateOracleOutputColumn(context, output.data[col_idx], batch);
	};

	for (idx_t col_idx = 0; col_idx < output.ColumnCount(); col_idx++) {
		if (col_idx >= gstate.output_to_active_idx.size()) {
			continue;
		}
		const idx_t active_idx = gstate.output_to_active_idx[col_idx];
		if (active_idx == DConstants::INVALID_INDEX || active_idx >= gstate.define_plans.size()) {
			continue;
		}
		if (gstate.define_plans[active_idx].datetime_dtype != 0) {
			populate_output_column(col_idx, active_idx);
		}
	}

	if (slot.fetch_status != OCI_NO_DATA && stream.full_batches >= 2) {
		const idx_t next_slot_idx = 1 - current_slot_idx;
		stream.AllocateBufferSlot(next_slot_idx);
		stream.BindSlotDefines(next_slot_idx);
		stream.StartPrefetchForSlot(next_slot_idx);
	}

	for (idx_t col_idx = 0; col_idx < output.ColumnCount(); col_idx++) {
		if (col_idx >= gstate.output_to_active_idx.size()) {
			continue;
		}
		const idx_t active_idx = gstate.output_to_active_idx[col_idx];
		if (active_idx == DConstants::INVALID_INDEX || active_idx >= gstate.define_plans.size()) {
			continue;
		}
		if (gstate.define_plans[active_idx].datetime_dtype == 0) {
			populate_output_column(col_idx, active_idx);
		}
	}

	output.SetChildCardinality(slot.rows_fetched);
	if (slot.fetch_status == OCI_NO_DATA) {
		stream.finished = true;
	}
}

vector<OracleParallelSplit> TryPlanParallelSplits(const OracleBindData &bind) {
	const idx_t conn_limit = OracleEffectiveConnectionLimit(bind.settings);
	if (!bind.is_base_table || !bind.estimated_rows.IsValid() ||
	    bind.estimated_rows.GetIndex() < PARALLEL_SCAN_MIN_ROWS || conn_limit < 2) {
		if (OracleDebugEnabled()) {
			fprintf(stderr,
			        "[oracle] TryPlanParallelSplits: skipped (base=%d, est_valid=%d, est=%llu, conn_limit=%llu)\n",
			        bind.is_base_table ? 1 : 0, bind.estimated_rows.IsValid() ? 1 : 0,
			        static_cast<unsigned long long>(bind.estimated_rows.IsValid() ? bind.estimated_rows.GetIndex() : 0),
			        static_cast<unsigned long long>(conn_limit));
		}
		return {};
	}
	if (bind.direct_from_sql.empty() || StringUtil::Upper(bind.direct_from_sql).find(" AS OF ") != string::npos) {
		return {};
	}
	if (bind.pushed_limit.IsValid() || bind.pushed_offset.IsValid() || !bind.pushed_order_by.empty() ||
	    bind.has_pushed_aggregate || bind.pushed_distinct) {
		return {};
	}
	if (HasDuplicateColumnNames(bind.original_names) || bind.schema_name.empty() || bind.table_name.empty()) {
		return {};
	}

	const idx_t max_workers = MinValue<idx_t>(conn_limit, PARALLEL_SCAN_MAX_WORKERS);

	try {
		OracleConnection plan_conn;
		plan_conn.Connect(bind.connection_string, bind.wallet_path, bind.settings);

		string scn_str;
		try {
			auto scn_res = plan_conn.Query("SELECT CURRENT_SCN FROM V$DATABASE");
			if (!scn_res.rows.empty() && !scn_res.rows[0].empty()) {
				scn_str = scn_res.rows[0][0];
			}
		} catch (...) {
			scn_str.clear();
		}
		if (scn_str.empty()) {
			auto scn_res = plan_conn.Query("SELECT DBMS_FLASHBACK.GET_SYSTEM_CHANGE_NUMBER FROM DUAL");
			if (!scn_res.rows.empty() && !scn_res.rows[0].empty()) {
				scn_str = scn_res.rows[0][0];
			}
		}
		StringUtil::Trim(scn_str);
		if (!IsPositiveIntegerString(scn_str)) {
			return {};
		}

		const auto quoted_schema = KeywordHelper::WriteQuotedAndEscaped(bind.schema_name, '"');
		const auto quoted_table = KeywordHelper::WriteQuotedAndEscaped(bind.table_name, '"');

		// Verify Oracle accepts flashback AS OF SCN on this table before committing to
		// parallel splits; freshly created or recently altered tables can reject AS OF SCN
		// with ORA-01466 until Oracle's DDL/SCN mapping advances.
		plan_conn.Query(StringUtil::Format("SELECT 1 FROM %s.%s AS OF SCN %s WHERE 1 = 0", quoted_schema.c_str(),
		                                   quoted_table.c_str(), scn_str.c_str()),
		                OCI_STRLS_CACHE_DELETE);

		OraclePartitionMetadata part_meta;
		if (bind.catalog_state) {
			part_meta =
			    bind.catalog_state->LoadPartitionMetadataWithConnection(plan_conn, bind.schema_name, bind.table_name);
		}
		if (part_meta.is_partitioned && part_meta.partition_names.size() < 2) {
			return {};
		}
		if (part_meta.is_partitioned && part_meta.partition_names.size() >= 2) {
			const idx_t metadata_limit =
			    OracleEffectiveMetadataResultLimit(bind.catalog_state ? bind.catalog_state->settings : bind.settings);
			if (part_meta.partition_names.size() >= metadata_limit) {
				return {};
			}
			vector<OracleParallelSplit> splits;
			splits.reserve(part_meta.partition_names.size());
			for (const auto &part_name : part_meta.partition_names) {
				if (part_name.empty()) {
					return {};
				}
				OracleParallelSplit split;
				split.from_sql =
				    StringUtil::Format("%s.%s PARTITION (%s) AS OF SCN %s", quoted_schema.c_str(), quoted_table.c_str(),
				                       KeywordHelper::WriteQuotedAndEscaped(part_name, '"').c_str(), scn_str.c_str());
				splits.push_back(std::move(split));
			}
			return splits;
		}

		// USER_EXTENTS omits RELATIVE_FNO and BLOCK_ID; ROWID range synthesis requires DBA_EXTENTS.
		OracleResult extent_res;
		if (bind.owner_is_session_user) {
			extent_res = plan_conn.QueryWithStringBinds("SELECT o.data_object_id, e.relative_fno, e.block_id, e.blocks "
			                                            "FROM dba_extents e "
			                                            "JOIN user_objects o ON o.object_name = e.segment_name "
			                                            "WHERE e.owner = :1 "
			                                            "AND e.segment_name = :2 "
			                                            "AND e.segment_type = 'TABLE' "
			                                            "AND o.object_type = 'TABLE' "
			                                            "AND o.subobject_name IS NULL "
			                                            "AND o.data_object_id IS NOT NULL "
			                                            "ORDER BY e.relative_fno, e.block_id",
			                                            {bind.schema_name, bind.table_name});
		} else {
			extent_res = plan_conn.QueryWithStringBinds(
			    "SELECT o.data_object_id, e.relative_fno, e.block_id, e.blocks "
			    "FROM dba_extents e "
			    "JOIN all_objects o ON o.owner = e.owner AND o.object_name = e.segment_name "
			    "WHERE e.owner = :1 "
			    "AND e.segment_name = :2 "
			    "AND e.segment_type = 'TABLE' "
			    "AND o.object_type = 'TABLE' "
			    "AND o.subobject_name IS NULL "
			    "AND o.data_object_id IS NOT NULL "
			    "ORDER BY e.relative_fno, e.block_id",
			    {bind.schema_name, bind.table_name});
		}

		if (extent_res.rows.empty()) {
			return {};
		}

		bool has_data_object_id = false;
		uint64_t data_object_id = 0;
		uint64_t total_blocks = 0;
		vector<OracleExtentRun> raw_extents;
		raw_extents.reserve(extent_res.rows.size());

		for (const auto &row : extent_res.rows) {
			if (row.size() < 4) {
				return {};
			}
			idx_t obj_id = 0;
			idx_t rfno = 0;
			idx_t block_id = 0;
			idx_t blocks = 0;
			if (!TryParseOracleMetadataIndex(row[0], obj_id) || !TryParseOracleMetadataIndex(row[1], rfno) ||
			    !TryParseOracleMetadataIndex(row[2], block_id) || !TryParseOracleMetadataIndex(row[3], blocks) ||
			    blocks == 0) {
				return {};
			}
			if (block_id > NumericLimits<uint64_t>::Maximum() - blocks ||
			    total_blocks > NumericLimits<uint64_t>::Maximum() - blocks) {
				return {};
			}
			if (!has_data_object_id) {
				data_object_id = obj_id;
				has_data_object_id = true;
			} else if (obj_id != data_object_id) {
				return {};
			}
			total_blocks += blocks;
			raw_extents.push_back({rfno, block_id, blocks});
		}

		if (total_blocks < 2) {
			return {};
		}

		std::sort(raw_extents.begin(), raw_extents.end(), [](const OracleExtentRun &a, const OracleExtentRun &b) {
			if (a.relative_fno != b.relative_fno) {
				return a.relative_fno < b.relative_fno;
			}
			return a.start_block < b.start_block;
		});

		vector<OracleExtentRun> runs;
		runs.reserve(raw_extents.size());
		for (const auto &ext : raw_extents) {
			if (!runs.empty() && runs.back().relative_fno == ext.relative_fno) {
				const uint64_t prev_end = runs.back().start_block + runs.back().blocks;
				if (ext.start_block < prev_end) {
					return {};
				}
				if (ext.start_block == prev_end) {
					runs.back().blocks += ext.blocks;
					continue;
				}
			}
			runs.push_back(ext);
		}

		const uint64_t target_chunks = MinValue<uint64_t>(
		    MinValue<uint64_t>(static_cast<uint64_t>(max_workers) * 2, total_blocks), PARALLEL_SCAN_MAX_CHUNKS);
		if (target_chunks < 2) {
			return {};
		}

		vector<OracleRowidRange> ranges;
		ranges.reserve(static_cast<size_t>(target_chunks));
		const uint64_t base_chunk_blocks = total_blocks / target_chunks;
		const uint64_t extra_blocks = total_blocks % target_chunks;

		size_t run_idx = 0;
		uint64_t offset_in_run = 0;
		for (uint64_t chunk_idx = 0; chunk_idx < target_chunks && run_idx < runs.size(); chunk_idx++) {
			uint64_t remaining = base_chunk_blocks + (chunk_idx < extra_blocks ? 1 : 0);
			if (remaining == 0) {
				continue;
			}
			const uint64_t lo_rfno = runs[run_idx].relative_fno;
			const uint64_t lo_block = runs[run_idx].start_block + offset_in_run;
			uint64_t hi_rfno = lo_rfno;
			uint64_t hi_block = lo_block;

			while (remaining > 0 && run_idx < runs.size()) {
				const auto &run = runs[run_idx];
				const uint64_t avail = run.blocks - offset_in_run;
				const uint64_t take = MinValue<uint64_t>(remaining, avail);
				hi_rfno = run.relative_fno;
				hi_block = run.start_block + offset_in_run + take - 1;
				offset_in_run += take;
				remaining -= take;
				if (offset_in_run == run.blocks) {
					run_idx++;
					offset_in_run = 0;
				}
			}
			ranges.push_back({lo_rfno, lo_block, hi_rfno, hi_block});
		}

		if (ranges.size() < 2 || run_idx != runs.size() || offset_in_run != 0) {
			return {};
		}

		vector<string> union_selects;
		union_selects.reserve(ranges.size());
		const string obj_id_str = std::to_string(data_object_id);
		for (const auto &range : ranges) {
			union_selects.push_back(StringUtil::Format(
			    "SELECT ROWIDTOCHAR(DBMS_ROWID.ROWID_CREATE(1, %s, %s, %s, 0)), "
			    "ROWIDTOCHAR(DBMS_ROWID.ROWID_CREATE(1, %s, %s, %s, 32767)) FROM DUAL",
			    obj_id_str.c_str(), std::to_string(range.lo_rfno).c_str(), std::to_string(range.lo_block).c_str(),
			    obj_id_str.c_str(), std::to_string(range.hi_rfno).c_str(), std::to_string(range.hi_block).c_str()));
		}

		auto rowid_res = plan_conn.Query(StringUtil::Join(union_selects, " UNION ALL "), OCI_STRLS_CACHE_DELETE);
		if (rowid_res.rows.size() != ranges.size()) {
			return {};
		}

		const string base_from_sql =
		    StringUtil::Format("%s.%s AS OF SCN %s", quoted_schema.c_str(), quoted_table.c_str(), scn_str.c_str());
		vector<OracleParallelSplit> splits;
		splits.reserve(rowid_res.rows.size());
		for (const auto &row : rowid_res.rows) {
			if (row.size() < 2) {
				return {};
			}
			string lo_rid = row[0];
			string hi_rid = row[1];
			StringUtil::Trim(lo_rid);
			StringUtil::Trim(hi_rid);
			if (!IsValidRowidString(lo_rid) || !IsValidRowidString(hi_rid)) {
				return {};
			}
			OracleParallelSplit split;
			split.from_sql = base_from_sql;
			split.extra_where = StringUtil::Format("ROWID BETWEEN CHARTOROWID('%s') AND CHARTOROWID('%s')",
			                                       lo_rid.c_str(), hi_rid.c_str());
			splits.push_back(std::move(split));
		}
		return splits;
	} catch (const std::exception &ex) {
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] TryPlanParallelSplits fallback: %s\n", ex.what());
		}
		return {};
	} catch (...) {
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] TryPlanParallelSplits fallback: unknown exception\n");
		}
		return {};
	}
}

} // namespace

OracleBindData::OracleBindData() {
}

unique_ptr<FunctionData> OracleBindData::Copy() const {
	auto copy = make_uniq<OracleBindData>();
	copy->connection_string = connection_string;
	copy->wallet_path = wallet_path;
	copy->base_query = base_query;
	copy->query = query;
	copy->direct_from_sql = direct_from_sql;
	copy->direct_select_list_sql = direct_select_list_sql;
	copy->oci_types = oci_types;
	copy->oci_sizes = oci_sizes;
	copy->charset_forms = charset_forms;
	copy->oracle_type_names = oracle_type_names;
	copy->pushdown_eligible = pushdown_eligible;
	copy->pushdown_clauses = pushdown_clauses;
	copy->column_names = column_names;
	copy->original_types = original_types;
	copy->original_names = original_names;
	copy->converted_select_exprs = converted_select_exprs;
	copy->settings = settings;
	copy->table_entry = table_entry;
	copy->estimated_rows = estimated_rows;
	copy->pushed_limit = pushed_limit;
	copy->pushed_offset = pushed_offset;
	copy->pushed_order_by = pushed_order_by;
	copy->pushed_select_exprs = pushed_select_exprs;
	copy->pushed_group_by = pushed_group_by;
	copy->pushed_distinct = pushed_distinct;
	copy->has_pushed_aggregate = has_pushed_aggregate;
	copy->is_base_table = is_base_table;
	copy->owner_is_session_user = owner_is_session_user;
	copy->schema_name = schema_name;
	copy->table_name = table_name;
	copy->catalog_state = catalog_state;
	return copy;
}

bool OracleBindData::Equals(const FunctionData &other) const {
	const auto &other_bind_data = other.Cast<OracleBindData>();
	return connection_string == other_bind_data.connection_string && wallet_path == other_bind_data.wallet_path &&
	       base_query == other_bind_data.base_query && query == other_bind_data.query &&
	       direct_from_sql == other_bind_data.direct_from_sql &&
	       direct_select_list_sql == other_bind_data.direct_select_list_sql &&
	       column_names == other_bind_data.column_names && original_names == other_bind_data.original_names &&
	       original_types == other_bind_data.original_types &&
	       converted_select_exprs == other_bind_data.converted_select_exprs &&
	       oracle_type_names == other_bind_data.oracle_type_names &&
	       pushdown_eligible == other_bind_data.pushdown_eligible && oci_types == other_bind_data.oci_types &&
	       oci_sizes == other_bind_data.oci_sizes && pushdown_clauses == other_bind_data.pushdown_clauses &&
	       charset_forms == other_bind_data.charset_forms && table_entry == other_bind_data.table_entry &&
	       estimated_rows == other_bind_data.estimated_rows && pushed_limit == other_bind_data.pushed_limit &&
	       pushed_offset == other_bind_data.pushed_offset && pushed_order_by == other_bind_data.pushed_order_by &&
	       pushed_select_exprs == other_bind_data.pushed_select_exprs &&
	       pushed_group_by == other_bind_data.pushed_group_by && pushed_distinct == other_bind_data.pushed_distinct &&
	       has_pushed_aggregate == other_bind_data.has_pushed_aggregate &&
	       is_base_table == other_bind_data.is_base_table &&
	       owner_is_session_user == other_bind_data.owner_is_session_user &&
	       schema_name == other_bind_data.schema_name && table_name == other_bind_data.table_name &&
	       catalog_state == other_bind_data.catalog_state && settings == other_bind_data.settings;
}

string BuildOracleScanQuery(const OracleBindData &bind, const vector<idx_t> &active_bind_cols,
                            const vector<string> &extra_where_clauses, const string &from_override) {
	vector<string> all_where_clauses;
	all_where_clauses.reserve(bind.pushdown_clauses.size() + extra_where_clauses.size());
	for (const auto &clause : bind.pushdown_clauses) {
		if (!clause.empty()) {
			all_where_clauses.push_back(clause);
		}
	}
	for (const auto &clause : extra_where_clauses) {
		if (!clause.empty()) {
			all_where_clauses.push_back(clause);
		}
	}
	const string where_sql =
	    all_where_clauses.empty() ? string() : (" WHERE " + StringUtil::Join(all_where_clauses, " AND "));

	const string &from_sql = from_override.empty() ? bind.direct_from_sql : from_override;
	if (!from_sql.empty()) {
		string query = bind.pushed_distinct ? "SELECT DISTINCT " : "SELECT ";
		if (bind.has_pushed_aggregate) {
			if (active_bind_cols.empty()) {
				query += bind.pushed_group_by.empty() ? "COUNT(*)" : "1";
			} else {
				vector<string> select_items;
				select_items.reserve(active_bind_cols.size());
				for (const auto bind_col_idx : active_bind_cols) {
					if (bind_col_idx < bind.pushed_select_exprs.size()) {
						select_items.push_back(bind.pushed_select_exprs[bind_col_idx]);
					}
				}
				query += select_items.empty() ? (bind.pushed_group_by.empty() ? "COUNT(*)" : "1")
				                              : StringUtil::Join(select_items, ", ");
			}
		} else if (active_bind_cols.empty()) {
			query += "1";
		} else {
			const auto col_select_exprs = ResolveColumnSelectExprs(bind);
			vector<string> select_items;
			select_items.reserve(active_bind_cols.size());
			for (const auto bind_col_idx : active_bind_cols) {
				select_items.push_back(col_select_exprs[bind_col_idx]);
			}
			query += StringUtil::Join(select_items, ", ");
		}

		query += " FROM " + from_sql + where_sql;
		if (!bind.pushed_group_by.empty()) {
			query += " GROUP BY " + StringUtil::Join(bind.pushed_group_by, ", ");
		}
		if (!bind.pushed_order_by.empty()) {
			query += " ORDER BY " + StringUtil::Join(bind.pushed_order_by, ", ");
		}
		if (bind.pushed_offset.IsValid() && bind.pushed_offset.GetIndex() > 0) {
			query += " OFFSET " + std::to_string(bind.pushed_offset.GetIndex()) + " ROWS";
		}
		if (bind.pushed_limit.IsValid()) {
			query += " FETCH NEXT " + std::to_string(bind.pushed_limit.GetIndex()) + " ROWS ONLY";
		}
		return query;
	}

	bool is_identity = (active_bind_cols.size() == bind.original_names.size());
	if (is_identity) {
		for (idx_t i = 0; i < active_bind_cols.size(); i++) {
			if (active_bind_cols[i] != i) {
				is_identity = false;
				break;
			}
		}
	}
	if (is_identity && all_where_clauses.empty()) {
		return bind.base_query;
	}
	if (active_bind_cols.empty()) {
		return "SELECT 1 FROM (\n" + bind.base_query + "\n)" + where_sql;
	}
	vector<string> select_items;
	select_items.reserve(active_bind_cols.size());
	for (const auto bind_col_idx : active_bind_cols) {
		select_items.push_back(KeywordHelper::WriteQuotedAndEscaped(bind.original_names[bind_col_idx], '"'));
	}
	return "SELECT " + StringUtil::Join(select_items, ", ") + " FROM (\n" + bind.base_query + "\n)" + where_sql;
}

BindInfo OracleGetBindInfo(TableFunctionGetBindInfoInput &input) {
	if (input.bind_data) {
		auto &oracle_bind = input.bind_data->Cast<OracleBindData>();
		if (oracle_bind.table_entry) {
			return BindInfo(ScanType::TABLE);
		}
	}
	return BindInfo(ScanType::EXTERNAL);
}

optional_ptr<TableCatalogEntry> OracleGetTableEntry(optional_ptr<const FunctionData> bind_data) {
	if (bind_data) {
		auto &oracle_bind = bind_data->Cast<OracleBindData>();
		return oracle_bind.table_entry;
	}
	return nullptr;
}

unique_ptr<NodeStatistics> OracleCardinality(ClientContext &, const FunctionData *bind_data) {
	if (bind_data) {
		const auto &oracle_bind = bind_data->Cast<OracleBindData>();
		if (oracle_bind.estimated_rows.IsValid() && oracle_bind.estimated_rows.GetIndex() > 0) {
			return make_uniq<NodeStatistics>(oracle_bind.estimated_rows.GetIndex());
		}
	}
	return nullptr;
}

InsertionOrderPreservingMap<string> OracleToString(TableFunctionToStringInput &input) {
	InsertionOrderPreservingMap<string> result;
	if (input.bind_data) {
		const auto &bind = input.bind_data->Cast<OracleBindData>();
		if (!bind.direct_from_sql.empty()) {
			result["Table"] = bind.direct_from_sql;
		}
		if (!bind.query.empty()) {
			result["Query"] = bind.query;
		}
	}
	return result;
}

unique_ptr<FunctionData> OracleScanBind(ClientContext &context, TableFunctionBindInput &input,
                                        vector<LogicalType> &return_types, vector<Identifier> &names) {
	if (input.inputs.size() < 3 || input.inputs[0].IsNull() || input.inputs[1].IsNull() || input.inputs[2].IsNull()) {
		throw InvalidInputException("oracle_scan connection, schema, and table arguments cannot be NULL");
	}
	auto connection_string = input.inputs[0].GetValue<string>();
	auto schema_name = input.inputs[1].GetValue<string>();
	auto table_name = input.inputs[2].GetValue<string>();
	StringUtil::Trim(connection_string);
	StringUtil::Trim(schema_name);
	StringUtil::Trim(table_name);
	if (connection_string.empty() || schema_name.empty() || table_name.empty()) {
		throw InvalidInputException("oracle_scan connection, schema, and table arguments cannot be empty");
	}

	bool has_scn = input.named_parameters.find("as_of_scn") != input.named_parameters.end();
	bool has_ts = input.named_parameters.find("as_of_timestamp") != input.named_parameters.end();
	if (has_scn && has_ts) {
		throw InvalidInputException("oracle_scan cannot specify both as_of_scn and as_of_timestamp");
	}
	string flashback_clause;
	if (has_scn) {
		const auto &scn_val = input.named_parameters.at("as_of_scn");
		if (scn_val.IsNull()) {
			throw InvalidInputException("oracle_scan as_of_scn cannot be NULL");
		}
		auto scn = scn_val.GetValue<uint64_t>();
		auto scn_str = std::to_string(scn);
		flashback_clause = StringUtil::Format(" AS OF SCN %s", scn_str.c_str());
	} else if (has_ts) {
		const auto &ts_val = input.named_parameters.at("as_of_timestamp");
		if (ts_val.IsNull()) {
			throw InvalidInputException("oracle_scan as_of_timestamp cannot be NULL");
		}
		auto ts_str = ts_val.GetValue<string>();
		StringUtil::Trim(ts_str);
		if (ts_str.empty()) {
			throw InvalidInputException("oracle_scan as_of_timestamp cannot be empty");
		}
		timestamp_t parsed_ts;
		if (Timestamp::TryConvertTimestamp(ts_str.c_str(), ts_str.size(), parsed_ts, false) !=
		        TimestampCastResult::SUCCESS ||
		    !parsed_ts.IsFinite()) {
			throw InvalidInputException("oracle_scan as_of_timestamp must be a valid finite timestamp: \"%s\"",
			                            ts_str.c_str());
		}
		auto formatted_ts = Timestamp::ToString(parsed_ts);
		auto escaped_ts = StringUtil::Replace(formatted_ts, "'", "''");
		flashback_clause =
		    StringUtil::Format(" AS OF TIMESTAMP TO_TIMESTAMP('%s', 'YYYY-MM-DD HH24:MI:SS.FF')", escaped_ts.c_str());
	}

	auto quoted_schema = KeywordHelper::WriteQuotedAndEscaped(schema_name, '"');
	auto quoted_table = KeywordHelper::WriteQuotedAndEscaped(table_name, '"');
	auto from_sql =
	    StringUtil::Format("%s.%s%s", quoted_schema.c_str(), quoted_table.c_str(), flashback_clause.c_str());
	string query = StringUtil::Format("SELECT * FROM %s", from_sql.c_str());
	vector<string> string_names;
	auto result = OracleBindInternal(context, connection_string, query, return_types, string_names, "oracle_scan");
	names.clear();
	names.reserve(string_names.size());
	for (auto &col_name : string_names) {
		names.emplace_back(col_name);
	}
	auto &bind = result->Cast<OracleBindData>();
	bind.schema_name = schema_name;
	bind.table_name = table_name;
	bind.direct_from_sql = from_sql;
	bind.direct_select_list_sql = StringUtil::Join(bind.converted_select_exprs, ", ");
	bind.base_query = "SELECT " + bind.direct_select_list_sql + " FROM " + bind.direct_from_sql;
	bind.query = bind.base_query;
	return result;
}

unique_ptr<FunctionData> OracleQueryBind(ClientContext &context, TableFunctionBindInput &input,
                                         vector<LogicalType> &return_types, vector<Identifier> &names) {
	if (input.inputs.size() < 2 || input.inputs[0].IsNull() || input.inputs[1].IsNull()) {
		throw InvalidInputException("oracle_query connection and query arguments cannot be NULL");
	}
	auto connection_string = input.inputs[0].GetValue<string>();
	auto query = input.inputs[1].GetValue<string>();
	StringUtil::Trim(connection_string);
	while (!query.empty() && (StringUtil::CharacterIsSpace(query.back()) || query.back() == ';')) {
		query.pop_back();
	}
	StringUtil::Trim(query);
	if (connection_string.empty() || query.empty()) {
		throw InvalidInputException("oracle_query connection and query arguments cannot be empty");
	}

	vector<string> string_names;
	auto result = OracleBindInternal(context, connection_string, query, return_types, string_names, "oracle_query");
	names.clear();
	names.reserve(string_names.size());
	for (auto &col_name : string_names) {
		names.emplace_back(col_name);
	}
	return result;
}

unique_ptr<GlobalTableFunctionState> OracleInitGlobal(ClientContext &context, TableFunctionInitInput &input) {
	auto &bind = input.bind_data->Cast<OracleBindData>();
	auto state = make_uniq<OracleScanState>();

	auto column_mapping = BuildOutputColumnMapping(input.column_ids, input.projection_ids, bind.column_names.size());

	bool cannot_prune_query_columns = bind.direct_from_sql.empty() && HasDuplicateColumnNames(bind.original_names);
	if (cannot_prune_query_columns) {
		state->active_bind_cols.reserve(bind.original_names.size());
		for (idx_t i = 0; i < bind.original_names.size(); i++) {
			state->active_bind_cols.push_back(i);
		}
		state->output_to_active_idx.reserve(column_mapping.size());
		for (auto col_id : column_mapping) {
			state->output_to_active_idx.push_back(col_id < bind.original_names.size() ? col_id
			                                                                          : DConstants::INVALID_INDEX);
		}
	} else {
		state->output_to_active_idx.reserve(column_mapping.size());
		for (auto col_id : column_mapping) {
			if (col_id == DConstants::INVALID_INDEX || col_id >= bind.original_names.size()) {
				state->output_to_active_idx.push_back(DConstants::INVALID_INDEX);
				continue;
			}
			idx_t active_idx = DConstants::INVALID_INDEX;
			for (idx_t i = 0; i < state->active_bind_cols.size(); i++) {
				if (state->active_bind_cols[i] == col_id) {
					active_idx = i;
					break;
				}
			}
			if (active_idx == DConstants::INVALID_INDEX) {
				active_idx = state->active_bind_cols.size();
				state->active_bind_cols.push_back(col_id);
			}
			state->output_to_active_idx.push_back(active_idx);
		}
	}

	if (input.filters && (input.filters->HasFilters() || input.filters->HasMultiColumnFilters())) {
		TryExtractOracleDynamicFilters(bind, *input.filters, input.column_indexes, state->dynamic_where_clauses);
	}

	const idx_t effective_array = OracleEffectiveArraySize(bind.settings);
	if (bind.pushed_limit.IsValid()) {
		const idx_t limit_rows = bind.pushed_limit.GetIndex();
		state->fetch_size = MinValue<idx_t>(effective_array, MaxValue<idx_t>(1, limit_rows));
	} else {
		state->fetch_size = MaxValue<idx_t>(1, effective_array);
	}

	InitializeFallbackFilterExpression(input, *state);
	if (state->active_bind_cols.empty()) {
		state->define_plans.push_back({SQLT_INT, static_cast<ub4>(sizeof(int64_t)), 0, SQLCS_IMPLICIT});
	} else {
		const idx_t active_count = state->active_bind_cols.size();
		state->define_plans.reserve(active_count);
		state->active_col_names.resize(active_count);
		state->active_oracle_types.resize(active_count);

		for (idx_t active_idx = 0; active_idx < active_count; active_idx++) {
			const idx_t bind_col_idx = state->active_bind_cols[active_idx];
			state->active_col_names[active_idx] = bind_col_idx < bind.column_names.size()
			                                          ? bind.column_names[bind_col_idx]
			                                          : ("#" + std::to_string(bind_col_idx));
			state->active_oracle_types[active_idx] =
			    bind_col_idx < bind.oracle_type_names.size()
			        ? bind.oracle_type_names[bind_col_idx]
			        : (bind_col_idx < bind.oci_types.size()
			               ? StringUtil::Format("OCI type %u", static_cast<unsigned>(bind.oci_types[bind_col_idx]))
			               : "unknown OCI type");

			const LogicalType &target_type =
			    bind_col_idx < bind.original_types.size() ? bind.original_types[bind_col_idx] : LogicalType::VARCHAR;
			const ub2 oracle_oci_type = bind_col_idx < bind.oci_types.size() ? bind.oci_types[bind_col_idx] : 0;
			const ub4 fallback_size = (bind_col_idx < bind.oci_sizes.size() && bind.oci_sizes[bind_col_idx] > 0)
			                              ? MinValue<ub4>(bind.oci_sizes[bind_col_idx], NumericLimits<ub2>::Maximum())
			                              : 4000;
			const ub1 charset_form =
			    bind_col_idx < bind.charset_forms.size() ? bind.charset_forms[bind_col_idx] : SQLCS_IMPLICIT;
			state->define_plans.push_back(ChooseScanDefinePlan(
			    target_type, oracle_oci_type, state->active_oracle_types[active_idx], fallback_size, charset_form));
		}
	}

	OracleDebugRecordSettings(bind.settings);

	auto splits = TryPlanParallelSplits(bind);
	if (splits.size() >= 2) {
		const idx_t max_workers =
		    MinValue<idx_t>(OracleEffectiveConnectionLimit(bind.settings), PARALLEL_SCAN_MAX_WORKERS);
		state->parallel_splits = std::move(splits);
		state->max_threads = MinValue<idx_t>(max_workers, state->parallel_splits.size());
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] InitGlobal: planned %zu parallel splits (max_threads=%zu)\n",
			        state->parallel_splits.size(), static_cast<size_t>(state->max_threads));
		}
		return state;
	}

	state->max_threads = 1;
	if (state->fallback_filter_expr) {
		state->fallback_filter_executor = make_uniq<ExpressionExecutor>(context, *state->fallback_filter_expr);
		state->fallback_filter_sel.Initialize(STANDARD_VECTOR_SIZE);
	}
	const auto executed_query = BuildOracleScanQuery(bind, state->active_bind_cols, state->dynamic_where_clauses);
	state->single_stream = make_uniq<OracleScanStreamState>();
	PrepareScanStream(*state->single_stream, bind, *state, executed_query, /*reuse_existing_connection=*/false);
	return state;
}

unique_ptr<LocalTableFunctionState> OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &,
                                                    GlobalTableFunctionState *global_state) {
	auto lstate = make_uniq<OracleScanLocalState>();
	if (!global_state) {
		return lstate;
	}
	const auto &gstate = global_state->Cast<OracleScanState>();
	if (gstate.IsParallel() && gstate.fallback_filter_expr) {
		lstate->fallback_filter_expr = gstate.fallback_filter_expr->Copy();
		lstate->fallback_filter_executor = make_uniq<ExpressionExecutor>(context.client, *lstate->fallback_filter_expr);
		lstate->fallback_filter_sel.Initialize(STANDARD_VECTOR_SIZE);
	}
	return lstate;
}

void OracleQueryFunction(ClientContext &context, TableFunctionInput &data, DataChunk &output) {
	auto &bind_data = data.bind_data->Cast<OracleBindData>();
	auto &gstate = data.global_state->Cast<OracleScanState>();

	if (!gstate.IsParallel()) {
		if (!gstate.single_stream || gstate.single_stream->finished) {
			output.SetChildCardinality(0);
			return;
		}
		while (true) {
			FetchNextChunkFromStream(context, bind_data, gstate, *gstate.single_stream, output);
			if (output.size() == 0) {
				if (gstate.single_stream->finished) {
					output.SetChildCardinality(0);
					return;
				}
				output.Reset();
				continue;
			}
			if (!gstate.fallback_filter_executor) {
				return;
			}
			const idx_t selected_count =
			    gstate.fallback_filter_executor->SelectExpression(output, gstate.fallback_filter_sel);
			if (selected_count > 0) {
				output.Slice(gstate.fallback_filter_sel, selected_count);
				return;
			}
			if (gstate.single_stream->finished) {
				output.SetChildCardinality(0);
				return;
			}
			output.Reset();
		}
	}

	if (!data.local_state) {
		throw InternalException("Oracle parallel scan requires OracleScanLocalState");
	}
	auto &lstate = data.local_state->Cast<OracleScanLocalState>();

	while (true) {
		if (!lstate.stream || lstate.stream->finished) {
			const idx_t split_idx = gstate.next_split_idx.fetch_add(1, std::memory_order_acq_rel);
			if (split_idx >= gstate.parallel_splits.size()) {
				lstate.stream.reset();
				output.SetChildCardinality(0);
				return;
			}
			if (!lstate.stream) {
				lstate.stream = make_uniq<OracleScanStreamState>();
			}
			const auto &split = gstate.parallel_splits[split_idx];
			vector<string> split_where = gstate.dynamic_where_clauses;
			if (!split.extra_where.empty()) {
				split_where.push_back(split.extra_where);
			}
			const auto split_sql =
			    BuildOracleScanQuery(bind_data, gstate.active_bind_cols, split_where, split.from_sql);
			PrepareScanStream(*lstate.stream, bind_data, gstate, split_sql, /*reuse_existing_connection=*/true,
			                  OCI_STRLS_CACHE_DELETE);
		}

		FetchNextChunkFromStream(context, bind_data, gstate, *lstate.stream, output);
		if (output.size() == 0) {
			output.Reset();
			continue;
		}
		if (!lstate.fallback_filter_executor) {
			return;
		}
		const idx_t selected_count =
		    lstate.fallback_filter_executor->SelectExpression(output, lstate.fallback_filter_sel);
		if (selected_count > 0) {
			output.Slice(lstate.fallback_filter_sel, selected_count);
			return;
		}
		output.Reset();
	}
}

} // namespace duckdb
