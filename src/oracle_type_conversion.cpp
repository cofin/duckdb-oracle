#include "oracle_type_conversion.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/operator/cast_operators.hpp"
#include "duckdb/common/operator/decimal_cast_operators.hpp"
#include "duckdb/common/operator/subtract.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/date.hpp"
#include "duckdb/common/types/decimal.hpp"
#include "duckdb/common/types/hugeint.hpp"
#include "duckdb/common/types/interval.hpp"
#include "duckdb/common/types/time.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include "duckdb/common/types/uhugeint.hpp"
#include "duckdb/common/vector/list_vector.hpp"
#include <array>
#include <cmath>
#include <cstring>
#include <type_traits>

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
void PopulateBinaryScalarColumn(Vector &output_vector, const OracleColumnBatch &batch) {
	auto *target_data = FlatVector::GetDataMutable<T>(output_vector);
	const size_t stride = batch.element_size > 0 ? static_cast<size_t>(batch.element_size) : sizeof(T);
	if (batch.all_valid && stride == sizeof(T)) {
		std::memcpy(target_data, batch.data, static_cast<size_t>(batch.row_count) * sizeof(T));
		return;
	}
	for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
		if (!batch.all_valid && batch.indicators[row_idx] == -1) {
			FlatVector::SetNull(output_vector, row_idx, true);
			continue;
		}
		std::memcpy(&target_data[row_idx], batch.data + (static_cast<size_t>(row_idx) * stride), sizeof(T));
	}
}

timestamp_t DecodeOracleBinaryDate(const uint8_t *bytes, ub2 len, const OracleConversionContext &context) {
	if (!bytes || len != 7) {
		ThrowConversionError(context, "<SQLT_DAT>", "invalid Oracle binary DATE");
	}
	const int32_t year = (static_cast<int32_t>(bytes[0]) - 100) * 100 + (static_cast<int32_t>(bytes[1]) - 100);
	const int32_t month = static_cast<int32_t>(bytes[2]);
	const int32_t day = static_cast<int32_t>(bytes[3]);
	const int32_t hour = static_cast<int32_t>(bytes[4]) - 1;
	const int32_t minute = static_cast<int32_t>(bytes[5]) - 1;
	const int32_t second = static_cast<int32_t>(bytes[6]) - 1;
	date_t date {};
	timestamp_t ts {};
	if (!Date::TryFromDate(year, month, day, date) || !Time::IsValidTime(hour, minute, second, 0) ||
	    !Timestamp::TryFromDatetime(date, Time::FromTime(hour, minute, second, 0), ts) || !ts.IsFinite()) {
		ThrowConversionError(context, "<SQLT_DAT>", "invalid Oracle binary DATE");
	}
	return ts;
}

timestamp_t DecodeOracleDateTime(const OCIDateTime *dt, ub2 define_type, OCISession *session, OCIError *errhp,
                                 const OracleConversionContext &context) {
	if (!dt) {
		ThrowConversionError(context, "<OCIDateTime>", "null OCI datetime descriptor");
	}
	sb2 year = 0;
	ub1 month = 0;
	ub1 day = 0;
	CheckOCIError(OCIDateTimeGetDate(session, errhp, dt, &year, &month, &day), errhp,
	              "Failed to get OCI datetime date");
	ub1 hour = 0;
	ub1 min = 0;
	ub1 sec = 0;
	ub4 fsec = 0;
	CheckOCIError(OCIDateTimeGetTime(session, errhp, dt, &hour, &min, &sec, &fsec), errhp,
	              "Failed to get OCI datetime time");
	if (fsec >= 1000000000U) {
		ThrowConversionError(context, "<OCIDateTime>", "invalid OCI datetime fractional seconds");
	}
	const int32_t micros = static_cast<int32_t>(fsec / 1000U);
	date_t date {};
	timestamp_t ts {};
	if (!Date::TryFromDate(static_cast<int32_t>(year), static_cast<int32_t>(month), static_cast<int32_t>(day), date) ||
	    !Time::IsValidTime(static_cast<int32_t>(hour), static_cast<int32_t>(min), static_cast<int32_t>(sec), micros) ||
	    !Timestamp::TryFromDatetime(
	        date,
	        Time::FromTime(static_cast<int32_t>(hour), static_cast<int32_t>(min), static_cast<int32_t>(sec), micros),
	        ts) ||
	    !ts.IsFinite()) {
		ThrowConversionError(context, "<OCIDateTime>", "invalid OCI datetime value");
	}
	if (define_type == SQLT_TIMESTAMP_TZ) {
		sb1 tz_hour = 0;
		sb1 tz_min = 0;
		CheckOCIError(OCIDateTimeGetTimeZoneOffset(session, errhp, dt, &tz_hour, &tz_min), errhp,
		              "Failed to get OCI datetime timezone offset");
		const int64_t delta = (static_cast<int64_t>(tz_hour) * Interval::MICROS_PER_HOUR) +
		                      (static_cast<int64_t>(tz_min) * Interval::MICROS_PER_MINUTE);
		if (!TrySubtractOperator::Operation(ts.value, delta, ts.value) || !ts.IsFinite()) {
			ThrowConversionError(context, "<OCIDateTime>", "TIMESTAMP WITH TIME ZONE out of DuckDB range");
		}
	}
	return ts;
}

