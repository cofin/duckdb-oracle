#include "oracle_type_registry.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"

namespace duckdb {

namespace {

string NormalizeTypeName(const OracleTypeMetadata &metadata) {
	auto type = metadata.oracle_data_type.empty() ? metadata.type_name : metadata.oracle_data_type;
	type = StringUtil::Upper(type);
	StringUtil::Trim(type);
	return type;
}

bool IsObjectTypeOwner(const OracleTypeMetadata &metadata) {
	if (metadata.type_owner.empty()) {
		return false;
	}
	auto owner = StringUtil::Upper(metadata.type_owner);
	return owner != "SYS" && owner != "MDSYS";
}

LogicalType NumberLogicalType(const OracleTypeMetadata &metadata, const OracleSettings &settings) {
	const auto scale = metadata.scale;
	if (!metadata.has_precision) {
		if (metadata.has_scale && scale >= 0 && scale <= 38) {
			return LogicalType::DECIMAL(38, static_cast<uint8_t>(scale));
		}
		return settings.number_as;
	}
	if (metadata.precision == 0 || metadata.precision > 38) {
		return settings.number_as;
	}
	const auto precision = static_cast<int32_t>(metadata.precision);
	if (!metadata.has_scale) {
		return LogicalType::DECIMAL(static_cast<uint8_t>(precision), 0);
	}
	if (scale < 0) {
		const auto width = precision - scale;
		return width <= 38 ? LogicalType::DECIMAL(static_cast<uint8_t>(width), 0) : settings.number_as;
	}
	if (scale > precision) {
		return scale <= 38 ? LogicalType::DECIMAL(static_cast<uint8_t>(scale), static_cast<uint8_t>(scale))
		                   : settings.number_as;
	}
	return LogicalType::DECIMAL(static_cast<uint8_t>(precision), static_cast<uint8_t>(scale));
}

ub2 BindTypeForDuckDBType(const LogicalType &type) {
	switch (type.id()) {
	case LogicalTypeId::TINYINT:
	case LogicalTypeId::SMALLINT:
	case LogicalTypeId::INTEGER:
	case LogicalTypeId::BIGINT:
	case LogicalTypeId::UTINYINT:
	case LogicalTypeId::USMALLINT:
	case LogicalTypeId::UINTEGER:
		return SQLT_INT;
	case LogicalTypeId::FLOAT:
	case LogicalTypeId::DOUBLE:
		return SQLT_BDOUBLE;
	case LogicalTypeId::DATE:
		return SQLT_ODT;
	case LogicalTypeId::BLOB:
		return SQLT_BIN;
	default:
		return SQLT_CHR;
	}
}

bool IsTemporalWriteInputType(const LogicalType &type) {
	switch (type.id()) {
	case LogicalTypeId::DATE:
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_TZ:
	case LogicalTypeId::TIMESTAMP_SEC:
	case LogicalTypeId::TIMESTAMP_MS:
	case LogicalTypeId::TIMESTAMP_NS:
		return true;
	default:
		return false;
	}
}

ub2 InferOciTypeFromMetadata(OracleTypeCategory category, const string &normalized_type) {
	switch (category) {
	case OracleTypeCategory::SPATIAL:
	case OracleTypeCategory::XML:
	case OracleTypeCategory::OBJECT:
		return SQLT_NTY;
	case OracleTypeCategory::VECTOR:
		return SQLT_VEC;
	case OracleTypeCategory::JSON:
		return SQLT_JSON;
	case OracleTypeCategory::LOB_BLOB:
		return SQLT_BLOB;
	case OracleTypeCategory::LOB_CLOB:
		return SQLT_CLOB;
	case OracleTypeCategory::RAW:
		return SQLT_BIN;
	case OracleTypeCategory::LONG_RAW:
		return SQLT_LBI;
	case OracleTypeCategory::LONG_TEXT:
		return SQLT_LNG;
	case OracleTypeCategory::ROW_ID:
		return SQLT_RDD;
	case OracleTypeCategory::NUMERIC:
		return SQLT_NUM;
	case OracleTypeCategory::FLOATING:
		if (normalized_type == "BINARY_FLOAT") {
			return SQLT_IBFLOAT;
		}
		if (normalized_type == "BINARY_DOUBLE") {
			return SQLT_IBDOUBLE;
		}
		return SQLT_NUM;
	case OracleTypeCategory::TIMESTAMP_TZ:
		return SQLT_TIMESTAMP_TZ;
	case OracleTypeCategory::TIMESTAMP_LTZ:
		return SQLT_TIMESTAMP_LTZ;
	case OracleTypeCategory::TEMPORAL:
		return normalized_type == "DATE" ? SQLT_DAT : SQLT_TIMESTAMP;
	case OracleTypeCategory::INTERVAL:
		return StringUtil::Contains(normalized_type, "YEAR") ? SQLT_INTERVAL_YM : SQLT_INTERVAL_DS;
	case OracleTypeCategory::STANDARD:
		if (normalized_type == "CHAR" || normalized_type == "NCHAR" || normalized_type == "NATIONAL CHAR" ||
		    normalized_type == "NATIONAL CHARACTER" || normalized_type == "CHARACTER") {
			return SQLT_AFC;
		}
		return SQLT_CHR;
	case OracleTypeCategory::BFILE:
		return SQLT_BFILE;
	case OracleTypeCategory::BOOLEAN:
		return SQLT_BOL;
	default:
		return SQLT_CHR;
	}
}

OracleTypeDecision Unsupported(OracleTypeCategory category, const string &normalized_type, const string &reason) {
	OracleTypeDecision decision;
	decision.category = category;
	decision.normalized_type = normalized_type;
	decision.supported = false;
	decision.unsupported_reason = reason;
	decision.duckdb_type = LogicalType::VARCHAR;
	decision.oci_type = InferOciTypeFromMetadata(category, normalized_type);
	decision.write_bind_type = SQLT_CHR;
	return decision;
}

OracleTypeDecision Supported(OracleTypeCategory category, const string &normalized_type, const LogicalType &duckdb_type,
                             bool needs_server_conversion, bool pushdown_eligible, ub1 charset_form = SQLCS_IMPLICIT) {
	OracleTypeDecision decision;
	decision.category = category;
	decision.normalized_type = normalized_type;
	decision.duckdb_type = duckdb_type;
	decision.supported = true;
	decision.needs_server_conversion = needs_server_conversion;
	decision.pushdown_eligible = pushdown_eligible;
	decision.oci_type = InferOciTypeFromMetadata(category, normalized_type);
	decision.write_bind_type = BindTypeForDuckDBType(duckdb_type);
	decision.charset_form = charset_form;
	return decision;
}

bool IsCharType(const string &type) {
	return type == "CHAR" || type == "NCHAR" || type == "VARCHAR2" || type == "NVARCHAR2" || type == "VARCHAR" ||
	       type == "NATIONAL CHARACTER" || type == "NATIONAL CHAR" || type == "NATIONAL CHAR VARYING" ||
	       type == "NATIONAL CHARACTER VARYING" || type == "CHARACTER";
}

bool IsNationalCharType(const string &type) {
	return type == "NCHAR" || type == "NVARCHAR2" || type == "NCLOB" || type == "NATIONAL CHAR" ||
	       type == "NATIONAL CHARACTER" || type == "NATIONAL CHAR VARYING" || type == "NATIONAL CHARACTER VARYING";
}

static bool IsTimestampType(const string &type) {
	return type == "TIMESTAMP" || StringUtil::StartsWith(type, "TIMESTAMP(");
}

static bool IsTimestampTZType(const string &type) {
	return type == "TIMESTAMP WITH TIME ZONE" ||
	       (StringUtil::Contains(type, "TIMESTAMP") && StringUtil::Contains(type, "WITH TIME ZONE") &&
	        !StringUtil::Contains(type, "LOCAL"));
}

static bool IsTimestampLTZType(const string &type) {
	return type == "TIMESTAMP WITH LOCAL TIME ZONE" ||
	       (StringUtil::Contains(type, "TIMESTAMP") && StringUtil::Contains(type, "LOCAL TIME ZONE"));
}

static bool IsIntervalType(const string &type) {
	return type == "INTERVAL YEAR TO MONTH" || type == "INTERVAL DAY TO SECOND" ||
	       StringUtil::StartsWith(type, "INTERVAL YEAR") || StringUtil::StartsWith(type, "INTERVAL DAY");
}

} // namespace

bool OracleTypeDecision::RequiresQueryRewrite(const OracleVersionInfo &version) const {
	if (!supported) {
		return false;
	}
	switch (category) {
	case OracleTypeCategory::SPATIAL:
	case OracleTypeCategory::XML:
	case OracleTypeCategory::VECTOR:
		return true;
	case OracleTypeCategory::JSON:
		return version.supports_json_type;
	default:
		return false;
	}
}

string OracleTypeDecision::ConversionExpression(const string &quoted_col, const OracleVersionInfo &version) const {
	switch (category) {
	case OracleTypeCategory::SPATIAL:
		return StringUtil::Format("SDO_UTIL.TO_WKTGEOMETRY(%s)", quoted_col.c_str());
	case OracleTypeCategory::VECTOR:
		return StringUtil::Format("VECTOR_SERIALIZE(%s RETURNING CLOB)", quoted_col.c_str());
	case OracleTypeCategory::JSON:
		if (version.supports_json_type) {
			return StringUtil::Format("JSON_SERIALIZE(%s RETURNING CLOB)", quoted_col.c_str());
		}
		return quoted_col;
	case OracleTypeCategory::XML:
		return StringUtil::Format("XMLSERIALIZE(CONTENT %s AS CLOB)", quoted_col.c_str());
	default:
		return quoted_col;
	}
}

string OracleTypeDecision::UnsupportedError(const OracleTypeMetadata &metadata) const {
	auto schema = metadata.schema_name.empty() ? "<query>" : StringUtil::Upper(metadata.schema_name);
	auto table = metadata.table_name.empty() ? "<result>" : StringUtil::Upper(metadata.table_name);
	auto column = metadata.column_name.empty() ? "<unknown>" : StringUtil::Upper(metadata.column_name);
	auto type = normalized_type.empty() ? NormalizeTypeName(metadata) : normalized_type;
	return StringUtil::Format("Unsupported Oracle type %s for %s.%s.%s: %s", type.c_str(), schema.c_str(),
	                          table.c_str(), column.c_str(), unsupported_reason.c_str());
}

OracleTypeDecision OracleTypeRegistry::ResolveMetadata(const OracleTypeMetadata &metadata,
                                                       const OracleSettings &settings) {
	auto type = NormalizeTypeName(metadata);
	if (type.empty()) {
		return Unsupported(OracleTypeCategory::UNKNOWN, "UNKNOWN", "metadata did not include an Oracle type name");
	}
	if (type == "SDO_GEOMETRY" || type == "MDSYS.SDO_GEOMETRY") {
		auto logical = settings.enable_spatial_types
		                   ? (metadata.srid > 0 ? LogicalType::GEOMETRY("EPSG:" + std::to_string(metadata.srid))
		                                        : LogicalType::GEOMETRY())
		                   : LogicalType::VARCHAR;
		return Supported(OracleTypeCategory::SPATIAL, type, logical, true, false);
	}
	if (type == "VECTOR" || StringUtil::StartsWith(type, "VECTOR(")) {
		if (StringUtil::Contains(type, "INT8") || StringUtil::Contains(type, "BINARY")) {
			return Unsupported(OracleTypeCategory::VECTOR, type,
			                   "VECTOR INT8 and BINARY formats are not supported by the DuckDB conversion path yet");
		}
		auto child_type = StringUtil::Contains(type, "FLOAT64") ? LogicalType::DOUBLE : LogicalType::FLOAT;
		return Supported(OracleTypeCategory::VECTOR, type, LogicalType::LIST(child_type), true, false);
	}
	if (type == "JSON") {
		return Supported(OracleTypeCategory::JSON, type, LogicalType::JSON(), true, false);
	}
	if (type == "XMLTYPE" || type == "SYS.XMLTYPE") {
		return Supported(OracleTypeCategory::XML, type, LogicalType::VARCHAR, true, false);
	}
	if (type == "BFILE") {
		return Unsupported(OracleTypeCategory::BFILE, type,
		                   "BFILE stores external file locators; reading file contents is not implemented");
	}
	if (type == "BLOB") {
		return Supported(OracleTypeCategory::LOB_BLOB, type, LogicalType::BLOB, false, false);
	}
	if (type == "CLOB" || type == "NCLOB") {
		const ub1 charset_form =
		    (type == "NCLOB" || metadata.charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;
		return Supported(OracleTypeCategory::LOB_CLOB, type, LogicalType::VARCHAR, false, false, charset_form);
	}
	if (type == "RAW" || StringUtil::StartsWith(type, "RAW(")) {
		return Supported(OracleTypeCategory::RAW, type, LogicalType::BLOB, false, false);
	}
	if (type == "LONG RAW") {
		return Supported(OracleTypeCategory::LONG_RAW, type, LogicalType::BLOB, false, false);
	}
	if (type == "LONG") {
		return Supported(OracleTypeCategory::LONG_TEXT, type, LogicalType::VARCHAR, false, false);
	}
	if (type == "ROWID" || type == "UROWID") {
		return Supported(OracleTypeCategory::ROW_ID, type, LogicalType::VARCHAR, false, false);
	}
	if (type == "BOOLEAN") {
		return Unsupported(OracleTypeCategory::BOOLEAN, type,
		                   "Oracle SQL BOOLEAN support is not wired to a DuckDB bool conversion yet");
	}
	if (type == "NUMBER") {
		auto logical = NumberLogicalType(metadata, settings);
		return Supported(OracleTypeCategory::NUMERIC, type, logical, false, logical.id() != LogicalTypeId::VARCHAR);
	}
	if (type == "BINARY_FLOAT") {
		return Supported(OracleTypeCategory::FLOATING, type, LogicalType::FLOAT, false, true);
	}
	if (type == "FLOAT" || type == "BINARY_DOUBLE") {
		return Supported(OracleTypeCategory::FLOATING, type, LogicalType::DOUBLE, false, true);
	}
	if (IsTimestampTZType(type)) {
		return Supported(OracleTypeCategory::TIMESTAMP_TZ, type, LogicalType::TIMESTAMP, false, true);
	}
	if (IsTimestampLTZType(type)) {
		return Supported(OracleTypeCategory::TIMESTAMP_LTZ, type, LogicalType::TIMESTAMP, false, true);
	}
	if (type == "DATE" || IsTimestampType(type)) {
		return Supported(OracleTypeCategory::TEMPORAL, type, LogicalType::TIMESTAMP, false, true);
	}
	if (IsIntervalType(type)) {
		return Supported(OracleTypeCategory::INTERVAL, type, LogicalType::VARCHAR, false, false);
	}
	if (IsCharType(type)) {
		const bool pushdown_eligible = (type != "CHAR" && type != "NCHAR" && type != "NATIONAL CHAR" &&
		                                type != "NATIONAL CHARACTER" && type != "CHARACTER");
		const ub1 charset_form =
		    (IsNationalCharType(type) || metadata.charset_form == SQLCS_NCHAR) ? SQLCS_NCHAR : SQLCS_IMPLICIT;
		const string normalized =
		    (type == "NATIONAL CHAR VARYING" || type == "NATIONAL CHARACTER VARYING") ? "NVARCHAR2" : type;
		return Supported(OracleTypeCategory::STANDARD, normalized, LogicalType::VARCHAR, false, pushdown_eligible,
		                 charset_form);
	}
	if (IsObjectTypeOwner(metadata)) {
		return Unsupported(OracleTypeCategory::OBJECT, type, "Oracle object/user-defined types are not supported");
	}
	return Unsupported(OracleTypeCategory::UNKNOWN, type, "no registry entry exists for this Oracle datatype");
}

OracleTypeDecision OracleTypeRegistry::ResolveOciDescribe(const OracleTypeMetadata &metadata,
                                                          const OracleSettings &settings) {
	if (!metadata.has_oci_type) {
		return ResolveMetadata(metadata, settings);
	}
	const bool is_nchar = (metadata.charset_form == SQLCS_NCHAR);
	const ub1 csform = is_nchar ? SQLCS_NCHAR : SQLCS_IMPLICIT;
	auto decision = [&]() -> OracleTypeDecision {
		switch (metadata.oci_type) {
		case SQLT_AFC:
			return Supported(OracleTypeCategory::STANDARD, is_nchar ? "NCHAR" : "CHAR", LogicalType::VARCHAR, false,
			                 false, csform);
		case SQLT_CHR:
		case SQLT_VCS:
		case SQLT_AVC:
			return Supported(OracleTypeCategory::STANDARD, is_nchar ? "NVARCHAR2" : "VARCHAR2", LogicalType::VARCHAR,
			                 false, true, csform);
		case SQLT_NUM:
		case SQLT_VNU: {
			if (metadata.has_precision && metadata.has_scale && metadata.scale == -127) {
				return Supported(OracleTypeCategory::FLOATING, "OCI FLOAT", LogicalType::DOUBLE, false, true);
			}
			auto logical = NumberLogicalType(metadata, settings);
			return Supported(OracleTypeCategory::NUMERIC, "OCI NUMBER", logical, false,
			                 logical.id() != LogicalTypeId::VARCHAR);
		}
		case SQLT_INT:
		case SQLT_UIN:
			return Supported(OracleTypeCategory::NUMERIC, "OCI INTEGER", LogicalType::BIGINT, false, true);
		case SQLT_BFLOAT:
		case SQLT_IBFLOAT:
			return Supported(OracleTypeCategory::FLOATING, "OCI FLOAT", LogicalType::FLOAT, false, true);
		case SQLT_FLT:
		case SQLT_BDOUBLE:
		case SQLT_IBDOUBLE:
			return Supported(OracleTypeCategory::FLOATING, "OCI FLOAT", LogicalType::DOUBLE, false, true);
		case SQLT_DAT:
		case SQLT_ODT:
		case SQLT_TIMESTAMP:
			return Supported(OracleTypeCategory::TEMPORAL, "OCI TIMESTAMP", LogicalType::TIMESTAMP, false, true);
		case SQLT_TIMESTAMP_TZ:
			return Supported(OracleTypeCategory::TIMESTAMP_TZ, "OCI TIMESTAMP WITH TIME ZONE", LogicalType::TIMESTAMP,
			                 false, true);
		case SQLT_TIMESTAMP_LTZ:
			return Supported(OracleTypeCategory::TIMESTAMP_LTZ, "OCI TIMESTAMP WITH LOCAL TIME ZONE",
			                 LogicalType::TIMESTAMP, false, true);
		case SQLT_INTERVAL_YM:
		case SQLT_INTERVAL_DS:
			return Supported(OracleTypeCategory::INTERVAL, "OCI INTERVAL", LogicalType::VARCHAR, false, false);
		case SQLT_CLOB:
			return Supported(OracleTypeCategory::LOB_CLOB, is_nchar ? "OCI NCLOB" : "OCI CLOB", LogicalType::VARCHAR,
			                 false, false, csform);
		case SQLT_BLOB:
		case SQLT_BIN:
			return Supported(OracleTypeCategory::LOB_BLOB, "OCI BLOB", LogicalType::BLOB, false, false);
		case SQLT_LBI:
			return Supported(OracleTypeCategory::LONG_RAW, "OCI LONG RAW", LogicalType::BLOB, false, false);
		case SQLT_LNG:
		case SQLT_LVC:
			return Supported(OracleTypeCategory::LONG_TEXT, "OCI LONG", LogicalType::VARCHAR, false, false);
		case SQLT_RDD:
			return Supported(OracleTypeCategory::ROW_ID, "OCI ROWID", LogicalType::VARCHAR, false, false);
		case SQLT_BFILE:
			return Unsupported(OracleTypeCategory::BFILE, "OCI BFILE",
			                   "BFILE stores external file locators; reading file contents is not implemented");
		case SQLT_JSON:
			return Supported(OracleTypeCategory::JSON, "OCI JSON", LogicalType::JSON(), true, false);
		case SQLT_VEC: {
			auto vec_type = NormalizeTypeName(metadata);
			if (StringUtil::Contains(vec_type, "INT8") || StringUtil::Contains(vec_type, "BINARY")) {
				return Unsupported(
				    OracleTypeCategory::VECTOR, vec_type.empty() ? "OCI VECTOR" : vec_type,
				    "VECTOR INT8 and BINARY formats are not supported by the DuckDB conversion path yet");
			}
			auto child_type = StringUtil::Contains(vec_type, "FLOAT64") ? LogicalType::DOUBLE : LogicalType::FLOAT;
			return Supported(OracleTypeCategory::VECTOR, "OCI VECTOR", LogicalType::LIST(child_type), true, false);
		}
		case SQLT_NTY:
		case SQLT_REF:
			if (!metadata.type_name.empty() || !metadata.oracle_data_type.empty()) {
				return ResolveMetadata(metadata, settings);
			}
			return Unsupported(OracleTypeCategory::OBJECT, "OCI OBJECT",
			                   "Oracle object/user-defined query results are not supported");
		case SQLT_BOL:
			return Unsupported(OracleTypeCategory::BOOLEAN, "OCI BOOLEAN",
			                   "Oracle SQL BOOLEAN support is not wired to a DuckDB bool conversion yet");
		default:
			return Unsupported(OracleTypeCategory::UNKNOWN,
			                   StringUtil::Format("OCI type %u", static_cast<unsigned>(metadata.oci_type)),
			                   "no registry entry exists for this OCI datatype");
		}
	}();
	decision.oci_type = metadata.oci_type;
	return decision;
}

OracleTypeDecision OracleTypeRegistry::ResolveWrite(OracleTypeDecision decision, const LogicalType &duckdb_type) {
	if (!decision.supported) {
		return decision;
	}
	decision.write_bind_type = BindTypeForDuckDBType(duckdb_type);
	if (IsTemporalWriteInputType(duckdb_type)) {
		if (decision.normalized_type == "DATE") {
			decision.write_bind_type = SQLT_ODT;
		} else if (decision.category == OracleTypeCategory::TEMPORAL) {
			decision.write_bind_type = SQLT_TIMESTAMP;
		} else if (decision.category == OracleTypeCategory::TIMESTAMP_TZ) {
			decision.write_bind_type = SQLT_TIMESTAMP_TZ;
		} else if (decision.category == OracleTypeCategory::TIMESTAMP_LTZ) {
			decision.write_bind_type = SQLT_TIMESTAMP_LTZ;
		}
	} else if (decision.duckdb_type.id() == LogicalTypeId::BIGINT && duckdb_type.IsIntegral()) {
		decision.write_bind_type = SQLT_INT;
	} else if (duckdb_type.id() == LogicalTypeId::FLOAT || duckdb_type.id() == LogicalTypeId::DOUBLE) {
		decision.write_bind_type =
		    (decision.normalized_type == "BINARY_FLOAT" || decision.normalized_type == "BINARY_DOUBLE") ? SQLT_BDOUBLE
		                                                                                                : SQLT_CHR;
	}
	return decision;
}

OracleTypeDecision OracleTypeRegistry::ResolveWrite(const OracleTypeMetadata &metadata, const LogicalType &duckdb_type,
                                                    const OracleSettings &settings) {
	return ResolveWrite(ResolveMetadata(metadata, settings), duckdb_type);
}

void OracleTypeRegistry::ValidateSupported(const OracleTypeDecision &decision, const OracleTypeMetadata &metadata) {
	if (!decision.supported) {
		throw InvalidInputException("%s", decision.UnsupportedError(metadata).c_str());
	}
}

ub4 ComputeOracleFetchBufferSize(OracleTypeCategory category, bool requires_query_rewrite, idx_t data_length,
                                 idx_t char_length) {
	static constexpr idx_t MAX_FETCH_BYTES = NumericLimits<ub2>::Maximum();
	static constexpr idx_t SCALAR_FLOOR_BYTES = 64;
	static constexpr idx_t DEFAULT_STRING_FALLBACK_BYTES = 4000;

	if (requires_query_rewrite || IsLargeOracleCategory(category)) {
		return static_cast<ub4>(MAX_FETCH_BYTES);
	}
	switch (category) {
	case OracleTypeCategory::NUMERIC:
	case OracleTypeCategory::FLOATING:
	case OracleTypeCategory::TEMPORAL:
	case OracleTypeCategory::TIMESTAMP_TZ:
	case OracleTypeCategory::TIMESTAMP_LTZ:
	case OracleTypeCategory::INTERVAL:
		return static_cast<ub4>(SCALAR_FLOOR_BYTES);
	case OracleTypeCategory::RAW:
	case OracleTypeCategory::ROW_ID:
		return static_cast<ub4>(MinValue<idx_t>(MaxValue<idx_t>(data_length, SCALAR_FLOOR_BYTES), MAX_FETCH_BYTES));
	case OracleTypeCategory::STANDARD: {
		auto scale4 = [](idx_t value) -> idx_t {
			return value >= (MAX_FETCH_BYTES / 4) + 1 ? MAX_FETCH_BYTES : (value * 4);
		};
		const idx_t raw = char_length > 0 ? MaxValue<idx_t>(scale4(char_length), data_length)
		                                  : (data_length > 0 ? scale4(data_length) : DEFAULT_STRING_FALLBACK_BYTES);
		return static_cast<ub4>(MinValue<idx_t>(MaxValue<idx_t>(raw, SCALAR_FLOOR_BYTES), MAX_FETCH_BYTES));
	}
	default:
		return static_cast<ub4>(
		    MinValue<idx_t>(MaxValue<idx_t>(data_length, DEFAULT_STRING_FALLBACK_BYTES), MAX_FETCH_BYTES));
	}
}

} // namespace duckdb
