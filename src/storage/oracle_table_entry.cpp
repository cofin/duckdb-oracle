#include "oracle_table_entry.hpp"
#include "oracle_connection_resolver.hpp"
#include "oracle_pushdown.hpp"
#include "oracle_table_function.hpp"
#include "oracle_type_conversion.hpp"
#include "oracle_utils.hpp"
#include "duckdb/catalog/catalog.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/parser/column_definition.hpp"
#include "duckdb/parser/constraints/list.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/parser/parsed_data/create_table_info.hpp"
#include "duckdb/storage/statistics/base_statistics.hpp"
#include "duckdb/storage/table_storage_info.hpp"
#include <cstdio>
#include <unordered_set>

namespace duckdb {

namespace {

struct TabColumnsLayout {
	idx_t table_name_idx;
	idx_t column_name_idx;
	idx_t data_type_idx;
	idx_t data_length_idx;
	idx_t data_precision_idx;
	idx_t data_scale_idx;
	idx_t nullable_idx;
	idx_t data_type_owner_idx;
	idx_t char_used_idx;
	idx_t char_length_idx;
	idx_t num_rows_idx;
	idx_t min_required_cols;

	static TabColumnsLayout ForQuery(bool has_owner_col) {
		const idx_t base = has_owner_col ? 1 : 0;
		return {base + 0, base + 1, base + 2, base + 3, base + 4,  base + 5,
		        base + 6, base + 7, base + 8, base + 9, base + 10, base + 10};
	}
};

struct GroupedTableRows {
	string owner;
	string table_name;
	vector<const std::vector<std::string> *> rows;
};

bool IsUppercaseIdentifier(const string &ident) {
	return !ident.empty() && StringUtil::Upper(ident) == ident;
}

string BuildIdentifierPredicate(const string &column, const string &value, bool is_upper, vector<string> &bind_values) {
	if (is_upper) {
		bind_values.push_back(value);
		return column + " = :" + std::to_string(bind_values.size());
	}
	bind_values.push_back(value);
	auto p1 = std::to_string(bind_values.size());
	bind_values.push_back(value);
	auto p2 = std::to_string(bind_values.size());
	return "(" + column + " = :" + p1 + " OR " + column + " = UPPER(:" + p2 + "))";
}

string FormatVectorTypeSpec(const string &dim_raw, const string &fmt_raw) {
	auto dim_str = dim_raw;
	StringUtil::Trim(dim_str);
	auto fmt_str = StringUtil::Upper(fmt_raw);
	StringUtil::Trim(fmt_str);
	if (dim_str.empty() && fmt_str.empty()) {
		return "";
	}
	return StringUtil::Format("VECTOR(%s, %s)", dim_str.empty() ? "*" : dim_str.c_str(),
	                          fmt_str.empty() ? "*" : fmt_str.c_str());
}

void TrackSpecialColumnTypes(const string &data_type, bool &has_spatial, bool &has_vector) {
	auto upper = StringUtil::Upper(data_type);
	if (upper == "SDO_GEOMETRY" || upper == "MDSYS.SDO_GEOMETRY") {
		has_spatial = true;
	} else if (upper == "VECTOR" || StringUtil::StartsWith(upper, "VECTOR(")) {
		has_vector = true;
	}
}

//! Query USER/ALL_SDO_GEOM_METADATA for SRID values of spatial columns in a table.
//! Returns a map of uppercase column_name -> SRID (0 if not found or query fails).
unordered_map<string, idx_t> LoadSpatialSRIDs(OracleConnection &conn, OracleCatalogState &state, const string &schema,
                                              const string &table) {
	unordered_map<string, idx_t> srid_map;
	try {
		vector<string> bind_values;
		string query;
		if (state.IsSessionUserOwner(schema)) {
			auto table_pred = BuildIdentifierPredicate("TABLE_NAME", table, IsUppercaseIdentifier(table), bind_values);
			query = "SELECT COLUMN_NAME, SRID FROM USER_SDO_GEOM_METADATA WHERE " + table_pred;
		} else {
			auto owner_pred = BuildIdentifierPredicate("OWNER", schema, IsUppercaseIdentifier(schema), bind_values);
			auto table_pred = BuildIdentifierPredicate("TABLE_NAME", table, IsUppercaseIdentifier(table), bind_values);
			query = "SELECT COLUMN_NAME, SRID FROM ALL_SDO_GEOM_METADATA WHERE " + owner_pred + " AND " + table_pred;
		}
		auto result = conn.QueryWithStringBinds(query, bind_values);
		for (auto &row : result.rows) {
			if (row.size() < 2) {
				continue;
			}
			auto col_name = StringUtil::Upper(row[0]);
			idx_t srid = 0;
			if (!row[1].empty()) {
				TryParseOracleMetadataIndex(row[1], srid);
			}
			srid_map[col_name] = srid;
		}
	} catch (...) {
	}
	return srid_map;
}

unordered_map<string, string> LoadVectorColumnTypes(OracleConnection &conn, OracleCatalogState &state,
                                                    const string &schema, const string &table) {
	unordered_map<string, string> vec_map;
	try {
		vector<string> bind_values;
		string query;
		if (state.IsSessionUserOwner(schema)) {
			auto table_pred = BuildIdentifierPredicate("table_name", table, IsUppercaseIdentifier(table), bind_values);
			query = "SELECT column_name, vector_dimension_count, vector_data_format FROM user_vec_columns WHERE " +
			        table_pred;
		} else {
			auto owner_pred = BuildIdentifierPredicate("owner", schema, IsUppercaseIdentifier(schema), bind_values);
			auto table_pred = BuildIdentifierPredicate("table_name", table, IsUppercaseIdentifier(table), bind_values);
			query = "SELECT column_name, vector_dimension_count, vector_data_format FROM all_vec_columns WHERE " +
			        owner_pred + " AND " + table_pred;
		}
		auto result = conn.QueryWithStringBinds(query, bind_values);
		for (auto &row : result.rows) {
			if (row.size() < 3 || row[0].empty()) {
				continue;
			}
			auto vec_spec = FormatVectorTypeSpec(row[1], row[2]);
			if (!vec_spec.empty()) {
				vec_map[StringUtil::Upper(row[0])] = std::move(vec_spec);
			}
		}
	} catch (...) {
	}
	return vec_map;
}

unordered_map<string, unordered_map<string, idx_t>>
LoadSchemaSpatialSRIDs(OracleConnection &conn, OracleCatalogState &state, const string &schema) {
	unordered_map<string, unordered_map<string, idx_t>> srid_map;
	try {
		OracleResult result;
		if (state.IsSessionUserOwner(schema)) {
			result = conn.Query("SELECT TABLE_NAME, COLUMN_NAME, SRID FROM USER_SDO_GEOM_METADATA");
		} else {
			vector<string> bind_values;
			auto owner_pred = BuildIdentifierPredicate("OWNER", schema, IsUppercaseIdentifier(schema), bind_values);
			result = conn.QueryWithStringBinds(
			    "SELECT TABLE_NAME, COLUMN_NAME, SRID FROM ALL_SDO_GEOM_METADATA WHERE " + owner_pred, bind_values);
		}
		for (auto &row : result.rows) {
			if (row.size() < 3 || row[0].empty() || row[1].empty()) {
				continue;
			}
			idx_t srid = 0;
			if (!row[2].empty()) {
				TryParseOracleMetadataIndex(row[2], srid);
			}
			srid_map[StringUtil::Upper(row[0])][StringUtil::Upper(row[1])] = srid;
		}
	} catch (...) {
	}
	return srid_map;
}

unordered_map<string, unordered_map<string, string>>
LoadSchemaVectorColumnTypes(OracleConnection &conn, OracleCatalogState &state, const string &schema) {
	unordered_map<string, unordered_map<string, string>> vec_map;
	try {
		OracleResult result;
		if (state.IsSessionUserOwner(schema)) {
			result = conn.Query("SELECT table_name, column_name, vector_dimension_count, vector_data_format "
			                    "FROM user_vec_columns");
		} else {
			vector<string> bind_values;
			auto owner_pred = BuildIdentifierPredicate("owner", schema, IsUppercaseIdentifier(schema), bind_values);
			result =
			    conn.QueryWithStringBinds("SELECT table_name, column_name, vector_dimension_count, vector_data_format "
			                              "FROM all_vec_columns WHERE " +
			                                  owner_pred,
			                              bind_values);
		}
		for (auto &row : result.rows) {
			if (row.size() < 4 || row[0].empty() || row[1].empty()) {
				continue;
			}
			auto vec_spec = FormatVectorTypeSpec(row[2], row[3]);
			if (!vec_spec.empty()) {
				vec_map[StringUtil::Upper(row[0])][StringUtil::Upper(row[1])] = std::move(vec_spec);
			}
		}
	} catch (...) {
	}
	return vec_map;
}

void BuildTableColumnsFromRows(const OracleSettings &settings, const string &owner, const string &table,
                               const vector<const std::vector<std::string> *> &table_rows,
                               const TabColumnsLayout &layout, const unordered_map<string, idx_t> *srid_map,
                               const unordered_map<string, string> *vec_map, vector<ColumnDefinition> &columns,
                               vector<OracleColumnMetadata> &metadata, vector<idx_t> &not_null_columns,
                               optional_idx &out_estimated_rows) {
	if (!table_rows.empty() && table_rows[0]->size() > layout.num_rows_idx) {
		idx_t parsed_rows = 0;
		if (TryParseOracleMetadataIndex((*table_rows[0])[layout.num_rows_idx], parsed_rows) && parsed_rows > 0) {
			out_estimated_rows = parsed_rows;
		}
	}

	for (const auto *row_ptr : table_rows) {
		const auto &row = *row_ptr;
		if (row.size() < layout.min_required_cols) {
			continue;
		}
		const auto &col_name = row[layout.column_name_idx];
		auto data_type = row[layout.data_type_idx];
		auto upper_col = StringUtil::Upper(col_name);
		if (vec_map != nullptr && StringUtil::Upper(data_type) == "VECTOR") {
			auto vec_it = vec_map->find(upper_col);
			if (vec_it != vec_map->end()) {
				data_type = vec_it->second;
			}
		}

		idx_t data_len = 0;
		TryParseOracleMetadataIndex(row[layout.data_length_idx], data_len);
		idx_t precision = 0;
		bool has_precision = TryParseOracleMetadataIndex(row[layout.data_precision_idx], precision) && precision > 0;
		int32_t scale = 0;
		bool has_scale = TryParseOracleMetadataInt(row[layout.data_scale_idx], scale);
		idx_t char_len = 0;
		TryParseOracleMetadataIndex(row[layout.char_length_idx], char_len);

		OracleTypeMetadata type_metadata;
		type_metadata.schema_name = owner;
		type_metadata.table_name = table;
		type_metadata.column_name = col_name;
		type_metadata.oracle_data_type = data_type;
		type_metadata.data_length = data_len;
		type_metadata.precision = precision;
		type_metadata.has_precision = has_precision;
		type_metadata.scale = scale;
		type_metadata.has_scale = has_scale;
		type_metadata.type_owner = row[layout.data_type_owner_idx];
		type_metadata.char_used = row[layout.char_used_idx] == "C";
		type_metadata.char_length = char_len;

		auto decision = OracleTypeRegistry::ResolveMetadata(type_metadata, settings);
		OracleTypeRegistry::ValidateSupported(decision, type_metadata);
		type_metadata.srid = 0;
		if (srid_map != nullptr && decision.category == OracleTypeCategory::SPATIAL) {
			auto it = srid_map->find(upper_col);
			if (it != srid_map->end()) {
				type_metadata.srid = it->second;
				decision = OracleTypeRegistry::ResolveMetadata(type_metadata, settings);
				OracleTypeRegistry::ValidateSupported(decision, type_metadata);
			}
		}

		const bool is_nullable = (row[layout.nullable_idx] != "N");

		OracleColumnMetadata meta;
		meta.column_name = col_name;
		meta.oracle_data_type = data_type;
		meta.schema_name = owner;
		meta.table_name = table;
		meta.srid = type_metadata.srid;
		meta.data_length = data_len;
		meta.char_length = char_len;
		meta.charset_form = decision.charset_form;
		meta.oci_type = decision.oci_type;
		meta.nullable = is_nullable;
		meta.decision = decision;

		if (!is_nullable) {
			not_null_columns.push_back(columns.size());
		}

		ColumnDefinition col_def(Identifier(col_name), decision.duckdb_type);
		columns.push_back(std::move(col_def));
		metadata.push_back(std::move(meta));
	}
}

void LoadColumns(OracleCatalogState &state, string &schema, string &table, vector<ColumnDefinition> &columns,
                 vector<OracleColumnMetadata> &metadata, vector<idx_t> &not_null_columns,
                 optional_idx &out_estimated_rows) {
	OracleConnection conn;
	conn.Connect(state.connection_string, state.wallet_path, state.settings);

	const bool use_user_views = state.IsSessionUserOwner(schema);
	const bool table_upper = IsUppercaseIdentifier(table);
	const auto layout = TabColumnsLayout::ForQuery(!use_user_views);

	OracleResult result;
	if (use_user_views) {
		vector<string> bind_values;
		auto table_pred = BuildIdentifierPredicate("c.table_name", table, table_upper, bind_values);
		string order_sql;
		if (table_upper) {
			order_sql = "ORDER BY c.table_name, c.column_id";
		} else {
			bind_values.push_back(table);
			auto p1 = std::to_string(bind_values.size());
			bind_values.push_back(table);
			auto p2 = std::to_string(bind_values.size());
			order_sql = StringUtil::Format(
			    "ORDER BY CASE WHEN c.table_name = :%s THEN 0 WHEN c.table_name = UPPER(:%s) THEN 1 ELSE 2 END, "
			    "c.table_name, c.column_id",
			    p1.c_str(), p2.c_str());
		}
		auto query =
		    StringUtil::Format("SELECT c.table_name, c.column_name, c.data_type, c.data_length, c.data_precision, "
		                       "c.data_scale, c.nullable, c.data_type_owner, c.char_used, c.char_length, t.num_rows "
		                       "FROM user_tab_columns c "
		                       "LEFT JOIN user_tables t ON t.table_name = c.table_name "
		                       "WHERE %s %s",
		                       table_pred.c_str(), order_sql.c_str());
		result = conn.QueryWithStringBinds(query, bind_values);
	} else {
		const bool schema_upper = IsUppercaseIdentifier(schema);
		vector<string> bind_values;
		auto owner_pred = BuildIdentifierPredicate("c.owner", schema, schema_upper, bind_values);
		auto table_pred = BuildIdentifierPredicate("c.table_name", table, table_upper, bind_values);
		vector<string> order_terms;
		if (!schema_upper) {
			bind_values.push_back(schema);
			auto p1 = std::to_string(bind_values.size());
			bind_values.push_back(schema);
			auto p2 = std::to_string(bind_values.size());
			order_terms.push_back(StringUtil::Format(
			    "CASE WHEN c.owner = :%s THEN 0 WHEN c.owner = UPPER(:%s) THEN 1 ELSE 2 END", p1.c_str(), p2.c_str()));
		}
		if (!table_upper) {
			bind_values.push_back(table);
			auto p3 = std::to_string(bind_values.size());
			bind_values.push_back(table);
			auto p4 = std::to_string(bind_values.size());
			order_terms.push_back(
			    StringUtil::Format("CASE WHEN c.table_name = :%s THEN 0 WHEN c.table_name = UPPER(:%s) THEN 1 ELSE 2 "
			                       "END",
			                       p3.c_str(), p4.c_str()));
		}
		order_terms.push_back("c.owner");
		order_terms.push_back("c.table_name");
		order_terms.push_back("c.column_id");
		auto query = StringUtil::Format(
		    "SELECT c.owner, c.table_name, c.column_name, c.data_type, c.data_length, c.data_precision, "
		    "c.data_scale, c.nullable, c.data_type_owner, c.char_used, c.char_length, t.num_rows "
		    "FROM all_tab_columns c "
		    "LEFT JOIN all_tables t ON t.owner = c.owner AND t.table_name = c.table_name "
		    "WHERE %s AND %s "
		    "ORDER BY %s",
		    owner_pred.c_str(), table_pred.c_str(), StringUtil::Join(order_terms, ", ").c_str());
		result = conn.QueryWithStringBinds(query, bind_values);
	}

	if (result.rows.empty() || result.rows[0].size() <= layout.table_name_idx) {
		return;
	}

	const string best_owner = use_user_views ? state.GetSessionUser() : result.rows[0][0];
	const string best_table = result.rows[0][layout.table_name_idx];
	schema = best_owner;
	table = best_table;

	vector<const std::vector<std::string> *> table_rows;
	table_rows.reserve(result.rows.size());
	bool has_spatial = false;
	bool has_vector = false;
	for (const auto &row : result.rows) {
		if (row.size() <= layout.data_type_idx) {
			continue;
		}
		if ((!use_user_views && row[0] != best_owner) || row[layout.table_name_idx] != best_table) {
			continue;
		}
		TrackSpecialColumnTypes(row[layout.data_type_idx], has_spatial, has_vector);
		table_rows.push_back(&row);
	}

	unordered_map<string, idx_t> srid_map;
	if (has_spatial) {
		srid_map = LoadSpatialSRIDs(conn, state, best_owner, best_table);
	}
	unordered_map<string, string> vec_map;
	if (has_vector) {
		vec_map = LoadVectorColumnTypes(conn, state, best_owner, best_table);
	}

	BuildTableColumnsFromRows(state.settings, best_owner, best_table, table_rows, layout,
	                          has_spatial ? &srid_map : nullptr, has_vector ? &vec_map : nullptr, columns, metadata,
	                          not_null_columns, out_estimated_rows);
}

unique_ptr<OracleTableEntry> MakeTableEntry(Catalog &catalog, SchemaCatalogEntry &schema,
                                            shared_ptr<OracleCatalogState> state, const string &resolved_schema,
                                            const string &resolved_table, const string &duckdb_entry_name,
                                            const vector<ColumnDefinition> &cols, vector<OracleColumnMetadata> metadata,
                                            const vector<idx_t> &not_null_columns, optional_idx estimated_rows) {
	auto info = make_uniq<CreateTableInfo>();
	info->SetSchema(schema.name);
	info->SetTableName(Identifier(duckdb_entry_name.empty() ? resolved_table : duckdb_entry_name));
	for (const auto &col : cols) {
		info->columns.AddColumn(col.Copy());
	}
	for (auto col_idx : not_null_columns) {
		info->constraints.push_back(make_uniq<NotNullConstraint>(LogicalIndex(col_idx)));
	}
	info->on_conflict = OnCreateConflict::IGNORE_ON_CONFLICT;
	return make_uniq<OracleTableEntry>(catalog, schema, std::move(info), std::move(state), resolved_schema,
	                                   resolved_table, std::move(metadata), estimated_rows);
}

unique_ptr<BaseStatistics> OracleTableScanStatistics(ClientContext &context, const FunctionData *bind_data,
                                                     column_t column_index) {
	if (!bind_data) {
		return nullptr;
	}
	const auto &oracle_bind = bind_data->Cast<OracleBindData>();
	if (!oracle_bind.table_entry) {
		return nullptr;
	}
	return oracle_bind.table_entry.get_mutable()->GetStatistics(context, column_index);
}

} // namespace

OracleTableEntry::OracleTableEntry(Catalog &catalog, SchemaCatalogEntry &schema, unique_ptr<CreateTableInfo> info,
                                   shared_ptr<OracleCatalogState> state, const string &schema_name,
                                   const string &table_name, vector<OracleColumnMetadata> metadata,
                                   optional_idx estimated_rows_p)
    : TableCatalogEntry(catalog, schema, *info), columns(std::move(info->columns)), state(std::move(state)),
      schema_name(schema_name), table_name(table_name), column_metadata(std::move(metadata)),
      estimated_rows(estimated_rows_p) {
}

TableFunction OracleTableEntry::GetScanFunction(ClientContext &context, unique_ptr<FunctionData> &bind_data) {
	vector<LogicalType> return_types;
	vector<string> names;
	for (auto &col : columns.Physical()) {
		return_types.push_back(col.Type());
		names.push_back(col.Name().GetIdentifierName());
	}

	auto quoted_schema = KeywordHelper::WriteQuotedAndEscaped(schema_name, '"');
	auto quoted_table = KeywordHelper::WriteQuotedAndEscaped(table_name, '"');

	auto resolved = ResolveOracleConnection(context, state->connection_string, state.get(), false, "oracle_scan");
	const auto version_info = state->GetVersionInfo();

	string column_list;
	vector<string> select_exprs;
	select_exprs.reserve(names.size());
	idx_t col_idx = 0;
	for (auto &col : columns.Physical()) {
		if (col_idx > 0) {
			column_list += ", ";
		}

		auto quoted_col = KeywordHelper::WriteQuotedAndEscaped(col.Name().GetIdentifierName(), '"');
		string expr = quoted_col;

		if (col_idx < column_metadata.size()) {
			const auto &meta = column_metadata[col_idx];
			if (meta.RequiresQueryRewrite(version_info)) {
				auto converted = meta.ConversionExpression(quoted_col, version_info);
				expr = StringUtil::Format("%s AS %s", converted.c_str(), quoted_col.c_str());
			}
		}
		column_list += expr;
		select_exprs.push_back(std::move(expr));
		col_idx++;
	}

	auto direct_from_sql = StringUtil::Format("%s.%s", quoted_schema.c_str(), quoted_table.c_str());
	auto query = StringUtil::Format("SELECT %s FROM %s", column_list.c_str(), direct_from_sql.c_str());

	auto oracle_bind = make_uniq<OracleBindData>();
	oracle_bind->connection_string = std::move(resolved.connection_string);
	oracle_bind->wallet_path = std::move(resolved.wallet_path);
	oracle_bind->settings = std::move(resolved.settings);
	oracle_bind->direct_from_sql = std::move(direct_from_sql);
	oracle_bind->direct_select_list_sql = std::move(column_list);
	oracle_bind->base_query = query;
	oracle_bind->query = std::move(query);
	oracle_bind->column_names = names;
	oracle_bind->original_names = std::move(names);
	oracle_bind->original_types = std::move(return_types);
	oracle_bind->converted_select_exprs = std::move(select_exprs);
	oracle_bind->table_entry = *this;
	oracle_bind->estimated_rows = estimated_rows;
	oracle_bind->schema_name = schema_name;
	oracle_bind->table_name = table_name;
	oracle_bind->is_base_table = estimated_rows.IsValid();
	oracle_bind->owner_is_session_user = state && state->IsSessionUserOwner(schema_name);
	oracle_bind->catalog_state = state;

	const idx_t col_count = oracle_bind->column_names.size();
	oracle_bind->oracle_type_names.reserve(col_count);
	oracle_bind->pushdown_eligible.reserve(col_count);
	oracle_bind->oci_types.reserve(col_count);
	oracle_bind->oci_sizes.reserve(col_count);
	oracle_bind->charset_forms.reserve(col_count);

	for (idx_t i = 0; i < col_count; i++) {
		if (i < column_metadata.size()) {
			const auto &meta = column_metadata[i];
			const bool rewrites = meta.RequiresQueryRewrite(version_info);
			oracle_bind->original_types[i] = meta.decision.duckdb_type;
			oracle_bind->oracle_type_names.push_back(
			    meta.decision.normalized_type.empty() ? meta.oracle_data_type : meta.decision.normalized_type);
			oracle_bind->pushdown_eligible.push_back(meta.decision.pushdown_eligible && !rewrites);
			oracle_bind->oci_types.push_back(rewrites ? SQLT_CLOB : meta.oci_type);
			oracle_bind->oci_sizes.push_back(
			    ComputeOracleFetchBufferSize(meta.Category(), rewrites, meta.data_length, meta.char_length));
			oracle_bind->charset_forms.push_back(rewrites ? SQLCS_IMPLICIT : meta.charset_form);
		} else {
			oracle_bind->oracle_type_names.emplace_back();
			oracle_bind->pushdown_eligible.push_back(false);
			oracle_bind->oci_types.push_back(SQLT_CHR);
			oracle_bind->oci_sizes.push_back(4000);
			oracle_bind->charset_forms.push_back(SQLCS_IMPLICIT);
		}
	}

	if (OracleDebugEnabled() || oracle_bind->settings.debug_show_queries) {
		std::fprintf(stderr, "[oracle] bind (cached metadata): %s\n", oracle_bind->query.c_str());
	}

	bind_data = std::move(oracle_bind);

	TableFunction tf({}, OracleQueryFunction, nullptr, OracleInitGlobal, OracleInitLocal);
	tf.filter_pushdown = true;
	tf.filter_prune = false;
	tf.supports_pushdown_type = OracleSupportsPushdownType;
	tf.global_initialization = TableFunctionInitialization::INITIALIZE_ON_EXECUTE;
	tf.pushdown_complex_filter = OraclePushdownComplexFilter;
	tf.projection_pushdown = true;
	tf.statistics = OracleTableScanStatistics;
	tf.get_bind_info = OracleGetBindInfo;
	tf.get_table_entry = OracleGetTableEntry;
	tf.cardinality = OracleCardinality;
	tf.to_string = OracleToString;
	tf.name = Identifier(table_name);
	return tf;
}

TableStorageInfo OracleTableEntry::GetStorageInfo(ClientContext &) {
	TableStorageInfo info;
	if (estimated_rows.IsValid()) {
		info.cardinality = estimated_rows.GetIndex();
	}
	return info;
}

unique_ptr<BaseStatistics> OracleTableEntry::GetStatistics(ClientContext &, column_t column_id) {
	if (column_id == COLUMN_IDENTIFIER_ROW_ID || column_id >= column_metadata.size()) {
		return nullptr;
	}
	const auto &meta = column_metadata[column_id];
	if (meta.nullable) {
		return nullptr;
	}
	auto stats = BaseStatistics::CreateUnknown(meta.decision.duckdb_type);
	stats.Set(StatsInfo::CANNOT_HAVE_NULL_VALUES);
	return stats.ToUnique();
}

unique_ptr<OracleTableEntry> OracleTableEntry::Create(Catalog &catalog, SchemaCatalogEntry &schema,
                                                      const string &schema_name, const string &table_name,
                                                      shared_ptr<OracleCatalogState> state,
                                                      const string &duckdb_entry_name) {
	string resolved_schema = schema_name;
	string resolved_table = table_name;
	vector<ColumnDefinition> cols;
	vector<OracleColumnMetadata> metadata;
	vector<idx_t> not_null_columns;
	optional_idx estimated_rows;
	LoadColumns(*state, resolved_schema, resolved_table, cols, metadata, not_null_columns, estimated_rows);
	if (cols.empty()) {
		bool found = false;
		auto syn = state->ResolveSynonym(schema_name, table_name, found);
		if (found) {
			resolved_schema = syn.first;
			resolved_table = syn.second;
			LoadColumns(*state, resolved_schema, resolved_table, cols, metadata, not_null_columns, estimated_rows);
		}
	}
	if (cols.empty()) {
		return nullptr;
	}
	return MakeTableEntry(catalog, schema, std::move(state), resolved_schema, resolved_table, duckdb_entry_name, cols,
	                      std::move(metadata), not_null_columns, estimated_rows);
}

vector<unique_ptr<OracleTableEntry>> OracleTableEntry::CreateBulk(Catalog &catalog, SchemaCatalogEntry &schema,
                                                                  const string &oracle_schema,
                                                                  const vector<string> &object_names,
                                                                  const shared_ptr<OracleCatalogState> &state,
                                                                  case_insensitive_set_t &unresolvable_entries) {
	if (object_names.empty()) {
		return {};
	}

	std::unordered_set<string> requested(object_names.begin(), object_names.end());

	OracleConnection conn;
	conn.Connect(state->connection_string, state->wallet_path, state->settings);

	const bool use_user_views = state->IsSessionUserOwner(oracle_schema);
	const auto layout = TabColumnsLayout::ForQuery(!use_user_views);

	OracleResult result;
	if (use_user_views) {
		result = conn.Query("SELECT c.table_name, c.column_name, c.data_type, c.data_length, c.data_precision, "
		                    "c.data_scale, c.nullable, c.data_type_owner, c.char_used, c.char_length, t.num_rows "
		                    "FROM user_tab_columns c "
		                    "LEFT JOIN user_tables t ON t.table_name = c.table_name "
		                    "ORDER BY c.table_name, c.column_id");
	} else {
		const bool schema_upper = IsUppercaseIdentifier(oracle_schema);
		vector<string> bind_values;
		auto owner_pred = BuildIdentifierPredicate("c.owner", oracle_schema, schema_upper, bind_values);
		string order_sql;
		if (schema_upper) {
			order_sql = "ORDER BY c.owner, c.table_name, c.column_id";
		} else {
			bind_values.push_back(oracle_schema);
			auto p1 = std::to_string(bind_values.size());
			bind_values.push_back(oracle_schema);
			auto p2 = std::to_string(bind_values.size());
			order_sql = StringUtil::Format(
			    "ORDER BY CASE WHEN c.owner = :%s THEN 0 WHEN c.owner = UPPER(:%s) THEN 1 ELSE 2 END, "
			    "c.owner, c.table_name, c.column_id",
			    p1.c_str(), p2.c_str());
		}
		auto query = StringUtil::Format(
		    "SELECT c.owner, c.table_name, c.column_name, c.data_type, c.data_length, c.data_precision, "
		    "c.data_scale, c.nullable, c.data_type_owner, c.char_used, c.char_length, t.num_rows "
		    "FROM all_tab_columns c "
		    "LEFT JOIN all_tables t ON t.owner = c.owner AND t.table_name = c.table_name "
		    "WHERE %s %s",
		    owner_pred.c_str(), order_sql.c_str());
		result = conn.QueryWithStringBinds(query, bind_values);
	}

	if (result.rows.empty() || result.rows[0].size() <= layout.table_name_idx) {
		return {};
	}

	const string preferred_owner = use_user_views ? state->GetSessionUser() : result.rows[0][0];

	vector<GroupedTableRows> grouped_tables;
	unordered_map<string, idx_t> table_group_idx;
	bool has_any_spatial = false;
	bool has_any_vector = false;
	for (const auto &row : result.rows) {
		if (row.size() < layout.min_required_cols) {
			continue;
		}
		const string &row_owner = use_user_views ? preferred_owner : row[0];
		if (!use_user_views && row_owner != preferred_owner) {
			continue;
		}
		const string &row_table = row[layout.table_name_idx];
		if (requested.find(row_table) == requested.end()) {
			continue;
		}
		TrackSpecialColumnTypes(row[layout.data_type_idx], has_any_spatial, has_any_vector);
		auto it = table_group_idx.find(row_table);
		if (it == table_group_idx.end()) {
			table_group_idx.emplace(row_table, grouped_tables.size());
			grouped_tables.push_back(GroupedTableRows {row_owner, row_table, {&row}});
		} else {
			grouped_tables[it->second].rows.push_back(&row);
		}
	}

	unordered_map<string, unordered_map<string, idx_t>> schema_srid_map;
	if (has_any_spatial) {
		schema_srid_map = LoadSchemaSpatialSRIDs(conn, *state, preferred_owner);
	}
	unordered_map<string, unordered_map<string, string>> schema_vec_map;
	if (has_any_vector) {
		schema_vec_map = LoadSchemaVectorColumnTypes(conn, *state, preferred_owner);
	}

	vector<unique_ptr<OracleTableEntry>> created;
	created.reserve(grouped_tables.size());
	for (const auto &group : grouped_tables) {
		const auto upper_table = StringUtil::Upper(group.table_name);
		const unordered_map<string, idx_t> *table_srid_map = nullptr;
		if (has_any_spatial) {
			auto it = schema_srid_map.find(upper_table);
			if (it != schema_srid_map.end()) {
				table_srid_map = &it->second;
			}
		}
		const unordered_map<string, string> *table_vec_map = nullptr;
		if (has_any_vector) {
			auto it = schema_vec_map.find(upper_table);
			if (it != schema_vec_map.end()) {
				table_vec_map = &it->second;
			}
		}
		try {
			vector<ColumnDefinition> cols;
			vector<OracleColumnMetadata> metadata;
			vector<idx_t> not_null_columns;
			optional_idx estimated_rows;
			BuildTableColumnsFromRows(state->settings, group.owner, group.table_name, group.rows, layout,
			                          table_srid_map, table_vec_map, cols, metadata, not_null_columns, estimated_rows);
			if (cols.empty()) {
				continue;
			}
			created.push_back(MakeTableEntry(catalog, schema, state, group.owner, group.table_name, group.table_name,
			                                 cols, std::move(metadata), not_null_columns, estimated_rows));
		} catch (const Exception &) {
			unresolvable_entries.insert(group.table_name);
		}
	}
	return created;
}

} // namespace duckdb
