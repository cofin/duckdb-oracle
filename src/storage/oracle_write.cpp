#include "oracle_write.hpp"
#include "oracle_connection.hpp"
#include "oracle_connection_manager.hpp"
#include "oracle_debug_stats.hpp"
#include "oracle_type_conversion.hpp"
#include "oracle_type_registry.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/date.hpp"
#include "duckdb/common/types/decimal.hpp"
#include "duckdb/common/types/hugeint.hpp"
#include "duckdb/common/types/time.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include "duckdb/common/types/uhugeint.hpp"
#include "duckdb/common/types/uuid.hpp"
#include "duckdb/common/vector/array_vector.hpp"
#include "duckdb/common/vector/list_vector.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "fmt/format.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <unordered_map>

namespace duckdb {

namespace {

bool IsAlreadyUppercase(const string &value) {
	return !value.empty() && StringUtil::Upper(value) == value;
}

bool TryResolveWriteMetadataFromCache(OracleWriteBindData &data) {
	if (data.cached_column_metadata.empty() || data.column_names.empty() ||
	    data.column_names.size() != data.column_types.size()) {
		return false;
	}

	std::unordered_map<string, const OracleColumnMetadata *> exact_map;
	std::unordered_map<string, const OracleColumnMetadata *> upper_map;
	exact_map.reserve(data.cached_column_metadata.size());
	upper_map.reserve(data.cached_column_metadata.size());

	for (const auto &meta : data.cached_column_metadata) {
		exact_map[meta.column_name] = &meta;
		auto col_upper = StringUtil::Upper(meta.column_name);
		auto it = upper_map.find(col_upper);
		if (it == upper_map.end()) {
			upper_map.emplace(std::move(col_upper), &meta);
		} else {
			it->second = nullptr;
		}
	}

	vector<const OracleColumnMetadata *> resolved(data.column_names.size(), nullptr);
	for (idx_t i = 0; i < data.column_names.size(); i++) {
		const auto &requested_name = data.column_names[i];
		auto exact_it = exact_map.find(requested_name);
		if (exact_it != exact_map.end()) {
			resolved[i] = exact_it->second;
			continue;
		}
		auto upper_it = upper_map.find(StringUtil::Upper(requested_name));
		if (upper_it == upper_map.end()) {
			return false;
		}
		if (upper_it->second == nullptr) {
			throw BinderException("Ambiguous Oracle write target column name \"%s\" after case folding",
			                      requested_name);
		}
		resolved[i] = upper_it->second;
	}

	if (!resolved[0]->schema_name.empty()) {
		data.schema_name = resolved[0]->schema_name;
	}
	if (!resolved[0]->table_name.empty()) {
		data.object_name = resolved[0]->table_name;
	}

	for (idx_t i = 0; i < resolved.size(); i++) {
		const auto &cached = *resolved[i];
		auto decision = OracleTypeRegistry::ResolveWrite(cached.decision, data.column_types[i]);
		OracleTypeMetadata meta_for_err;
		meta_for_err.schema_name = !cached.schema_name.empty() ? cached.schema_name : data.schema_name;
		meta_for_err.table_name = !cached.table_name.empty() ? cached.table_name : data.object_name;
		meta_for_err.column_name = cached.column_name;
		meta_for_err.oracle_data_type = cached.oracle_data_type;
		OracleTypeRegistry::ValidateSupported(decision, meta_for_err);

		data.column_names[i] = cached.column_name;
		data.oracle_types[i] = !cached.oracle_data_type.empty() ? cached.oracle_data_type : decision.normalized_type;
		data.bind_types[i] = decision.write_bind_type;
		data.charset_forms[i] = decision.charset_form;
	}
	return true;
}

void ResolveOracleWriteTargetMetadata(OracleWriteBindData &data) {
	if (data.connection_string.empty()) {
		return;
	}

	OracleConnection temp_conn;
	temp_conn.Connect(data.connection_string, data.wallet_path, data.settings);

	string query;
	vector<string> bind_values;
	if (data.schema_name.empty()) {
		if (IsAlreadyUppercase(data.object_name)) {
			query = "SELECT owner, table_name, column_name, data_type, data_type_owner, data_precision, data_scale, "
			        "data_length, char_used, char_length FROM all_tab_columns "
			        "WHERE owner = SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA') "
			        "AND table_name = :1 "
			        "ORDER BY column_id";
			bind_values.push_back(data.object_name);
		} else {
			query = "SELECT owner, table_name, column_name, data_type, data_type_owner, data_precision, data_scale, "
			        "data_length, char_used, char_length FROM all_tab_columns "
			        "WHERE owner = SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA') "
			        "AND (table_name = :1 OR table_name = UPPER(:2)) "
			        "ORDER BY CASE WHEN table_name = :3 THEN 0 WHEN table_name = UPPER(:4) THEN 1 ELSE 2 END, "
			        "table_name, column_id";
			bind_values.push_back(data.object_name);
			bind_values.push_back(data.object_name);
			bind_values.push_back(data.object_name);
			bind_values.push_back(data.object_name);
		}
	} else {
		const bool schema_upper = IsAlreadyUppercase(data.schema_name);
		const bool table_upper = IsAlreadyUppercase(data.object_name);
		if (schema_upper && table_upper) {
			query = "SELECT owner, table_name, column_name, data_type, data_type_owner, data_precision, data_scale, "
			        "data_length, char_used, char_length FROM all_tab_columns "
			        "WHERE owner = :1 AND table_name = :2 "
			        "ORDER BY column_id";
			bind_values.push_back(data.schema_name);
			bind_values.push_back(data.object_name);
		} else {
			query = "SELECT owner, table_name, column_name, data_type, data_type_owner, data_precision, data_scale, "
			        "data_length, char_used, char_length FROM all_tab_columns WHERE ";
			auto add_bind = [&](const string &val) {
				bind_values.push_back(val);
				return ":" + std::to_string(bind_values.size());
			};
			if (schema_upper) {
				const auto p1 = add_bind(data.schema_name);
				query += "owner = " + p1;
			} else {
				const auto p1 = add_bind(data.schema_name);
				const auto p2 = add_bind(data.schema_name);
				query += "(owner = " + p1 + " OR owner = UPPER(" + p2 + "))";
			}
			query += " AND ";
			if (table_upper) {
				const auto p1 = add_bind(data.object_name);
				query += "table_name = " + p1;
			} else {
				const auto p1 = add_bind(data.object_name);
				const auto p2 = add_bind(data.object_name);
				query += "(table_name = " + p1 + " OR table_name = UPPER(" + p2 + "))";
			}
			query += " ORDER BY ";
			if (!schema_upper) {
				const auto p1 = add_bind(data.schema_name);
				const auto p2 = add_bind(data.schema_name);
				query += "CASE WHEN owner = " + p1 + " THEN 0 WHEN owner = UPPER(" + p2 + ") THEN 1 ELSE 2 END, ";
			}
			if (!table_upper) {
				const auto p1 = add_bind(data.object_name);
				const auto p2 = add_bind(data.object_name);
				query +=
				    "CASE WHEN table_name = " + p1 + " THEN 0 WHEN table_name = UPPER(" + p2 + ") THEN 1 ELSE 2 END, ";
			}
			query += "owner, table_name, column_id";
		}
	}

	auto query_res = temp_conn.QueryWithStringBinds(query, bind_values);
	if (query_res.rows.empty()) {
		return;
	}

	const string best_owner = query_res.rows[0][0];
	const string best_table_name = query_res.rows[0][1];

	bool has_vector = false;
	for (auto &row : query_res.rows) {
		if (row.size() >= 4 && row[0] == best_owner && row[1] == best_table_name) {
			auto upper_dt = StringUtil::Upper(row[3]);
			if (upper_dt == "VECTOR" || StringUtil::StartsWith(upper_dt, "VECTOR(")) {
				has_vector = true;
				break;
			}
		}
	}

	std::unordered_map<string, string> vec_type_map;
	if (has_vector) {
		try {
			auto vec_res =
			    temp_conn.QueryWithStringBinds("SELECT column_name, vector_dimension_count, vector_data_format "
			                                   "FROM all_vec_columns "
			                                   "WHERE owner = :1 AND table_name = :2",
			                                   {best_owner, best_table_name});
			for (auto &vrow : vec_res.rows) {
				if (vrow.size() < 3 || vrow[0].empty()) {
					continue;
				}
				auto col_upper = StringUtil::Upper(vrow[0]);
				auto dim_str = vrow[1];
				StringUtil::Trim(dim_str);
				auto fmt_str = StringUtil::Upper(vrow[2]);
				StringUtil::Trim(fmt_str);
				if (!dim_str.empty() || !fmt_str.empty()) {
					vec_type_map[col_upper] =
					    StringUtil::Format("VECTOR(%s, %s)", dim_str.empty() ? "*" : dim_str.c_str(),
					                       fmt_str.empty() ? "*" : fmt_str.c_str());
				}
			}
		} catch (...) {
		}
	}

	std::unordered_map<string, OracleTypeMetadata> col_type_map;
	std::unordered_map<string, string> col_name_map;

	for (auto &row : query_res.rows) {
		if (row.size() < 10) {
			continue;
		}
		const string &owner = row[0];
		const string &table = row[1];
		const string &col = row[2];
		if (owner != best_owner || table != best_table_name) {
			continue;
		}
		auto col_upper = StringUtil::Upper(col);
		string data_type = row[3];
		if (StringUtil::Upper(data_type) == "VECTOR") {
			auto vec_it = vec_type_map.find(col_upper);
			if (vec_it != vec_type_map.end()) {
				data_type = vec_it->second;
			}
		}

		idx_t precision = 0;
		bool has_precision = TryParseOracleMetadataIndex(row[5], precision) && precision > 0;
		int32_t scale = 0;
		bool has_scale = TryParseOracleMetadataInt(row[6], scale);
		idx_t data_length = 0;
		TryParseOracleMetadataIndex(row[7], data_length);
		idx_t char_length = 0;
		TryParseOracleMetadataIndex(row[9], char_length);

		OracleTypeMetadata metadata;
		metadata.schema_name = owner;
		metadata.table_name = table;
		metadata.column_name = col;
		metadata.oracle_data_type = data_type;
		metadata.type_owner = row[4];
		metadata.precision = precision;
		metadata.has_precision = has_precision;
		metadata.scale = scale;
		metadata.has_scale = has_scale;
		metadata.data_length = data_length;
		metadata.char_used = row[8] == "C";
		metadata.char_length = char_length;
		col_type_map[col] = metadata;
		if (!col_name_map.count(col_upper)) {
			col_name_map[col_upper] = col;
		} else {
			col_name_map[col_upper] = "";
		}
	}

	data.object_name = best_table_name;
	data.schema_name = best_owner;

	for (idx_t i = 0; i < data.column_names.size(); i++) {
		auto col_upper = StringUtil::Upper(data.column_names[i]);
		string actual_name;
		if (col_type_map.count(data.column_names[i])) {
			actual_name = data.column_names[i];
		} else if (col_name_map.count(col_upper)) {
			if (col_name_map[col_upper].empty()) {
				throw BinderException("Ambiguous Oracle write target column name \"%s\" after case folding",
				                      data.column_names[i]);
			}
			actual_name = col_name_map[col_upper];
		}

		if (!actual_name.empty()) {
			data.column_names[i] = actual_name;
			if (col_type_map.count(actual_name)) {
				const auto &type_metadata = col_type_map[actual_name];
				auto decision = OracleTypeRegistry::ResolveWrite(type_metadata, data.column_types[i], data.settings);
				OracleTypeRegistry::ValidateSupported(decision, type_metadata);
				data.oracle_types[i] = decision.normalized_type;
				data.bind_types[i] = decision.write_bind_type;
				data.charset_forms[i] = decision.charset_form;
			}
		}
	}
}

bool IsOracleVectorType(const string &oracle_type) {
	auto type = StringUtil::Upper(oracle_type);
	StringUtil::Trim(type);
	return type == "VECTOR" || StringUtil::StartsWith(type, "VECTOR(");
}

idx_t ParseOracleVectorDimension(const string &oracle_type) {
	auto type = StringUtil::Upper(oracle_type);
	auto open = type.find('(');
	auto close = type.find(')', open == string::npos ? 0 : open);
	if (open == string::npos || close == string::npos || close <= open + 1) {
		return 0;
	}
	auto args = StringUtil::Split(type.substr(open + 1, close - open - 1), ',');
	if (args.empty()) {
		return 0;
	}
	auto dimension = args[0];
	StringUtil::Trim(dimension);
	if (dimension.empty() || dimension == "*") {
		return 0;
	}
	idx_t parsed_dim = 0;
	if (!TryParseOracleMetadataIndex(dimension, parsed_dim)) {
		return 0;
	}
	return parsed_dim;
}

void BuildOracleWriteColumnPlans(OracleWriteBindData &data) {
	const idx_t col_count = data.column_types.size();
	data.column_plans.clear();
	data.column_plans.resize(col_count);

	for (idx_t i = 0; i < col_count; i++) {
		auto &plan = data.column_plans[i];
		plan.bind_type = i < data.bind_types.size() ? data.bind_types[i] : SQLT_CHR;
		plan.charset_form = i < data.charset_forms.size() ? data.charset_forms[i] : SQLCS_IMPLICIT;
		const string &oracle_type = i < data.oracle_types.size() ? data.oracle_types[i] : "";
		const auto col_type = data.column_types[i].id();

		if (plan.bind_type == SQLT_INT) {
			plan.kind = OracleWriteColumnKind::INT64_BINARY;
		} else if (plan.bind_type == SQLT_BDOUBLE) {
			plan.kind = OracleWriteColumnKind::DOUBLE_BINARY;
		} else if (plan.bind_type == SQLT_ODT) {
			plan.kind = OracleWriteColumnKind::DATE_BINARY;
		} else if (plan.bind_type == SQLT_TIMESTAMP) {
			plan.kind = OracleWriteColumnKind::DATETIME_BINARY;
			plan.datetime_dtype = OCI_DTYPE_TIMESTAMP;
		} else if (plan.bind_type == SQLT_TIMESTAMP_TZ) {
			plan.kind = OracleWriteColumnKind::DATETIME_BINARY;
			plan.datetime_dtype = OCI_DTYPE_TIMESTAMP_TZ;
		} else if (plan.bind_type == SQLT_TIMESTAMP_LTZ) {
			plan.kind = OracleWriteColumnKind::DATETIME_BINARY;
			plan.datetime_dtype = OCI_DTYPE_TIMESTAMP_LTZ;
		} else if (IsOracleVectorType(oracle_type)) {
			plan.kind = OracleWriteColumnKind::VECTOR_TEXT;
			plan.is_vector = true;
			auto upper_type = StringUtil::Upper(oracle_type);
			plan.vector_is_float64 = StringUtil::Contains(upper_type, "FLOAT64");
			plan.vector_expected_dim = ParseOracleVectorDimension(oracle_type);
			plan.vector_unsupported_format =
			    StringUtil::Contains(upper_type, "INT8") || StringUtil::Contains(upper_type, "BINARY");
		} else if (col_type == LogicalTypeId::VARCHAR || col_type == LogicalTypeId::BLOB) {
			plan.kind = OracleWriteColumnKind::DIRECT_STRING_BYTES;
		} else if (col_type == LogicalTypeId::FLOAT || col_type == LogicalTypeId::DOUBLE) {
			plan.kind = OracleWriteColumnKind::FLOAT_DECIMAL_TEXT;
		} else if (col_type == LogicalTypeId::DECIMAL) {
			plan.kind = OracleWriteColumnKind::DECIMAL_TEXT;
		} else {
			plan.kind = OracleWriteColumnKind::GENERIC_TEXT;
		}
	}
}

string OracleWritePlaceholderSQL(const string &oracle_type, ub2 bind_type, idx_t param_index) {
	string placeholder = ":" + std::to_string(param_index);
	if (bind_type == SQLT_ODT || bind_type == SQLT_TIMESTAMP || bind_type == SQLT_TIMESTAMP_TZ ||
	    bind_type == SQLT_TIMESTAMP_LTZ) {
		return placeholder;
	}

	auto type = StringUtil::Upper(oracle_type);
	if (type == "DATE") {
		return "TO_DATE(" + placeholder + ", 'YYYY-MM-DD HH24:MI:SS')";
	}
	if (type.find("TIMESTAMP") != string::npos) {
		return "TO_TIMESTAMP(" + placeholder + ", 'YYYY-MM-DD HH24:MI:SS.FF')";
	}
	if (type == "SDO_GEOMETRY" || type == "MDSYS.SDO_GEOMETRY") {
		return "SDO_UTIL.FROM_WKTGEOMETRY(" + placeholder + ")";
	}
	return placeholder;
}

size_t OracleWriteInitialBufferSize(ub2 bind_type) {
	if (bind_type == SQLT_INT || bind_type == SQLT_BDOUBLE) {
		return 8;
	}
	if (bind_type == SQLT_ODT) {
		return sizeof(OCIDate);
	}
	if (bind_type == SQLT_TIMESTAMP || bind_type == SQLT_TIMESTAMP_TZ || bind_type == SQLT_TIMESTAMP_LTZ) {
		return sizeof(OCIDateTime *);
	}
	return 64;
}

string OracleVectorErrorPrefix(const string &column_name, const string &oracle_type) {
	auto column = column_name.empty() ? "<unknown>" : column_name;
	auto type = oracle_type.empty() ? "VECTOR" : oracle_type;
	return StringUtil::Format("Invalid Oracle VECTOR value for column \"%s\" (target %s)", column.c_str(),
	                          type.c_str());
}

string NormalizeOracleVectorString(const string &input, const OracleWriteColumnPlan &plan, const string &column_name,
                                   const string &oracle_type) {
	if (plan.vector_unsupported_format) {
		throw InvalidInputException("%s: VECTOR INT8 and BINARY target formats are not supported yet",
		                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
	}
	auto element_type = plan.vector_is_float64 ? LogicalType::DOUBLE : LogicalType::FLOAT;
	vector<Value> element_values;
	try {
		ParseOracleVectorElements(input, element_type, plan.vector_expected_dim, element_values);
	} catch (const std::exception &ex) {
		throw InvalidInputException("%s: %s. Value: \"%s\"", OracleVectorErrorPrefix(column_name, oracle_type).c_str(),
		                            ex.what(), input.c_str());
	}
	duckdb_fmt::memory_buffer buf;
	buf.push_back('[');
	for (idx_t i = 0; i < element_values.size(); i++) {
		if (i > 0) {
			buf.push_back(',');
			buf.push_back(' ');
		}
		duckdb_fmt::format_to(std::back_inserter(buf), "{}", element_values[i].GetValue<double>());
	}
	buf.push_back(']');
	return duckdb_fmt::to_string(buf);
}

string BuildOracleWriteInsertSQL(const OracleWriteBindData &data) {
	string sql = "INSERT INTO ";
	if (!data.schema_name.empty()) {
		sql += KeywordHelper::WriteQuotedAndEscaped(data.schema_name, '"') + ".";
	}
	sql += KeywordHelper::WriteQuotedAndEscaped(data.object_name, '"') + " (";

	for (idx_t i = 0; i < data.column_names.size(); i++) {
		if (i > 0) {
			sql += ", ";
		}
		sql += KeywordHelper::WriteQuotedAndEscaped(data.column_names[i], '"');
	}
	sql += ") VALUES (";
	for (idx_t i = 0; i < data.column_names.size(); i++) {
		if (i > 0) {
			sql += ", ";
		}

		sql += OracleWritePlaceholderSQL(data.oracle_types[i], data.bind_types[i], i + 1);
	}
	sql += ")";
	return sql;
}

void AppendFormattedTextRow(OracleFormattedColumn &out, idx_t row_idx, const char *data, size_t len,
                            const string &column_name) {
	if (len > NumericLimits<ub2>::Maximum()) {
		auto len_str = std::to_string(len);
		throw InvalidInputException("Oracle write value for column '%s' exceeds maximum OCI bind "
		                            "length of 65535 bytes (%s bytes)",
		                            column_name.c_str(), len_str.c_str());
	}
	out.indicators[row_idx] = 0;
	out.byte_offsets[row_idx] = static_cast<uint32_t>(out.bytes.size());
	out.lengths[row_idx] = static_cast<ub2>(len);
	if (len > 0) {
		out.bytes.insert(out.bytes.end(), data, data + len);
	}
	if (len > out.max_len) {
		out.max_len = len;
	}
}

void SetFormattedTextNull(OracleFormattedColumn &out, idx_t row_idx) {
	out.indicators[row_idx] = -1;
	out.byte_offsets[row_idx] = 0;
	out.lengths[row_idx] = 0;
}

template <class T>
void FormatInt64BinaryColumn(const UnifiedVectorFormat &format, idx_t count, OracleFormattedColumn &out) {
	const auto *data = UnifiedVectorFormat::GetData<T>(format);
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = format.sel->get_index(i);
		if (!format.validity.RowIsValid(sel_idx)) {
			out.indicators[i] = -1;
		} else {
			out.indicators[i] = 0;
			out.int_values[i] = static_cast<int64_t>(data[sel_idx]);
		}
	}
}

template <class T>
void FormatDoubleBinaryColumn(const UnifiedVectorFormat &format, idx_t count, OracleFormattedColumn &out) {
	const auto *data = UnifiedVectorFormat::GetData<T>(format);
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = format.sel->get_index(i);
		if (!format.validity.RowIsValid(sel_idx)) {
			out.indicators[i] = -1;
		} else {
			out.indicators[i] = 0;
			out.double_values[i] = static_cast<double>(data[sel_idx]);
		}
	}
}

void ConvertTimestampToOCIDate(timestamp_t duck_ts, OCIDate &date, const string &column_name) {
	if (!duck_ts.IsFinite()) {
		throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
		                            column_name.c_str());
	}
	date_t duck_date;
	dtime_t duck_time;
	Timestamp::Convert(duck_ts, duck_date, duck_time);
	int32_t year = 0;
	int32_t month = 0;
	int32_t day = 0;
	Date::Convert(duck_date, year, month, day);
	int32_t hour = 0;
	int32_t min = 0;
	int32_t sec = 0;
	int32_t micros = 0;
	Time::Convert(duck_time, hour, min, sec, micros);
	memset(&date, 0, sizeof(OCIDate));
	OCIDateSetDate(&date, static_cast<sb2>(year), static_cast<ub1>(month), static_cast<ub1>(day));
	OCIDateSetTime(&date, static_cast<ub1>(hour), static_cast<ub1>(min), static_cast<ub1>(sec));
}