template <class T>
T DecodeOracleBinaryNumber(const uint8_t *bytes, ub2 len, uint8_t width, uint8_t scale,
                           const OracleConversionContext &context) {
	if (!bytes || len == 0 || len > 21) {
		ThrowConversionError(context, "<SQLT_NUM>", "invalid Oracle binary NUMBER length");
	}
	if (len == 1 && bytes[0] == 0x80U) {
		return static_cast<T>(0);
	}
	if ((len == 1 && bytes[0] == 0x00U) || (len == 2 && bytes[0] == 0xFFU && bytes[1] == 0x65U)) {
		ThrowConversionError(context, "<SQLT_NUM>", "non-finite Oracle NUMBER cannot be converted to DECIMAL");
	}

	bool is_negative = false;
	int32_t exp100 = 0;
	ub2 end_idx = len;
	if ((bytes[0] & 0x80U) != 0U) {
		is_negative = false;
		exp100 = static_cast<int32_t>(bytes[0] & 0x7FU) - 65;
	} else {
		is_negative = true;
		exp100 = static_cast<int32_t>((static_cast<uint8_t>(~bytes[0])) & 0x7FU) - 65;
		if (len > 1 && bytes[len - 1] == 0x66U) {
			end_idx = static_cast<ub2>(len - 1);
		}
	}

	if (end_idx <= 1) {
		return static_cast<T>(0);
	}

	const size_t k = static_cast<size_t>(end_idx - 1);
	std::array<uint8_t, 40> dec {};
	for (size_t i = 0; i < k; i++) {
		const uint8_t b = bytes[1 + i];
		uint8_t d = 0;
		if (!is_negative) {
			if (b < 1 || b > 100) {
				ThrowConversionError(context, "<SQLT_NUM>", "invalid Oracle binary NUMBER mantissa byte");
			}
			d = static_cast<uint8_t>(b - 1);
		} else {
			if (b < 2 || b > 101) {
				ThrowConversionError(context, "<SQLT_NUM>", "invalid Oracle binary NUMBER mantissa byte");
			}
			d = static_cast<uint8_t>(101 - b);
		}
		dec[2 * i] = static_cast<uint8_t>(d / 10);
		dec[(2 * i) + 1] = static_cast<uint8_t>(d % 10);
	}

	const size_t total_digits = 2 * k;
	size_t start = 0;
	while (start < total_digits && dec[start] == 0) {
		start++;
	}
	if (start == total_digits) {
		return static_cast<T>(0);
	}

	const int32_t n = static_cast<int32_t>(total_digits - start);
	const int32_t decimal_exp = 2 * (exp100 - static_cast<int32_t>(k - 1));
	const int32_t shift = decimal_exp + static_cast<int32_t>(scale);

	uhugeint_t mag(0);
	const uhugeint_t limit(static_cast<uint64_t>(Hugeint::POWERS_OF_TEN[width].upper),
	                       Hugeint::POWERS_OF_TEN[width].lower);
	if (shift < 0) {
		const int32_t drop = -shift;
		if (drop > n) {
			return static_cast<T>(0);
		}
		const int32_t keep = n - drop;
		if (keep > static_cast<int32_t>(width)) {
			ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision");
		}
		for (int32_t i = 0; i < keep; i++) {
			mag = (mag * uhugeint_t(10)) + uhugeint_t(dec[start + static_cast<size_t>(i)]);
		}
		if (dec[start + static_cast<size_t>(keep)] >= 5) {
			mag += uhugeint_t(1);
		}
	} else {
		if (n + shift > static_cast<int32_t>(width)) {
			ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision");
		}
		for (int32_t i = 0; i < n; i++) {
			mag = (mag * uhugeint_t(10)) + uhugeint_t(dec[start + static_cast<size_t>(i)]);
		}
		if (shift > 0) {
			mag *= uhugeint_t(static_cast<uint64_t>(Hugeint::POWERS_OF_TEN[shift].upper),
			                  Hugeint::POWERS_OF_TEN[shift].lower);
		}
	}

	if (mag >= limit) {
		ThrowConversionError(context, "<SQLT_NUM>", "DECIMAL value exceeds target precision");
	}
	if (mag == uhugeint_t(0)) {
		return static_cast<T>(0);
	}
	if constexpr (std::is_same_v<T, hugeint_t>) {
		const hugeint_t signed_val(static_cast<int64_t>(mag.upper), mag.lower);
		return is_negative ? -signed_val : signed_val;
	} else {
		const auto signed_val = static_cast<T>(mag.lower);
		return is_negative ? static_cast<T>(-signed_val) : signed_val;
	}
}

