#include "oracle_connection.hpp"
#include "oracle_type_registry.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"

namespace duckdb {

namespace {

constexpr ub4 METADATA_FETCH_ROWS = 256;

ub4 ComputeMetadataBufferSize(ub2 data_type, ub2 data_size, ub2 char_len) {
	switch (data_type) {
	case SQLT_CLOB:
	case SQLT_BLOB:
	case SQLT_LNG:
	case SQLT_LBI:
	case SQLT_LVC:
	case SQLT_JSON:
	case SQLT_VEC:
		return NumericLimits<ub2>::Maximum();
	case SQLT_CHR:
	case SQLT_AFC:
	case SQLT_VCS:
	case SQLT_AVC:
		return ComputeOracleFetchBufferSize(OracleTypeCategory::STANDARD, false, data_size, char_len);
	case SQLT_NUM:
	case SQLT_VNU:
	case SQLT_INT:
	case SQLT_UIN:
	case SQLT_FLT:
	case SQLT_BFLOAT:
	case SQLT_BDOUBLE:
	case SQLT_IBFLOAT:
	case SQLT_IBDOUBLE:
	case SQLT_DAT:
	case SQLT_ODT:
	case SQLT_TIMESTAMP:
	case SQLT_TIMESTAMP_TZ:
	case SQLT_TIMESTAMP_LTZ:
	case SQLT_INTERVAL_YM:
	case SQLT_INTERVAL_DS:
		return ComputeOracleFetchBufferSize(OracleTypeCategory::NUMERIC, false, data_size, 0);
	case SQLT_BIN:
		return static_cast<ub4>(MinValue<idx_t>(MaxValue<idx_t>(static_cast<idx_t>(data_size) * 2, 64),
		                                        static_cast<idx_t>(NumericLimits<ub2>::Maximum())));
	default:
		return ComputeOracleFetchBufferSize(OracleTypeCategory::STANDARD, false, data_size, 0);
	}
}

} // namespace

OracleConnection::OracleConnection() {
}

OracleConnection::~OracleConnection() {
	// Handle destructor releases connection back to pool automatically
}

void OracleConnection::Connect(const std::string &connection_string, const std::string &wallet_path,
                               const OracleSettings &settings) {
	if (conn_handle) {
		return;
	}
	conn_handle = OracleConnectionManager::Instance().Acquire(connection_string, wallet_path, settings);
	call_timeout_ms = OracleEffectiveCallTimeoutMs(settings);
}

OracleResult OracleConnection::Query(const std::string &query, ub4 release_mode) {
	if (!conn_handle) {
		throw IOException("OracleConnection::Query called before Connect");
	}
	return QueryWithStringBinds(query, {}, release_mode);
}

OracleResult OracleConnection::QueryWithStringBinds(const std::string &query,
                                                    const std::vector<std::string> &bind_values, ub4 release_mode) {
	if (!conn_handle) {
		throw IOException("OracleConnection::QueryWithStringBinds called before Connect");
	}

	auto ctx = conn_handle->Get();
	auto stmthp = PrepareOCIStatement(ctx->svchp, ctx->errhp, query, "OCIStmtPrepare2", release_mode);

	ub4 timeout_ms = static_cast<ub4>(call_timeout_ms);
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(stmthp.get(), OCI_HTYPE_STMT, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx->errhp), ctx->errhp,
	    "OCIAttrSet OCI_ATTR_CALL_TIMEOUT");

	ub4 prefetch_rows = 256;
	CheckOCIError(OCIAttrSet(stmthp.get(), OCI_HTYPE_STMT, &prefetch_rows, 0, OCI_ATTR_PREFETCH_ROWS, ctx->errhp),
	              ctx->errhp, "OCIAttrSet OCI_ATTR_PREFETCH_ROWS");

	ub4 prefetch_memory = 0;
	CheckOCIError(OCIAttrSet(stmthp.get(), OCI_HTYPE_STMT, &prefetch_memory, 0, OCI_ATTR_PREFETCH_MEMORY, ctx->errhp),
	              ctx->errhp, "OCIAttrSet OCI_ATTR_PREFETCH_MEMORY");