void FormatDateBinaryColumn(Vector &col, const UnifiedVectorFormat &format, idx_t count, const string &column_name,
                            OracleFormattedColumn &out) {
	switch (col.GetType().id()) {
	case LogicalTypeId::DATE: {
		const auto *data = UnifiedVectorFormat::GetData<date_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const date_t duck_date = data[sel_idx];
			if (!duck_date.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite DATE",
				                            column_name.c_str());
			}
			int32_t year = 0;
			int32_t month = 0;
			int32_t day = 0;
			Date::Convert(duck_date, year, month, day);
			OCIDate &date = out.date_values[i];
			memset(&date, 0, sizeof(OCIDate));
			OCIDateSetDate(&date, static_cast<sb2>(year), static_cast<ub1>(month), static_cast<ub1>(day));
			OCIDateSetTime(&date, 0, 0, 0);
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			ConvertTimestampToOCIDate(data[sel_idx], out.date_values[i], column_name);
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_SEC: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_sec_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			ConvertTimestampToOCIDate(Timestamp::FromEpochSeconds(raw.value), out.date_values[i], column_name);
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_MS: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_ms_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			ConvertTimestampToOCIDate(Timestamp::FromEpochMs(raw.value), out.date_values[i], column_name);
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_NS: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_ns_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			ConvertTimestampToOCIDate(Timestamp::FromEpochNanoSeconds(raw.value), out.date_values[i], column_name);
			out.indicators[i] = 0;
		}
		break;
	}
	default: {
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			Value val = col.GetValue(i).DefaultCastAs(LogicalType::TIMESTAMP);
			ConvertTimestampToOCIDate(val.GetValueUnsafe<timestamp_t>(), out.date_values[i], column_name);
			out.indicators[i] = 0;
		}
		break;
	}
	}
}