template <class T>
void PopulateBinaryDecimalColumn(Vector &output_vector, const OracleColumnBatch &batch) {
	if (!batch.return_lens) {
		throw InternalException("OracleColumnBatch missing return_lens for SQLT_NUM");
	}
	const auto width = DecimalType::GetWidth(batch.target_type);
	const auto scale = DecimalType::GetScale(batch.target_type);
	const auto stride = static_cast<size_t>(batch.element_size);
	auto *target_data = FlatVector::GetDataMutable<T>(output_vector);
	OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
	for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
		if (!batch.all_valid && batch.indicators[row_idx] == -1) {
			FlatVector::SetNull(output_vector, row_idx, true);
			continue;
		}
		const auto *bytes = reinterpret_cast<const uint8_t *>(batch.data + (static_cast<size_t>(row_idx) * stride));
		conversion_context.row_index = row_idx;
		target_data[row_idx] =
		    DecodeOracleBinaryNumber<T>(bytes, batch.return_lens[row_idx], width, scale, conversion_context);
	}
}

template <class T>
void PopulateDecimalColumn(Vector &output_vector, const OracleColumnBatch &batch) {
	const auto width = DecimalType::GetWidth(batch.target_type);
	const auto scale = DecimalType::GetScale(batch.target_type);
	const auto stride = static_cast<size_t>(batch.element_size);
	auto *target_data = FlatVector::GetDataMutable<T>(output_vector);
	OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
	for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
		if (!batch.all_valid && batch.indicators[row_idx] == -1) {
			FlatVector::SetNull(output_vector, row_idx, true);
			continue;
		}
		const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
		auto slice = TrimmedSlice(ptr, batch.return_lens[row_idx]);
		conversion_context.row_index = row_idx;
		target_data[row_idx] = ParseDecimalDirect<T>(slice, width, scale, conversion_context);
	}
}

template <class ElemT>
void ParseOracleVectorSlice(OracleSlice slice, vector<ElemT> &out, const OracleConversionContext &context) {
	out.clear();
	const char *p = slice.ptr;
	const char *end = p + slice.len;
	while (p < end && StringUtil::CharacterIsSpace(*p)) {
		p++;
	}
	while (end > p && StringUtil::CharacterIsSpace(*(end - 1))) {
		end--;
	}
	if (end - p < 2 || *p != '[' || *(end - 1) != ']') {
		ThrowConversionError(context, string(slice.ptr, slice.len), "expected VECTOR_SERIALIZE JSON array");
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
		return;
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
			ThrowConversionError(context, string(slice.ptr, slice.len), "empty VECTOR element");
		}
		double val = 0;
		const size_t tok_len = static_cast<size_t>(tok_end - tok_start);
		if (!TryCast::Operation<string_t, double>(string_t(tok_start, static_cast<uint32_t>(tok_len)), val)) {
			ThrowConversionError(context, string(slice.ptr, slice.len),
			                     "expected numeric VECTOR element: " + DisplayValue(string(tok_start, tok_len)));
		}
		if (!std::isfinite(val)) {
			ThrowConversionError(context, string(slice.ptr, slice.len),
			                     "NaN and Infinity are not supported for VECTOR reads");
		}
		if constexpr (std::is_same_v<ElemT, double>) {
			out.push_back(val);
		} else {
			const float fval = static_cast<float>(val);
			if (!std::isfinite(fval)) {
				ThrowConversionError(context, string(slice.ptr, slice.len),
				                     "VECTOR FLOAT element out of range: " + DisplayValue(string(tok_start, tok_len)));
			}
			out.push_back(fval);
		}
		if (p == end) {
			break;
		}
		p++;
	}
}