	std::vector<OCIBind *> bind_handles(bind_values.size(), nullptr);
	std::vector<sb2> bind_indicators(bind_values.size(), 0);
	std::vector<std::vector<char>> bind_storage(bind_values.size());
	for (idx_t i = 0; i < bind_values.size(); i++) {
		const auto &bind_value = bind_values[i];
		bind_indicators[i] = bind_value.empty() ? static_cast<sb2>(-1) : static_cast<sb2>(0);
		bind_storage[i].assign(bind_value.begin(), bind_value.end());
		bind_storage[i].push_back('\0');
		sb4 bind_len = bind_value.empty() ? static_cast<sb4>(1) : static_cast<sb4>(bind_value.size());
		CheckOCIError(OCIBindByPos(stmthp.get(), &bind_handles[i], ctx->errhp, static_cast<ub4>(i + 1),
		                           bind_storage[i].data(), bind_len, SQLT_CHR, &bind_indicators[i], nullptr, nullptr, 0,
		                           nullptr, OCI_DEFAULT),
		              ctx->errhp, "OCIBindByPos metadata string bind " + std::to_string(i + 1));
	}

	CheckOCIError(OCIStmtExecute(ctx->svchp, stmthp.get(), ctx->errhp, 0, 0, nullptr, nullptr, OCI_DEFAULT), ctx->errhp,
	              "OCIStmtExecute fetch");

	ub4 param_count = 0;
	CheckOCIError(OCIAttrGet(stmthp.get(), OCI_HTYPE_STMT, &param_count, nullptr, OCI_ATTR_PARAM_COUNT, ctx->errhp),
	              ctx->errhp, "OCI_ATTR_PARAM_COUNT");

	OracleResult result;
	result.columns.reserve(param_count);
	std::vector<std::vector<char>> buffers(param_count);
	std::vector<ub4> col_buf_sizes(param_count, 0);
	std::vector<std::vector<ub2>> lengths(param_count);
	std::vector<std::vector<sb2>> indicators(param_count);
	std::vector<OCIDefine *> defines(param_count, nullptr);