void FormatDateTimeBinaryColumn(Vector &col, const UnifiedVectorFormat &format, idx_t count, const string &column_name,
                                OracleFormattedColumn &out) {
	switch (col.GetType().id()) {
	case LogicalTypeId::DATE: {
		const auto *data = UnifiedVectorFormat::GetData<date_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const date_t duck_date = data[sel_idx];
			if (!duck_date.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite DATE",
				                            column_name.c_str());
			}
			const timestamp_t duck_ts = Timestamp::FromDatetime(duck_date, dtime_t(0));
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const timestamp_t duck_ts = data[sel_idx];
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_SEC: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_sec_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			const timestamp_t duck_ts = Timestamp::FromEpochSeconds(raw.value);
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_MS: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_ms_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			const timestamp_t duck_ts = Timestamp::FromEpochMs(raw.value);
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP_NS: {
		const auto *data = UnifiedVectorFormat::GetData<timestamp_ns_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			const auto raw = data[sel_idx];
			if (!raw.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			const timestamp_t duck_ts = Timestamp::FromEpochNanoSeconds(raw.value);
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	default: {
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				out.indicators[i] = -1;
				continue;
			}
			Value val = col.GetValue(i).DefaultCastAs(LogicalType::TIMESTAMP);
			const timestamp_t duck_ts = val.GetValueUnsafe<timestamp_t>();
			if (!duck_ts.IsFinite()) {
				throw InvalidInputException("Oracle write value for column '%s' cannot bind non-finite TIMESTAMP",
				                            column_name.c_str());
			}
			out.timestamp_values[i] = duck_ts;
			out.indicators[i] = 0;
		}
		break;
	}
	}
}