template <class ElemT>
void PopulateVectorListColumn(Vector &output_vector, const OracleColumnBatch &batch) {
	const auto stride = static_cast<size_t>(batch.element_size);
	auto *list_entries = FlatVector::GetDataMutable<list_entry_t>(output_vector);
	idx_t current_offset = ListVector::GetListSize(output_vector);
	idx_t capacity = ListVector::GetListCapacity(output_vector);
	vector<ElemT> row_values;
	OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
	for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
		if (!batch.all_valid && batch.indicators[row_idx] == -1) {
			FlatVector::SetNull(output_vector, row_idx, true);
			list_entries[row_idx] = list_entry_t {current_offset, 0};
			continue;
		}
		const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
		auto slice = RawSlice(ptr, batch.return_lens[row_idx]);
		conversion_context.row_index = row_idx;
		ParseOracleVectorSlice<ElemT>(slice, row_values, conversion_context);
		const idx_t elem_count = row_values.size();
		if (current_offset + elem_count > capacity) {
			capacity = MaxValue<idx_t>(current_offset + elem_count, MaxValue<idx_t>(capacity * 2, 64));
			ListVector::Reserve(output_vector, capacity);
		}
		if (!row_values.empty()) {
			auto *child_data = FlatVector::GetDataMutable<ElemT>(ListVector::GetChildMutable(output_vector));
			std::memcpy(child_data + current_offset, row_values.data(), row_values.size() * sizeof(ElemT));
		}
		list_entries[row_idx] = list_entry_t {current_offset, elem_count};
		current_offset += elem_count;
	}
	ListVector::SetListSize(output_vector, current_offset);
}

} // namespace