	for (ub4 i = 1; i <= param_count; i++) {
		OCIParam *param_raw = nullptr;
		CheckOCIError(OCIParamGet(stmthp.get(), OCI_HTYPE_STMT, ctx->errhp, reinterpret_cast<dvoid **>(&param_raw), i),
		              ctx->errhp, "OCIParamGet");
		OCIDescriptorPtr<OCIParam> param(param_raw, OCIDescriptorFreeDeleter {OCI_DTYPE_PARAM});

		OraText *col_name = nullptr;
		ub4 col_name_len = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, reinterpret_cast<dvoid *>(&col_name), &col_name_len,
		                         OCI_ATTR_NAME, ctx->errhp),
		              ctx->errhp, "OCI_ATTR_NAME");
		result.columns.emplace_back(col_name ? reinterpret_cast<const char *>(col_name) : "", col_name_len);

		ub2 data_type = 0;
		ub2 data_size = 0;
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &data_type, nullptr, OCI_ATTR_DATA_TYPE, ctx->errhp),
		              ctx->errhp, "OCI_ATTR_DATA_TYPE");
		CheckOCIError(OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &data_size, nullptr, OCI_ATTR_DATA_SIZE, ctx->errhp),
		              ctx->errhp, "OCI_ATTR_DATA_SIZE");

		ub2 char_len = 0;
		if (OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &char_len, nullptr, OCI_ATTR_CHAR_SIZE, ctx->errhp) !=
		    OCI_SUCCESS) {
			char_len = 0;
		}
		ub1 charset_form = SQLCS_IMPLICIT;
		ub1 raw_charset_form = 0;
		if (OCIAttrGet(param.get(), OCI_DTYPE_PARAM, &raw_charset_form, nullptr, OCI_ATTR_CHARSET_FORM, ctx->errhp) ==
		        OCI_SUCCESS &&
		    raw_charset_form == SQLCS_NCHAR) {
			charset_form = SQLCS_NCHAR;
		}

		ub4 buf_size = ComputeMetadataBufferSize(data_type, data_size, char_len);
		auto col_idx = i - 1;
		col_buf_sizes[col_idx] = buf_size;
		buffers[col_idx].resize(static_cast<size_t>(buf_size) * METADATA_FETCH_ROWS);
		indicators[col_idx].assign(METADATA_FETCH_ROWS, 0);
		lengths[col_idx].assign(METADATA_FETCH_ROWS, 0);

		CheckOCIError(OCIDefineByPos(stmthp.get(), &defines[col_idx], ctx->errhp, i, buffers[col_idx].data(),
		                             static_cast<sb4>(buf_size), SQLT_CHR, indicators[col_idx].data(),
		                             lengths[col_idx].data(), nullptr, OCI_DEFAULT),
		              ctx->errhp, "OCIDefineByPos");

		if (charset_form == SQLCS_NCHAR) {
			ub1 define_csform = SQLCS_NCHAR;
			CheckOCIError(
			    OCIAttrSet(defines[col_idx], OCI_HTYPE_DEFINE, &define_csform, 0, OCI_ATTR_CHARSET_FORM, ctx->errhp),
			    ctx->errhp, "OCIAttrSet define OCI_ATTR_CHARSET_FORM");
			ub2 define_csid = OCI_CHARSET_AL32UTF8;
			CheckOCIError(
			    OCIAttrSet(defines[col_idx], OCI_HTYPE_DEFINE, &define_csid, 0, OCI_ATTR_CHARSET_ID, ctx->errhp),
			    ctx->errhp, "OCIAttrSet define OCI_ATTR_CHARSET_ID");
		}

		CheckOCIError(OCIDefineArrayOfStruct(defines[col_idx], ctx->errhp, buf_size, static_cast<ub4>(sizeof(sb2)),
		                                     static_cast<ub4>(sizeof(ub2)), 0),
		              ctx->errhp, "OCIDefineArrayOfStruct");
	}

	while (true) {
		auto status = OCIStmtFetch2(stmthp.get(), ctx->errhp, METADATA_FETCH_ROWS, OCI_FETCH_NEXT, 0, OCI_DEFAULT);
		if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO && status != OCI_NO_DATA) {
			CheckOCIError(status, ctx->errhp, "OCIStmtFetch2");
		}

		ub4 rows_fetched = 0;
		CheckOCIError(
		    OCIAttrGet(stmthp.get(), OCI_HTYPE_STMT, &rows_fetched, nullptr, OCI_ATTR_ROWS_FETCHED, ctx->errhp),
		    ctx->errhp, "OCI_ATTR_ROWS_FETCHED");

		for (ub4 r = 0; r < rows_fetched; r++) {
			std::vector<std::string> row;
			row.reserve(param_count);
			for (ub4 i = 0; i < param_count; i++) {
				const auto ind = indicators[i][r];
				if (ind == -1) {
					row.emplace_back();
				} else if (ind == -2 || ind > 0) {
					throw IOException("Oracle metadata query column '%s' exceeded fetch buffer size (%u bytes)",
					                  result.columns[i], static_cast<unsigned>(col_buf_sizes[i]));
				} else {
					const auto *cell_ptr = buffers[i].data() + (static_cast<size_t>(r) * col_buf_sizes[i]);
					row.emplace_back(cell_ptr, lengths[i][r]);
				}
			}
			result.rows.push_back(std::move(row));
		}

		if (status == OCI_SUCCESS_WITH_INFO && OCIErrorCodeMatches(ctx->errhp, 1406)) {
			throw IOException("Oracle metadata query column value was truncated (ORA-01406)");
		}
		if (status == OCI_NO_DATA) {
			break;
		}
	}

	return result;
}

} // namespace duckdb