template <class T>
void FormatFloatDecimalTextColumn(const UnifiedVectorFormat &format, idx_t count, const string &column_name,
                                  const string &oracle_type, OracleFormattedColumn &out) {
	const auto *data = UnifiedVectorFormat::GetData<T>(format);
	duckdb_fmt::memory_buffer buf;
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = format.sel->get_index(i);
		if (!format.validity.RowIsValid(sel_idx)) {
			SetFormattedTextNull(out, i);
			continue;
		}
		const T val = data[sel_idx];
		if (!std::isfinite(val)) {
			throw InvalidInputException("Oracle write value for column '%s' cannot bind NaN or Infinity to %s",
			                            column_name.c_str(), oracle_type.empty() ? "NUMBER" : oracle_type.c_str());
		}
		buf.clear();
		duckdb_fmt::format_to(std::back_inserter(buf), "{}", val);
		AppendFormattedTextRow(out, i, buf.data(), buf.size(), column_name);
	}
}

template <class T>
void FormatDecimalTextColumn(const UnifiedVectorFormat &format, idx_t count, uint8_t width, uint8_t scale,
                             const string &column_name, OracleFormattedColumn &out) {
	const auto *data = UnifiedVectorFormat::GetData<T>(format);
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = format.sel->get_index(i);
		if (!format.validity.RowIsValid(sel_idx)) {
			SetFormattedTextNull(out, i);
			continue;
		}
		auto s = Decimal::ToString(data[sel_idx], width, scale);
		AppendFormattedTextRow(out, i, s.data(), s.size(), column_name);
	}
}

template <class T, bool IS_FLOAT>
void FormatVectorChildNumeric(const UnifiedVectorFormat &parent_format, const UnifiedVectorFormat &child_format,
                              idx_t count, bool is_list, const list_entry_t *list_data, idx_t array_size,
                              const OracleWriteColumnPlan &plan, const string &column_name, const string &oracle_type,
                              OracleFormattedColumn &out) {
	const auto *child_data = UnifiedVectorFormat::GetData<T>(child_format);
	duckdb_fmt::memory_buffer buf;
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = parent_format.sel->get_index(i);
		if (!parent_format.validity.RowIsValid(sel_idx)) {
			SetFormattedTextNull(out, i);
			continue;
		}
		if (plan.vector_unsupported_format) {
			throw InvalidInputException("%s: VECTOR INT8 and BINARY target formats are not supported yet",
			                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
		}
		const idx_t elem_offset = is_list ? list_data[sel_idx].offset : (sel_idx * array_size);
		const idx_t elem_count = is_list ? list_data[sel_idx].length : array_size;

		buf.clear();
		buf.push_back('[');
		for (idx_t k = 0; k < elem_count; k++) {
			const auto child_sel = child_format.sel->get_index(elem_offset + k);
			if (!child_format.validity.RowIsValid(child_sel)) {
				throw InvalidInputException("%s: NULL vector elements are not supported",
				                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
			}
			const T val = child_data[child_sel];
			if constexpr (IS_FLOAT) {
				if (!std::isfinite(val)) {
					throw InvalidInputException("%s: NaN and Infinity are not supported for VECTOR writes",
					                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
				}
			}
			if (k > 0) {
				buf.push_back(',');
				buf.push_back(' ');
			}
			duckdb_fmt::format_to(std::back_inserter(buf), "{}", val);
		}
		if (plan.vector_expected_dim > 0 && elem_count != plan.vector_expected_dim) {
			auto expected = std::to_string(plan.vector_expected_dim);
			auto actual = std::to_string(elem_count);
			throw InvalidInputException("%s: expected %s dimensions but got %s",
			                            OracleVectorErrorPrefix(column_name, oracle_type).c_str(), expected.c_str(),
			                            actual.c_str());
		}
		buf.push_back(']');
		AppendFormattedTextRow(out, i, buf.data(), buf.size(), column_name);
	}
}

void FormatVectorChildGeneric(const UnifiedVectorFormat &parent_format, const Vector &child_vec,
                              const UnifiedVectorFormat &child_format, idx_t count, bool is_list,
                              const list_entry_t *list_data, idx_t array_size, const OracleWriteColumnPlan &plan,
                              const string &column_name, const string &oracle_type, OracleFormattedColumn &out) {
	duckdb_fmt::memory_buffer buf;
	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = parent_format.sel->get_index(i);
		if (!parent_format.validity.RowIsValid(sel_idx)) {
			SetFormattedTextNull(out, i);
			continue;
		}
		if (plan.vector_unsupported_format) {
			throw InvalidInputException("%s: VECTOR INT8 and BINARY target formats are not supported yet",
			                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
		}
		const idx_t elem_offset = is_list ? list_data[sel_idx].offset : (sel_idx * array_size);
		const idx_t elem_count = is_list ? list_data[sel_idx].length : array_size;

		buf.clear();
		buf.push_back('[');
		for (idx_t k = 0; k < elem_count; k++) {
			const idx_t child_pos = elem_offset + k;
			const auto child_sel = child_format.sel->get_index(child_pos);
			if (!child_format.validity.RowIsValid(child_sel)) {
				throw InvalidInputException("%s: NULL vector elements are not supported",
				                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
			}
			double numeric = 0.0;
			try {
				numeric = child_vec.GetValue(child_pos).DefaultCastAs(LogicalType::DOUBLE).GetValue<double>();
				if (!std::isfinite(numeric)) {
					throw InvalidInputException("%s: NaN and Infinity are not supported for VECTOR writes",
					                            OracleVectorErrorPrefix(column_name, oracle_type).c_str());
				}
			} catch (const InvalidInputException &) {
				throw;
			} catch (const std::exception &ex) {
				throw InvalidInputException("%s: expected numeric vector element: %s",
				                            OracleVectorErrorPrefix(column_name, oracle_type).c_str(), ex.what());
			}
			if (k > 0) {
				buf.push_back(',');
				buf.push_back(' ');
			}
			duckdb_fmt::format_to(std::back_inserter(buf), "{}", numeric);
		}
		if (plan.vector_expected_dim > 0 && elem_count != plan.vector_expected_dim) {
			auto expected = std::to_string(plan.vector_expected_dim);
			auto actual = std::to_string(elem_count);
			throw InvalidInputException("%s: expected %s dimensions but got %s",
			                            OracleVectorErrorPrefix(column_name, oracle_type).c_str(), expected.c_str(),
			                            actual.c_str());
		}
		buf.push_back(']');
		AppendFormattedTextRow(out, i, buf.data(), buf.size(), column_name);
	}
}

void FormatVectorTextColumn(Vector &col, const UnifiedVectorFormat &format, idx_t count,
                            const OracleWriteColumnPlan &plan, const string &column_name, const string &oracle_type,
                            OracleFormattedColumn &out) {
	const auto col_type = col.GetType().id();
	if (col_type == LogicalTypeId::LIST || col_type == LogicalTypeId::ARRAY) {
		const bool is_list = (col_type == LogicalTypeId::LIST);
		const list_entry_t *list_data = is_list ? UnifiedVectorFormat::GetData<list_entry_t>(format) : nullptr;
		const idx_t array_size = is_list ? 0 : ArrayType::GetSize(col.GetType());
		const Vector &child = is_list ? ListVector::GetChild(col) : ArrayVector::GetChild(col);
		UnifiedVectorFormat child_format;
		child.ToUnifiedFormat(child_format);

		switch (child.GetType().id()) {
		case LogicalTypeId::FLOAT:
			FormatVectorChildNumeric<float, true>(format, child_format, count, is_list, list_data, array_size, plan,
			                                      column_name, oracle_type, out);
			break;
		case LogicalTypeId::DOUBLE:
			FormatVectorChildNumeric<double, true>(format, child_format, count, is_list, list_data, array_size, plan,
			                                       column_name, oracle_type, out);
			break;
		case LogicalTypeId::TINYINT:
			FormatVectorChildNumeric<int8_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                        column_name, oracle_type, out);
			break;
		case LogicalTypeId::SMALLINT:
			FormatVectorChildNumeric<int16_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                         column_name, oracle_type, out);
			break;
		case LogicalTypeId::INTEGER:
			FormatVectorChildNumeric<int32_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                         column_name, oracle_type, out);
			break;
		case LogicalTypeId::BIGINT:
			FormatVectorChildNumeric<int64_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                         column_name, oracle_type, out);
			break;
		case LogicalTypeId::UTINYINT:
			FormatVectorChildNumeric<uint8_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                         column_name, oracle_type, out);
			break;
		case LogicalTypeId::USMALLINT:
			FormatVectorChildNumeric<uint16_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                          column_name, oracle_type, out);
			break;
		case LogicalTypeId::UINTEGER:
			FormatVectorChildNumeric<uint32_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                          column_name, oracle_type, out);
			break;
		case LogicalTypeId::UBIGINT:
			FormatVectorChildNumeric<uint64_t, false>(format, child_format, count, is_list, list_data, array_size, plan,
			                                          column_name, oracle_type, out);
			break;
		default:
			FormatVectorChildGeneric(format, child, child_format, count, is_list, list_data, array_size, plan,
			                         column_name, oracle_type, out);
			break;
		}
		return;
	}

	if (col_type == LogicalTypeId::VARCHAR) {
		const auto *str_data = UnifiedVectorFormat::GetData<string_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			const auto &str_val = str_data[sel_idx];
			auto normalized = NormalizeOracleVectorString(string(str_val.GetData(), str_val.GetSize()), plan,
			                                              column_name, oracle_type);
			AppendFormattedTextRow(out, i, normalized.data(), normalized.size(), column_name);
		}
		return;
	}

	for (idx_t i = 0; i < count; i++) {
		const auto sel_idx = format.sel->get_index(i);
		if (!format.validity.RowIsValid(sel_idx)) {
			SetFormattedTextNull(out, i);
			continue;
		}
		auto normalized = NormalizeOracleVectorString(col.GetValue(i).ToString(), plan, column_name, oracle_type);
		AppendFormattedTextRow(out, i, normalized.data(), normalized.size(), column_name);
	}
}