void PopulateOracleOutputColumn(ClientContext &context, Vector &output_vector, const OracleColumnBatch &batch) {
	if (batch.row_count == 0) {
		return;
	}
	const auto stride = static_cast<size_t>(batch.element_size);
	switch (batch.target_type.id()) {
	case LogicalTypeId::VARCHAR: {
		auto *target_data = FlatVector::GetDataMutable<string_t>(output_vector);
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = RawSlice(ptr, batch.return_lens[row_idx]);
			target_data[row_idx] = StringVector::AddString(output_vector, slice.ptr, slice.len);
		}
		break;
	}
	case LogicalTypeId::BLOB: {
		auto *target_data = FlatVector::GetDataMutable<string_t>(output_vector);
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = RawSlice(ptr, batch.return_lens[row_idx]);
			target_data[row_idx] =
			    StringVector::AddStringOrBlob(output_vector, string_t(slice.ptr, static_cast<uint32_t>(slice.len)));
		}
		break;
	}
	case LogicalTypeId::BIGINT: {
		if (batch.define_type == SQLT_INT) {
			PopulateBinaryScalarColumn<int64_t>(output_vector, batch);
			break;
		}
		auto *target_data = FlatVector::GetDataMutable<int64_t>(output_vector);
		OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, batch.return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseBigInt(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::FLOAT: {
		if (batch.define_type == SQLT_BFLOAT) {
			PopulateBinaryScalarColumn<float>(output_vector, batch);
			break;
		}
		auto *target_data = FlatVector::GetDataMutable<float>(output_vector);
		OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, batch.return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseFloat(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::DOUBLE: {
		if (batch.define_type == SQLT_BDOUBLE) {
			PopulateBinaryScalarColumn<double>(output_vector, batch);
			break;
		}
		auto *target_data = FlatVector::GetDataMutable<double>(output_vector);
		OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, batch.return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseDouble(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::DECIMAL: {
		if (batch.define_type == SQLT_NUM) {
			switch (batch.target_type.InternalType()) {
			case PhysicalType::INT16:
				PopulateBinaryDecimalColumn<int16_t>(output_vector, batch);
				break;
			case PhysicalType::INT32:
				PopulateBinaryDecimalColumn<int32_t>(output_vector, batch);
				break;
			case PhysicalType::INT64:
				PopulateBinaryDecimalColumn<int64_t>(output_vector, batch);
				break;
			case PhysicalType::INT128:
				PopulateBinaryDecimalColumn<hugeint_t>(output_vector, batch);
				break;
			default:
				throw InternalException("unsupported DECIMAL physical type");
			}
			break;
		}
		switch (batch.target_type.InternalType()) {
		case PhysicalType::INT16:
			PopulateDecimalColumn<int16_t>(output_vector, batch);
			break;
		case PhysicalType::INT32:
			PopulateDecimalColumn<int32_t>(output_vector, batch);
			break;
		case PhysicalType::INT64:
			PopulateDecimalColumn<int64_t>(output_vector, batch);
			break;
		case PhysicalType::INT128:
			PopulateDecimalColumn<hugeint_t>(output_vector, batch);
			break;
		default:
			throw InternalException("unsupported DECIMAL physical type");
		}
		break;
	}
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ: {
		auto *target_data = FlatVector::GetDataMutable<timestamp_t>(output_vector);
		OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type, 0};
		if (batch.define_type == SQLT_DAT) {
			for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
				if (!batch.all_valid && batch.indicators[row_idx] == -1) {
					FlatVector::SetNull(output_vector, row_idx, true);
					continue;
				}
				const auto *bytes =
				    reinterpret_cast<const uint8_t *>(batch.data + (static_cast<size_t>(row_idx) * stride));
				const ub2 len = batch.return_lens ? batch.return_lens[row_idx] : static_cast<ub2>(batch.element_size);
				conversion_context.row_index = row_idx;
				target_data[row_idx] = DecodeOracleBinaryDate(bytes, len, conversion_context);
			}
			break;
		}
		if (batch.define_type == SQLT_TIMESTAMP || batch.define_type == SQLT_TIMESTAMP_TZ ||
		    batch.define_type == SQLT_TIMESTAMP_LTZ) {
			if (!batch.datetime_ptrs) {
				throw InternalException("OracleColumnBatch missing datetime_ptrs for OCI datetime define");
			}
			for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
				if (!batch.all_valid && batch.indicators[row_idx] == -1) {
					FlatVector::SetNull(output_vector, row_idx, true);
					continue;
				}
				conversion_context.row_index = row_idx;
				target_data[row_idx] = DecodeOracleDateTime(batch.datetime_ptrs[row_idx], batch.define_type,
				                                            batch.session, batch.errhp, conversion_context);
			}
			break;
		}
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto slice = TrimmedSlice(ptr, batch.return_lens[row_idx]);
			conversion_context.row_index = row_idx;
			target_data[row_idx] = ParseTimestamp(slice, conversion_context);
		}
		break;
	}
	case LogicalTypeId::LIST: {
		if (ListType::GetChildType(batch.target_type).id() == LogicalTypeId::DOUBLE) {
			PopulateVectorListColumn<double>(output_vector, batch);
		} else {
			PopulateVectorListColumn<float>(output_vector, batch);
		}
		break;
	}
	case LogicalTypeId::GEOMETRY: {
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto value = ReadOracleString(ptr, batch.return_lens[row_idx]);
			try {
				output_vector.SetValue(row_idx, Value(value).CastAs(context, batch.target_type));
			} catch (const std::exception &ex) {
				OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type,
				                                            row_idx};
				throw InvalidInputException(
				    "%s: GEOMETRY conversion failed; load the spatial extension or verify valid WKT input. Value: "
				    "\"%s\". Cause: %s",
				    ConversionPrefix(conversion_context).c_str(), DisplayValue(value).c_str(), ex.what());
			}
		}
		break;
	}
	default: {
		for (idx_t row_idx = 0; row_idx < batch.row_count; row_idx++) {
			if (!batch.all_valid && batch.indicators[row_idx] == -1) {
				FlatVector::SetNull(output_vector, row_idx, true);
				continue;
			}
			const char *ptr = batch.data + (static_cast<size_t>(row_idx) * stride);
			auto value = ReadOracleString(ptr, batch.return_lens[row_idx]);
			try {
				output_vector.SetValue(row_idx, Value(value).DefaultCastAs(batch.target_type));
			} catch (const std::exception &ex) {
				OracleConversionContext conversion_context {batch.column_name, batch.oracle_type, batch.target_type,
				                                            row_idx};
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
