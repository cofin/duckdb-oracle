#include "oracle_type_conversion.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/operator/cast_operators.hpp"
#include "duckdb/common/operator/decimal_cast_operators.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/decimal.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include <cmath>

namespace duckdb {

namespace {

struct OracleConversionContext {
	const string &column_name;
	const string &oracle_type;
	const LogicalType &duckdb_type;
	idx_t row_index;
};

struct OracleSlice {
	const char *ptr;
	size_t len;
};

inline OracleSlice RawSlice(const char *data, ub2 length) {
	if (!data || length == 0) {
		return {"", 0};
	}
	return {data, static_cast<size_t>(length)};
}

inline OracleSlice TrimmedSlice(const char *data, ub2 length) {
	auto s = RawSlice(data, length);
	while (s.len > 0 && StringUtil::CharacterIsSpace(*s.ptr)) {
		s.ptr++;
		s.len--;
	}
	while (s.len > 0 && StringUtil::CharacterIsSpace(s.ptr[s.len - 1])) {
		s.len--;
	}
	return s;
}

string ReadOracleString(const char *data, ub2 length) {
	auto s = RawSlice(data, length);
	return string(s.ptr, s.len);
}

string ConversionPrefix(const OracleConversionContext &context) {
	auto row_str = std::to_string(context.row_index);
	return StringUtil::Format("Failed to convert Oracle value for column \"%s\" (Oracle %s -> DuckDB %s, row %s)",
	                          context.column_name.c_str(), context.oracle_type.c_str(), context.duckdb_type.ToString(),
	                          row_str.c_str());
}

string DisplayValue(const string &value) {
	if (value.size() <= 160) {
		return value;
	}
	return value.substr(0, 160) + "...";
}

void ThrowConversionError(const OracleConversionContext &context, const string &value, const string &reason) {
	throw InvalidInputException("%s: %s. Value: \"%s\"", ConversionPrefix(context).c_str(), reason.c_str(),
	                            DisplayValue(value).c_str());
}

int64_t ParseBigInt(OracleSlice slice, const OracleConversionContext &context) {
	int64_t result = 0;
	if (slice.len == 0 ||
	    !TryCast::Operation<string_t, int64_t>(string_t(slice.ptr, static_cast<uint32_t>(slice.len)), result)) {
		ThrowConversionError(context, string(slice.ptr, slice.len), "expected BIGINT literal");
	}
	return result;
}

float ParseFloat(OracleSlice slice, const OracleConversionContext &context) {
	double dval = 0;
	if (slice.len == 0 ||
	    !TryCast::Operation<string_t, double>(string_t(slice.ptr, static_cast<uint32_t>(slice.len)), dval)) {
		ThrowConversionError(context, string(slice.ptr, slice.len), "expected FLOAT literal");
	}
	float result = static_cast<float>(dval);
	if (std::isfinite(dval) && !std::isfinite(result)) {
		ThrowConversionError(context, string(slice.ptr, slice.len), "FLOAT literal out of range");
	}
	return result;
}

double ParseDouble(OracleSlice slice, const OracleConversionContext &context) {
	double result = 0;
	if (slice.len == 0 ||
	    !TryCast::Operation<string_t, double>(string_t(slice.ptr, static_cast<uint32_t>(slice.len)), result)) {
		ThrowConversionError(context, string(slice.ptr, slice.len), "expected DOUBLE literal");
	}
	return result;
}

timestamp_t ParseTimestamp(OracleSlice slice, const OracleConversionContext &context) {
	if (slice.len == 0) {
		ThrowConversionError(context, string(), "expected TIMESTAMP literal");
	}
	timestamp_t result;
	if (Timestamp::TryConvertTimestamp(slice.ptr, slice.len, result, true) == TimestampCastResult::SUCCESS) {
		return result;
	}
	string value(slice.ptr, slice.len);
	try {
		return Timestamp::FromString(value, true);
	} catch (const std::exception &ex) {
		ThrowConversionError(context, value, "expected TIMESTAMP literal: " + string(ex.what()));
	}
	throw InternalException("unreachable TIMESTAMP conversion path");
}

template <class T>
T ParseDecimalDirect(OracleSlice slice, uint8_t width, uint8_t scale, const OracleConversionContext &context) {
	T parsed {};
	if (slice.len == 0 || !TryDecimalStringCast<T>(slice.ptr, slice.len, parsed, width, scale)) {
		ThrowConversionError(context, string(slice.ptr, slice.len), "expected DECIMAL literal");
	}
	return parsed;
}

template <class T>
void PopulateDecimalColumn(Vector &output_vector, idx_t row_count, const char *col_buf, ub4 element_size,
                           const vector<sb2> &indicators, const vector<ub2> &return_lens,
                           const LogicalType &target_type, const string &column_name, const string &oracle_type) {
	const auto width = DecimalType::GetWidth(target_type);
	const auto scale = DecimalType::GetScale(target_type);
	const auto stride = static_cast<size_t>(element_size);
	auto *target_data = FlatVector::GetDataMutable<T>(output_vector);
	OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
	for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
		if (indicators[row_idx] == -1) {
			FlatVector::SetNull(output_vector, row_idx, true);
			continue;
		}
		const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
		auto slice = TrimmedSlice(ptr, return_lens[row_idx]);
		conversion_context.row_index = row_idx;
		target_data[row_idx] = ParseDecimalDirect<T>(slice, width, scale, conversion_context);
	}
}

Value ParseVectorJsonToList(const string &json_str, const LogicalType &target_type,
                            const OracleConversionContext &context) {
	const auto &child_type = ListType::GetChildType(target_type);
	vector<Value> elements;
	try {
		ParseOracleVectorElements(json_str, child_type, 0, elements);
	} catch (const std::exception &ex) {
		ThrowConversionError(context, json_str, ex.what());
	}
	return Value::LIST(child_type, std::move(elements));
}

} // namespace