void FormatGenericTextColumn(Vector &col, const UnifiedVectorFormat &format, idx_t count, const string &column_name,
                             OracleFormattedColumn &out) {
	switch (col.GetType().id()) {
	case LogicalTypeId::BOOLEAN: {
		const auto *data = UnifiedVectorFormat::GetData<bool>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			if (data[sel_idx]) {
				AppendFormattedTextRow(out, i, "true", 4, column_name);
			} else {
				AppendFormattedTextRow(out, i, "false", 5, column_name);
			}
		}
		break;
	}
	case LogicalTypeId::UBIGINT: {
		const auto *data = UnifiedVectorFormat::GetData<uint64_t>(format);
		duckdb_fmt::memory_buffer buf;
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			buf.clear();
			duckdb_fmt::format_to(std::back_inserter(buf), "{}", data[sel_idx]);
			AppendFormattedTextRow(out, i, buf.data(), buf.size(), column_name);
		}
		break;
	}
	case LogicalTypeId::HUGEINT: {
		const auto *data = UnifiedVectorFormat::GetData<hugeint_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			auto s = Hugeint::ToString(data[sel_idx]);
			AppendFormattedTextRow(out, i, s.data(), s.size(), column_name);
		}
		break;
	}
	case LogicalTypeId::UHUGEINT: {
		const auto *data = UnifiedVectorFormat::GetData<uhugeint_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			auto s = Uhugeint::ToString(data[sel_idx]);
			AppendFormattedTextRow(out, i, s.data(), s.size(), column_name);
		}
		break;
	}
	case LogicalTypeId::UUID: {
		const auto *data = UnifiedVectorFormat::GetData<hugeint_t>(format);
		char uuid_buf[UUID::STRING_SIZE];
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			UUID::ToString(data[sel_idx], uuid_buf);
			AppendFormattedTextRow(out, i, uuid_buf, UUID::STRING_SIZE, column_name);
		}
		break;
	}
	case LogicalTypeId::TIME: {
		const auto *data = UnifiedVectorFormat::GetData<dtime_t>(format);
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			auto s = Time::ToString(data[sel_idx]);
			AppendFormattedTextRow(out, i, s.data(), s.size(), column_name);
		}
		break;
	}
	default: {
		for (idx_t i = 0; i < count; i++) {
			const auto sel_idx = format.sel->get_index(i);
			if (!format.validity.RowIsValid(sel_idx)) {
				SetFormattedTextNull(out, i);
				continue;
			}
			auto val = col.GetValue(i);
			auto s = val.type().id() == LogicalTypeId::BLOB ? StringValue::Get(val) : val.ToString();
			AppendFormattedTextRow(out, i, s.data(), s.size(), column_name);
		}
		break;
	}
	}
}

} // namespace

OracleWriteGlobalState::OracleWriteGlobalState(std::shared_ptr<OracleConnectionHandle> conn, const string &query,
                                               idx_t max_batch_size_p, idx_t call_timeout_ms)
    : connection(std::move(conn)), max_batch_size(MaxValue<idx_t>(max_batch_size_p, 1)) {
	auto ctx = connection->Get();
	stmthp = PrepareOCIStatement(ctx->svchp, ctx->errhp, query, "OCIStmtPrepare2");

	ub4 timeout_ms = static_cast<ub4>(call_timeout_ms);
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(stmthp.get(), OCI_HTYPE_STMT, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx->errhp), ctx->errhp,
	    "Failed to set OCI statement call timeout");
}

OracleWriteGlobalState::~OracleWriteGlobalState() {
	StopAsyncWorkerNoThrow();
	RollbackUncommitted();
}

void OracleWriteGlobalState::SinkFormatted(const OracleWriteBindData &bind_data, const OracleWriteLocalState &lstate) {
	std::lock_guard<std::mutex> guard(sink_lock);
	if (aborted) {
		return;
	}
	const idx_t count = lstate.row_count;
	if (count == 0) {
		return;
	}

	const idx_t col_count = lstate.columns.size();
	if (bind_data.column_plans.size() != col_count) {
		throw InternalException("Oracle write column plan count mismatch (%s plans for %s columns)",
		                        std::to_string(bind_data.column_plans.size()), std::to_string(col_count));
	}

	idx_t src_offset = 0;
	while (src_offset < count) {
		if (buffer_sets[active_buffer_idx].staged_rows == max_batch_size) {
			FlushBufferSet(active_buffer_idx, /*allow_async=*/true, OCI_DEFAULT);
		}

		if (has_datetime_columns) {
			WaitForAsyncWorkerLocked(true);
		}
		EnsureBufferSetInitialized(active_buffer_idx, bind_data);

		auto &target = buffer_sets[active_buffer_idx];
		const idx_t space = max_batch_size - target.staged_rows;
		const idx_t copy_count = MinValue<idx_t>(space, count - src_offset);

		for (idx_t col_idx = 0; col_idx < col_count; col_idx++) {
			const auto &plan = bind_data.column_plans[col_idx];
			const size_t required_size = lstate.columns[col_idx].max_len;
			if (required_size > target.columns[col_idx].element_size) {
				EnsureColumnCapacity(target.columns[col_idx], plan, required_size, target.staged_rows);
			}
		}

		StageRows(active_buffer_idx, bind_data, lstate, src_offset, copy_count);
		target.staged_rows += copy_count;
		src_offset += copy_count;
	}
}

void OracleWriteGlobalState::FinalizeAndCommit() {
	std::unique_lock<std::mutex> guard(sink_lock);
	if (aborted) {
		return;
	}

	try {
		WaitForAsyncWorkerLocked(true);
		const idx_t remaining = buffer_sets[active_buffer_idx].staged_rows;
		if (remaining > 0) {
			FlushBufferSet(active_buffer_idx, /*allow_async=*/false, OCI_COMMIT_ON_SUCCESS);
			MarkCommitted();
			connection->ClearTransactionDirty();
		} else if (ShouldCommit() && connection) {
			auto ctx = connection->Get();
			CheckOCIError(OCITransCommit(ctx->svchp, ctx->errhp, OCI_DEFAULT), ctx->errhp, "OCITransCommit");
			MarkCommitted();
			connection->ClearTransactionDirty();
		}
	} catch (...) {
		guard.unlock();
		RollbackUncommitted();
		throw;
	}
}

void OracleWriteGlobalState::RollbackUncommitted() noexcept {
	try {
		std::lock_guard<std::mutex> guard(sink_lock);
		WaitForAsyncWorkerLocked(false);
		buffer_sets[0].staged_rows = 0;
		buffer_sets[1].staged_rows = 0;
		if (!connection || !has_uncommitted_work || committed) {
			if (!committed) {
				aborted = true;
			}
			return;
		}
		aborted = true;
		connection->MarkUnusable();
		auto ctx = connection->Get();
		auto status = OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT);
		has_uncommitted_work = false;
		if (status == OCI_SUCCESS) {
			connection->ClearTransactionDirty();
		}
	} catch (...) {
	}
}

void OracleWriteGlobalState::EnsureBufferSetInitialized(idx_t buf_idx, const OracleWriteBindData &bind_data) {
	if (active_plans.empty()) {
		active_plans = bind_data.column_plans;
		has_datetime_columns = false;
		for (const auto &plan : active_plans) {
			if (plan.kind == OracleWriteColumnKind::DATETIME_BINARY) {
				has_datetime_columns = true;
				break;
			}
		}
	}

	auto &buf_set = buffer_sets[buf_idx];
	if (!buf_set.columns.empty()) {
		return;
	}

	auto ctx = connection->Get();
	const idx_t col_count = active_plans.size();
	buf_set.columns.resize(col_count);
	for (idx_t col_idx = 0; col_idx < col_count; col_idx++) {
		auto &col_buf = buf_set.columns[col_idx];
		const auto &plan = active_plans[col_idx];
		const size_t initial_size = OracleWriteInitialBufferSize(plan.bind_type);
		col_buf.element_size = initial_size;
		col_buf.indicators.resize(max_batch_size);
		col_buf.lengths.resize(max_batch_size);
		col_buf.needs_rebind = true;

		if (plan.kind == OracleWriteColumnKind::DATE_BINARY) {
			col_buf.date_values.resize(max_batch_size);
		} else if (plan.kind == OracleWriteColumnKind::DATETIME_BINARY) {
			col_buf.datetime_values.Allocate(ctx->envhp, ctx->errhp, plan.datetime_dtype, max_batch_size);
		} else {
			col_buf.char_buffer.resize(static_cast<size_t>(max_batch_size) * initial_size);
		}
	}
}

void OracleWriteGlobalState::EnsureColumnCapacity(OracleWriteColumnBuffer &col_buf, const OracleWriteColumnPlan &plan,
                                                  size_t required_size, idx_t staged_rows) {
	switch (plan.kind) {
	case OracleWriteColumnKind::INT64_BINARY:
	case OracleWriteColumnKind::DOUBLE_BINARY:
	case OracleWriteColumnKind::DATE_BINARY:
	case OracleWriteColumnKind::DATETIME_BINARY:
		return;
	default:
		break;
	}

	if (required_size <= col_buf.element_size) {
		return;
	}

	const size_t max_oci_size = static_cast<size_t>(NumericLimits<ub2>::Maximum());
	const size_t doubled = col_buf.element_size > 0 ? col_buf.element_size * 2 : 64;
	const size_t aligned = (required_size + 3) & ~size_t(3);
	const size_t new_size = MinValue<size_t>(MaxValue<size_t>(doubled, aligned), max_oci_size);

	const size_t old_size = col_buf.element_size;
	std::vector<char> grown(static_cast<size_t>(max_batch_size) * new_size);
	for (idx_t r = 0; r < staged_rows; r++) {
		if (col_buf.indicators[r] == 0 && col_buf.lengths[r] > 0) {
			memcpy(grown.data() + (static_cast<size_t>(r) * new_size),
			       col_buf.char_buffer.data() + (static_cast<size_t>(r) * old_size), col_buf.lengths[r]);
		}
	}
	col_buf.char_buffer.swap(grown);
	col_buf.element_size = new_size;
	col_buf.needs_rebind = true;
}

void OracleWriteGlobalState::BindBufferSetIfNeeded(idx_t buf_idx) {
	auto &buf_set = buffer_sets[buf_idx];
	const bool switched_buffer_set = (buf_idx != last_bound_buffer_idx);
	auto ctx = connection->Get();
	const idx_t col_count = buf_set.columns.size();
	bool rebound_any = false;

	for (idx_t col_idx = 0; col_idx < col_count; col_idx++) {
		auto &col_buf = buf_set.columns[col_idx];
		if (!switched_buffer_set && !col_buf.needs_rebind) {
			continue;
		}
		const auto &plan = active_plans[col_idx];

		void *value_ptr = nullptr;
		if (plan.kind == OracleWriteColumnKind::DATE_BINARY) {
			value_ptr = static_cast<void *>(col_buf.date_values.data());
		} else if (plan.kind == OracleWriteColumnKind::DATETIME_BINARY) {
			value_ptr = static_cast<void *>(col_buf.datetime_values.Data());
		} else {
			value_ptr = static_cast<void *>(col_buf.char_buffer.data());
		}

		CheckOCIError(OCIBindByPos(stmthp.get(), &col_buf.bind_handle, ctx->errhp, static_cast<ub4>(col_idx + 1),
		                           value_ptr, static_cast<sb4>(col_buf.element_size), plan.bind_type,
		                           col_buf.indicators.data(), col_buf.lengths.data(), nullptr, 0, nullptr, OCI_DEFAULT),
		              ctx->errhp, "OCIBindByPos");

		if (plan.bind_type == SQLT_CHR && plan.charset_form == SQLCS_NCHAR) {
			ub1 csform = SQLCS_NCHAR;
			CheckOCIError(
			    OCIAttrSet(col_buf.bind_handle, OCI_HTYPE_BIND, &csform, 0, OCI_ATTR_CHARSET_FORM, ctx->errhp),
			    ctx->errhp, "OCIAttrSet OCI_ATTR_CHARSET_FORM");
			ub2 csid = OCI_CHARSET_AL32UTF8;
			CheckOCIError(OCIAttrSet(col_buf.bind_handle, OCI_HTYPE_BIND, &csid, 0, OCI_ATTR_CHARSET_ID, ctx->errhp),
			              ctx->errhp, "OCIAttrSet OCI_ATTR_CHARSET_ID");
		}

		CheckOCIError(OCIBindArrayOfStruct(col_buf.bind_handle, ctx->errhp, static_cast<ub4>(col_buf.element_size),
		                                   static_cast<ub4>(sizeof(sb2)), static_cast<ub4>(sizeof(ub2)), 0),
		              ctx->errhp, "OCIBindArrayOfStruct");
		col_buf.needs_rebind = false;
		rebound_any = true;
	}

	last_bound_buffer_idx = buf_idx;
	if (rebound_any) {
		idx_t write_buffer_bytes = 0;
		for (const auto &set : buffer_sets) {
			for (const auto &col_buf : set.columns) {
				write_buffer_bytes += col_buf.char_buffer.size() + (col_buf.date_values.size() * sizeof(OCIDate)) +
				                      (col_buf.datetime_values.Size() * sizeof(OCIDateTime *));
			}
		}
		OracleDebugRecordWriteBufferBytes(write_buffer_bytes);
	}
}