void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, idx_t row_count, const char *col_buf,
                                ub4 element_size, const vector<sb2> &indicators, const vector<ub2> &return_lens,
                                const LogicalType &target_type, const string &column_name, const string &oracle_type) {
	if (row_count == 0) {
		return;
	}
	const auto stride = static_cast<size_t>(element_size);
	switch (target_type.id()) {
	case LogicalTypeId::VARCHAR: {
		auto *target_data = FlatVector::GetDataMutable<string_t>(output_vector);
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = RawSlice(ptr, return_lens[row_idx]);
			target_data[row_idx] = StringVector::AddString(output_vector, slice.ptr, slice.len);
		}
		break;
	}
	case LogicalTypeId::BLOB: {
		auto *target_data = FlatVector::GetDataMutable<string_t>(output_vector);
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = RawSlice(ptr, return_lens[row_idx]);
			target_data[row_idx] =
			    StringVector::AddStringOrBlob(output_vector, string_t(slice.ptr, static_cast<uint32_t>(slice.len)));
		}
		break;
	}
	case LogicalTypeId::BIGINT: {
		auto *target_data = FlatVector::GetDataMutable<int64_t>(output_vector);
		OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseBigInt(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::FLOAT: {
		auto *target_data = FlatVector::GetDataMutable<float>(output_vector);
		OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseFloat(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::DOUBLE: {
		auto *target_data = FlatVector::GetDataMutable<double>(output_vector);
		OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseDouble(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::DECIMAL: {
		switch (target_type.InternalType()) {
		case PhysicalType::INT16:
			PopulateDecimalColumn<int16_t>(output_vector, row_count, col_buf, element_size, indicators, return_lens,
			                               target_type, column_name, oracle_type);
			break;
		case PhysicalType::INT32:
			PopulateDecimalColumn<int32_t>(output_vector, row_count, col_buf, element_size, indicators, return_lens,
			                               target_type, column_name, oracle_type);
			break;
		case PhysicalType::INT64:
			PopulateDecimalColumn<int64_t>(output_vector, row_count, col_buf, element_size, indicators, return_lens,
			                               target_type, column_name, oracle_type);
			break;
		case PhysicalType::INT128:
			PopulateDecimalColumn<hugeint_t>(output_vector, row_count, col_buf, element_size, indicators, return_lens,
			                                 target_type, column_name, oracle_type);
			break;
		default:
			throw InternalException("unsupported DECIMAL physical type");
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ: {
		auto *target_data = FlatVector::GetDataMutable<timestamp_t>(output_vector);
		OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseTimestamp(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::LIST: {
		OracleConversionContext conversion_context {column_name, oracle_type, target_type, 0};
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto value = ReadOracleString(ptr, return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			output_vector.SetValue(row_idx, ParseVectorJsonToList(value, target_type, conversion_context));
		}
		break;
	}
	case LogicalTypeId::GEOMETRY: {
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto value = ReadOracleString(ptr, return_lens[row_idx]);
			try {
				output_vector.SetValue(row_idx, Value(value).CastAs(context, target_type));
			} catch (const std::exception &ex) {
				OracleConversionContext conversion_context {column_name, oracle_type, target_type, row_idx};
				throw InvalidInputException(
				    "%s: GEOMETRY conversion failed; load the spatial extension or verify valid WKT input. Value: "
				    "\"%s\". Cause: %s",
				    ConversionPrefix(conversion_context).c_str(), DisplayValue(value).c_str(), ex.what());
			}
		}
		break;
	}
	default: {
		for (idx_t row_idx = 0; row_idx < row_count; row_idx++) {
			if (indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = col_buf + (static_cast<size_t>(row_idx) * stride);
			auto value = ReadOracleString(ptr, return_lens[row_idx]);
			try {
				output_vector.SetValue(row_idx, Value(value).DefaultCastAs(target_type));
			} catch (const std::exception &ex) {
				OracleConversionContext conversion_context {column_name, oracle_type, target_type, row_idx};
				ThrowConversionError(conversion_context, value, "unsupported target conversion: " + string(ex.what()));
			}
		}
		break;
	}
	}
}

bool TryParseOracleMetadataInt(const string &raw, int32_t &out) {
	auto s = TrimmedSlice(raw.data(), static_cast<ub2>(MinValue<size_t>(raw.size(), NumericLimits<ub2>::Maximum())));
	if (s.len == 0) {
		return false;
	}
	return TryCast::Operation<string_t, int32_t>(string_t(s.ptr, static_cast<uint32_t>(s.len)), out);
}

bool TryParseOracleMetadataIndex(const string &raw, idx_t &out) {
	auto s = TrimmedSlice(raw.data(), static_cast<ub2>(MinValue<size_t>(raw.size(), NumericLimits<ub2>::Maximum())));
	if (s.len == 0 || s.ptr[0] == '-') {
		return false;
	}
	uint64_t parsed = 0;
	if (!TryCast::Operation<string_t, uint64_t>(string_t(s.ptr, static_cast<uint32_t>(s.len)), parsed)) {
		return false;
	}
	out = static_cast<idx_t>(parsed);
	return true;
}

void ParseOracleVectorElements(const string &text, const LogicalType &element_type, idx_t expected_dims,
                               vector<Value> &elements) {
	elements.clear();
	const char *p = text.data();
	const char *end = p + text.size();
	while (p < end && StringUtil::CharacterIsSpace(*p)) {
		p++;
	}
	while (end > p && StringUtil::CharacterIsSpace(*(end - 1))) {
		end--;
	}
	if (end - p < 2 || *p != '[' || *(end - 1) != ']') {
		throw InvalidInputException("expected VECTOR_SERIALIZE JSON array");
	}
	p++;
	end--;
	while (p < end && StringUtil::CharacterIsSpace(*p)) {
		p++;
	}
	while (end > p && StringUtil::CharacterIsSpace(*(end - 1))) {
		end--;
	}
	if (p == end) {
		if (expected_dims > 0) {
			auto expected_str = std::to_string(expected_dims);
			throw InvalidInputException("Oracle VECTOR dimension mismatch: expected %s, got 0", expected_str.c_str());
		}
		return;
	}
	if (expected_dims > 0) {
		elements.reserve(expected_dims);
	}

	while (true) {
		const char *tok_start = p;
		while (p < end && *p != ',') {
			p++;
		}
		const char *tok_end = p;
		while (tok_start < tok_end && StringUtil::CharacterIsSpace(*tok_start)) {
			tok_start++;
		}
		while (tok_end > tok_start && StringUtil::CharacterIsSpace(*(tok_end - 1))) {
			tok_end--;
		}
		if (tok_start == tok_end) {
			throw InvalidInputException("empty VECTOR element");
		}
		double val = 0;
		size_t tok_len = static_cast<size_t>(tok_end - tok_start);
		if (!TryCast::Operation<string_t, double>(string_t(tok_start, static_cast<uint32_t>(tok_len)), val)) {
			throw InvalidInputException("expected numeric VECTOR element: %s",
			                            DisplayValue(string(tok_start, tok_len)).c_str());
		}
		if (!std::isfinite(val)) {
			throw InvalidInputException("NaN and Infinity are not supported for VECTOR reads");
		}
		if (element_type.id() == LogicalTypeId::DOUBLE) {
			elements.push_back(Value::DOUBLE(val));
		} else {
			float fval = static_cast<float>(val);
			if (!std::isfinite(fval)) {
				throw InvalidInputException("VECTOR FLOAT element out of range: %s",
				                            DisplayValue(string(tok_start, tok_len)).c_str());
			}
			elements.push_back(Value::FLOAT(fval));
		}
		if (p == end) {
			break;
		}
		p++;
	}
	if (expected_dims > 0 && elements.size() != expected_dims) {
		auto expected_str = std::to_string(expected_dims);
		auto actual_str = std::to_string(elements.size());
		throw InvalidInputException("Oracle VECTOR dimension mismatch: expected %s, got %s", expected_str.c_str(),
		                            actual_str.c_str());
	}
}

} // namespace duckdb