void OracleWriteGlobalState::StageRows(idx_t buf_idx, const OracleWriteBindData &bind_data,
                                       const OracleWriteLocalState &lstate, idx_t src_offset, idx_t row_count) {
	if (row_count == 0) {
		return;
	}
	auto &buf_set = buffer_sets[buf_idx];
	const idx_t dst_offset = buf_set.staged_rows;
	const idx_t col_count = lstate.columns.size();

	for (idx_t col_idx = 0; col_idx < col_count; col_idx++) {
		auto &col_buf = buf_set.columns[col_idx];
		const auto &plan = bind_data.column_plans[col_idx];
		const auto &formatted = lstate.columns[col_idx];
		auto &indicators = col_buf.indicators;
		auto &lengths = col_buf.lengths;
		const size_t element_size = col_buf.element_size;

		memcpy(indicators.data() + dst_offset, formatted.indicators.data() + src_offset,
		       static_cast<size_t>(row_count) * sizeof(sb2));

		switch (plan.kind) {
		case OracleWriteColumnKind::INT64_BINARY: {
			if (element_size == sizeof(int64_t)) {
				memcpy(col_buf.char_buffer.data() + (static_cast<size_t>(dst_offset) * sizeof(int64_t)),
				       formatted.int_values.data() + src_offset, static_cast<size_t>(row_count) * sizeof(int64_t));
				for (idx_t i = 0; i < row_count; i++) {
					const idx_t dst_idx = dst_offset + i;
					lengths[dst_idx] = (indicators[dst_idx] == -1) ? 0 : static_cast<ub2>(sizeof(int64_t));
				}
			} else {
				for (idx_t i = 0; i < row_count; i++) {
					const idx_t dst_idx = dst_offset + i;
					if (indicators[dst_idx] == -1) {
						lengths[dst_idx] = 0;
					} else {
						memcpy(col_buf.char_buffer.data() + (static_cast<size_t>(dst_idx) * element_size),
						       &formatted.int_values[src_offset + i], sizeof(int64_t));
						lengths[dst_idx] = static_cast<ub2>(sizeof(int64_t));
					}
				}
			}
			break;
		}
		case OracleWriteColumnKind::DOUBLE_BINARY: {
			if (element_size == sizeof(double)) {
				memcpy(col_buf.char_buffer.data() + (static_cast<size_t>(dst_offset) * sizeof(double)),
				       formatted.double_values.data() + src_offset, static_cast<size_t>(row_count) * sizeof(double));
				for (idx_t i = 0; i < row_count; i++) {
					const idx_t dst_idx = dst_offset + i;
					lengths[dst_idx] = (indicators[dst_idx] == -1) ? 0 : static_cast<ub2>(sizeof(double));
				}
			} else {
				for (idx_t i = 0; i < row_count; i++) {
					const idx_t dst_idx = dst_offset + i;
					if (indicators[dst_idx] == -1) {
						lengths[dst_idx] = 0;
					} else {
						memcpy(col_buf.char_buffer.data() + (static_cast<size_t>(dst_idx) * element_size),
						       &formatted.double_values[src_offset + i], sizeof(double));
						lengths[dst_idx] = static_cast<ub2>(sizeof(double));
					}
				}
			}
			break;
		}
		case OracleWriteColumnKind::DATE_BINARY: {
			memcpy(col_buf.date_values.data() + dst_offset, formatted.date_values.data() + src_offset,
			       static_cast<size_t>(row_count) * sizeof(OCIDate));
			for (idx_t i = 0; i < row_count; i++) {
				const idx_t dst_idx = dst_offset + i;
				lengths[dst_idx] = (indicators[dst_idx] == -1) ? 0 : static_cast<ub2>(sizeof(OCIDate));
			}
			break;
		}
		case OracleWriteColumnKind::DATETIME_BINARY: {
			auto ctx = connection->Get();
			const bool has_tz = (plan.bind_type == SQLT_TIMESTAMP_TZ || plan.bind_type == SQLT_TIMESTAMP_LTZ);
			const OraText *tz_ptr = has_tz ? reinterpret_cast<const OraText *>("+00:00") : nullptr;
			const size_t tz_len = has_tz ? 6 : 0;

			for (idx_t i = 0; i < row_count; i++) {
				const idx_t dst_idx = dst_offset + i;
				if (indicators[dst_idx] == -1) {
					lengths[dst_idx] = 0;
					continue;
				}
				const timestamp_t duck_ts = formatted.timestamp_values[src_offset + i];
				date_t duck_date;
				dtime_t duck_time;
				Timestamp::Convert(duck_ts, duck_date, duck_time);
				int32_t year = 0;
				int32_t month = 0;
				int32_t day = 0;
				Date::Convert(duck_date, year, month, day);
				int32_t hour = 0;
				int32_t min = 0;
				int32_t sec = 0;
				int32_t micros = 0;
				Time::Convert(duck_time, hour, min, sec, micros);

				OCIDateTime *dt = col_buf.datetime_values[dst_idx];
				CheckOCIError(OCIDateTimeConstruct(ctx->authp, ctx->errhp, dt, static_cast<sb2>(year),
				                                   static_cast<ub1>(month), static_cast<ub1>(day),
				                                   static_cast<ub1>(hour), static_cast<ub1>(min), static_cast<ub1>(sec),
				                                   static_cast<ub4>(micros) * 1000U, tz_ptr, tz_len),
				              ctx->errhp, "OCIDateTimeConstruct");
				lengths[dst_idx] = static_cast<ub2>(sizeof(OCIDateTime *));
			}
			break;
		}
		default: {
			auto &bind_buffer = col_buf.char_buffer;
			for (idx_t i = 0; i < row_count; i++) {
				const idx_t dst_idx = dst_offset + i;
				if (indicators[dst_idx] == -1) {
					lengths[dst_idx] = 0;
					continue;
				}
				const idx_t src_idx = src_offset + i;
				const ub2 len = formatted.lengths[src_idx];
				if (len > element_size) {
					throw IOException("Value too large for buffer");
				}
				if (len > 0) {
					memcpy(bind_buffer.data() + (static_cast<size_t>(dst_idx) * element_size),
					       formatted.bytes.data() + formatted.byte_offsets[src_idx], len);
				}
				lengths[dst_idx] = len;
			}
			break;
		}
		}
	}
}

void OracleWriteGlobalState::FlushBufferSet(idx_t buf_idx, bool allow_async, ub4 execute_mode) {
	WaitForAsyncWorkerLocked(true);

	auto &buf_set = buffer_sets[buf_idx];
	const idx_t iter_count = buf_set.staged_rows;
	if (iter_count == 0) {
		return;
	}

	BindBufferSetIfNeeded(buf_idx);
	connection->MarkTransactionDirty();
	MarkUncommittedWork();
	submitted_batches++;

	if (allow_async && execute_mode == OCI_DEFAULT && submitted_batches >= 2) {
		if (!worker_started) {
			auto ctx = connection->Get();
			if (!worker_errhp) {
				OCIError *raw_worker_err = nullptr;
				CheckOCIError(OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&raw_worker_err), OCI_HTYPE_ERROR,
				                             0, nullptr),
				              ctx->errhp, "Failed to allocate OCI write worker error handle");
				worker_errhp = OCIHandlePtr<OCIError>(raw_worker_err, OCIHandleFreeDeleter {OCI_HTYPE_ERROR});
			}
			worker_stop = false;
			worker_busy = false;
			worker_exception = nullptr;
			worker_thread = std::thread(&OracleWriteGlobalState::AsyncWorkerLoop, this);
			worker_started = true;
		}
		buf_set.staged_rows = 0;
		{
			std::lock_guard<std::mutex> lock(worker_lock);
			worker_pending_rows = iter_count;
			worker_pending_mode = OCI_DEFAULT;
			worker_busy = true;
		}
		worker_cv.notify_one();
		active_buffer_idx = idx_t(1) - buf_idx;
		buffer_sets[active_buffer_idx].staged_rows = 0;
	} else {
		auto ctx = connection->Get();
		ExecuteBoundStatement(ctx->errhp, iter_count, execute_mode);
		buf_set.staged_rows = 0;
	}
}

void OracleWriteGlobalState::ExecuteBoundStatement(OCIError *errhp, idx_t count, ub4 execute_mode) {
	auto ctx = connection->Get();
	const auto status =
	    OCIStmtExecute(ctx->svchp, stmthp.get(), errhp, static_cast<ub4>(count), 0, nullptr, nullptr, execute_mode);
	OracleDebugRecordWriteExecute(count);
	CheckOCIError(status, errhp, "OCIStmtExecute Insert");
}

void OracleWriteGlobalState::WaitForAsyncWorkerLocked(bool rethrow_error) {
	if (!worker_started) {
		return;
	}
	std::exception_ptr pending_error;
	{
		std::unique_lock<std::mutex> lock(worker_lock);
		worker_cv.wait(lock, [this]() { return !worker_busy; });
		if (worker_exception) {
			pending_error = worker_exception;
			worker_exception = nullptr;
		}
	}
	if (rethrow_error && pending_error) {
		std::rethrow_exception(pending_error);
	}
}

void OracleWriteGlobalState::StopAsyncWorkerNoThrow() noexcept {
	try {
		if (!worker_started) {
			return;
		}
		{
			std::lock_guard<std::mutex> lock(worker_lock);
			worker_stop = true;
		}
		worker_cv.notify_all();
		if (worker_thread.joinable()) {
			worker_thread.join();
		}
		worker_started = false;
		worker_busy = false;
		worker_stop = false;
		worker_pending_rows = 0;
		worker_exception = nullptr;
	} catch (...) {
	}
}

void OracleWriteGlobalState::AsyncWorkerLoop() {
	while (true) {
		idx_t rows_to_execute = 0;
		ub4 mode_to_execute = OCI_DEFAULT;
		{
			std::unique_lock<std::mutex> lock(worker_lock);
			worker_cv.wait(lock, [this]() { return worker_busy || worker_stop; });
			if (worker_stop) {
				worker_busy = false;
				worker_cv.notify_all();
				return;
			}
			rows_to_execute = worker_pending_rows;
			mode_to_execute = worker_pending_mode;
		}

		std::exception_ptr exec_error;
		try {
			ExecuteBoundStatement(worker_errhp.get(), rows_to_execute, mode_to_execute);
		} catch (...) {
			exec_error = std::current_exception();
		}

		{
			std::lock_guard<std::mutex> lock(worker_lock);
			if (exec_error) {
				worker_exception = exec_error;
			}
			worker_pending_rows = 0;
			worker_busy = false;
		}
		worker_cv.notify_all();
	}
}

void RejectOracleWriteInExplicitTransaction(ClientContext &context) {
	if (!context.transaction.IsAutoCommit()) {
		throw InvalidInputException("Oracle writes are statement-atomic and cannot run inside an explicit DuckDB "
		                            "transaction block; commit or rollback the DuckDB transaction before writing to "
		                            "Oracle");
	}
}

void PrepareOracleWriteBindData(OracleWriteBindData &data) {
	data.oracle_types.resize(data.column_types.size(), "VARCHAR2");
	data.bind_types.resize(data.column_types.size(), SQLT_CHR);
	data.charset_forms.resize(data.column_types.size(), SQLCS_IMPLICIT);

	if (!TryResolveWriteMetadataFromCache(data)) {
		for (idx_t i = 0; i < data.column_types.size(); i++) {
			OracleTypeMetadata type_metadata;
			type_metadata.column_name = i < data.column_names.size() ? data.column_names[i] : "";
			type_metadata.oracle_data_type = data.oracle_types[i];
			auto decision = OracleTypeRegistry::ResolveWrite(type_metadata, data.column_types[i], data.settings);
			data.bind_types[i] = decision.write_bind_type;
			data.charset_forms[i] = decision.charset_form;
		}

		ResolveOracleWriteTargetMetadata(data);
	}

	BuildOracleWriteColumnPlans(data);
}

unique_ptr<OracleWriteGlobalState> OracleWriteInitGlobal(ClientContext &context, OracleWriteBindData &data) {
	RejectOracleWriteInExplicitTransaction(context);

	auto conn = OracleConnectionManager::Instance().Acquire(data.connection_string, data.wallet_path, data.settings);

	auto sql = BuildOracleWriteInsertSQL(data);

	if (OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] Insert SQL: %s\n", sql.c_str());
	}

	OracleDebugRecordSettings(data.settings);
	return make_uniq<OracleWriteGlobalState>(conn, sql, OracleEffectiveArraySize(data.settings),
	                                         OracleEffectiveCallTimeoutMs(data.settings));
}

void OracleWritePrepareChunk(ClientContext &context, const OracleWriteBindData &bind_data,
                             OracleWriteLocalState &lstate, DataChunk &input) {
	(void)context;
	lstate.row_count = 0;
	const idx_t count = input.size();
	if (count == 0) {
		return;
	}

	const idx_t col_count = input.ColumnCount();
	if (bind_data.column_plans.size() != col_count) {
		throw InternalException("Oracle write column plan count mismatch (%s plans for %s columns)",
		                        std::to_string(bind_data.column_plans.size()), std::to_string(col_count));
	}

	lstate.unified_formats.resize(col_count);
	lstate.columns.resize(col_count);

	for (idx_t col_idx = 0; col_idx < col_count; col_idx++) {
		auto &col = input.data[col_idx];
		col.ToUnifiedFormat(lstate.unified_formats[col_idx]);
		const auto &format = lstate.unified_formats[col_idx];
		const auto &plan = bind_data.column_plans[col_idx];
		const string &column_name = col_idx < bind_data.column_names.size() ? bind_data.column_names[col_idx] : "";
		const string &oracle_type = col_idx < bind_data.oracle_types.size() ? bind_data.oracle_types[col_idx] : "";

		auto &out = lstate.columns[col_idx];
		out.kind = plan.kind;
		out.indicators.resize(count);

		switch (plan.kind) {
		case OracleWriteColumnKind::INT64_BINARY: {
			out.int_values.resize(count);
			out.max_len = sizeof(int64_t);
			switch (col.GetType().id()) {
			case LogicalTypeId::TINYINT:
				FormatInt64BinaryColumn<int8_t>(format, count, out);
				break;
			case LogicalTypeId::SMALLINT:
				FormatInt64BinaryColumn<int16_t>(format, count, out);
				break;
			case LogicalTypeId::INTEGER:
				FormatInt64BinaryColumn<int32_t>(format, count, out);
				break;
			case LogicalTypeId::BIGINT:
				FormatInt64BinaryColumn<int64_t>(format, count, out);
				break;
			case LogicalTypeId::UTINYINT:
				FormatInt64BinaryColumn<uint8_t>(format, count, out);
				break;
			case LogicalTypeId::USMALLINT:
				FormatInt64BinaryColumn<uint16_t>(format, count, out);
				break;
			case LogicalTypeId::UINTEGER:
				FormatInt64BinaryColumn<uint32_t>(format, count, out);
				break;
			default:
				for (idx_t i = 0; i < count; i++) {
					const auto sel_idx = format.sel->get_index(i);
					if (!format.validity.RowIsValid(sel_idx)) {
						out.indicators[i] = -1;
					} else {
						out.indicators[i] = 0;
						out.int_values[i] = col.GetValue(i).GetValue<int64_t>();
					}
				}
				break;
			}
			break;
		}
		case OracleWriteColumnKind::DOUBLE_BINARY: {
			out.double_values.resize(count);
			out.max_len = sizeof(double);
			switch (col.GetType().id()) {
			case LogicalTypeId::FLOAT:
				FormatDoubleBinaryColumn<float>(format, count, out);
				break;
			case LogicalTypeId::DOUBLE:
				FormatDoubleBinaryColumn<double>(format, count, out);
				break;
			default:
				for (idx_t i = 0; i < count; i++) {
					const auto sel_idx = format.sel->get_index(i);
					if (!format.validity.RowIsValid(sel_idx)) {
						out.indicators[i] = -1;
					} else {
						out.indicators[i] = 0;
						out.double_values[i] = col.GetValue(i).GetValue<double>();
					}
				}
				break;
			}
			break;
		}
		case OracleWriteColumnKind::DATE_BINARY: {
			out.date_values.resize(count);
			out.max_len = sizeof(OCIDate);
			FormatDateBinaryColumn(col, format, count, column_name, out);
			break;
		}
		case OracleWriteColumnKind::DATETIME_BINARY: {
			out.timestamp_values.resize(count);
			out.max_len = sizeof(OCIDateTime *);
			FormatDateTimeBinaryColumn(col, format, count, column_name, out);
			break;
		}
		case OracleWriteColumnKind::DIRECT_STRING_BYTES: {
			out.bytes.clear();
			out.byte_offsets.resize(count);
			out.lengths.resize(count);
			out.max_len = 0;
			const auto *str_data = UnifiedVectorFormat::GetData<string_t>(format);
			for (idx_t i = 0; i < count; i++) {
				const auto sel_idx = format.sel->get_index(i);
				if (!format.validity.RowIsValid(sel_idx)) {
					SetFormattedTextNull(out, i);
					continue;
				}
				const auto &str_val = str_data[sel_idx];
				AppendFormattedTextRow(out, i, str_val.GetData(), str_val.GetSize(), column_name);
			}
			break;
		}
		case OracleWriteColumnKind::FLOAT_DECIMAL_TEXT: {
			out.bytes.clear();
			out.byte_offsets.resize(count);
			out.lengths.resize(count);
			out.max_len = 0;
			if (col.GetType().id() == LogicalTypeId::FLOAT) {
				FormatFloatDecimalTextColumn<float>(format, count, column_name, oracle_type, out);
			} else {
				FormatFloatDecimalTextColumn<double>(format, count, column_name, oracle_type, out);
			}
			break;
		}
		case OracleWriteColumnKind::DECIMAL_TEXT: {
			out.bytes.clear();
			out.byte_offsets.resize(count);
			out.lengths.resize(count);
			out.max_len = 0;
			const uint8_t width = DecimalType::GetWidth(col.GetType());
			const uint8_t scale = DecimalType::GetScale(col.GetType());
			switch (col.GetType().InternalType()) {
			case PhysicalType::INT16:
				FormatDecimalTextColumn<int16_t>(format, count, width, scale, column_name, out);
				break;
			case PhysicalType::INT32:
				FormatDecimalTextColumn<int32_t>(format, count, width, scale, column_name, out);
				break;
			case PhysicalType::INT64:
				FormatDecimalTextColumn<int64_t>(format, count, width, scale, column_name, out);
				break;
			case PhysicalType::INT128:
				FormatDecimalTextColumn<hugeint_t>(format, count, width, scale, column_name, out);
				break;
			default:
				FormatGenericTextColumn(col, format, count, column_name, out);
				break;
			}
			break;
		}
		case OracleWriteColumnKind::VECTOR_TEXT: {
			out.bytes.clear();
			out.byte_offsets.resize(count);
			out.lengths.resize(count);
			out.max_len = 0;
			FormatVectorTextColumn(col, format, count, plan, column_name, oracle_type, out);
			break;
		}
		case OracleWriteColumnKind::GENERIC_TEXT: {
			out.bytes.clear();
			out.byte_offsets.resize(count);
			out.lengths.resize(count);
			out.max_len = 0;
			FormatGenericTextColumn(col, format, count, column_name, out);
			break;
		}
		}
	}

	lstate.row_count = count;
}

void OracleWriteSinkFormatted(ExecutionContext &context, OracleWriteBindData &bind_data, OracleWriteGlobalState &gstate,
                              OracleWriteLocalState &lstate) {
	RejectOracleWriteInExplicitTransaction(context.client);
	try {
		gstate.SinkFormatted(bind_data, lstate);
	} catch (...) {
		gstate.RollbackUncommitted();
		throw;
	}
}

void OracleWriteFinalize(OracleWriteGlobalState &gstate) {
	gstate.FinalizeAndCommit();
}

} // namespace duckdb
