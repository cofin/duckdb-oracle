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
#include "duckdb/storage/table_storage_info.hpp"
#include <cstdio>

namespace duckdb {

namespace {

//! Query ALL_SDO_GEOM_METADATA for SRID values of spatial columns in a table
//! Returns a map of uppercase column_name -> SRID (0 if not found or query fails)
unordered_map<string, idx_t> LoadSpatialSRIDs(OracleCatalogState &state, const string &schema, const string &table) {
	unordered_map<string, idx_t> srid_map;
	try {
		auto query = "SELECT COLUMN_NAME, SRID FROM ALL_SDO_GEOM_METADATA "
		             "WHERE (OWNER = :1 OR OWNER = UPPER(:2)) "
		             "AND (TABLE_NAME = :3 OR TABLE_NAME = UPPER(:4))";
		auto result = state.ExecuteMetadataQueryWithStringBinds(query, {schema, schema, table, table});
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

unordered_map<string, string> LoadVectorColumnTypes(OracleCatalogState &state, const string &schema,
                                                    const string &table) {
	unordered_map<string, string> vec_map;
	try {
		auto query = "SELECT column_name, vector_dimension_count, vector_data_format "
		             "FROM all_vec_columns "
		             "WHERE (owner = :1 OR owner = UPPER(:2)) "
		             "AND (table_name = :3 OR table_name = UPPER(:4))";
		auto result = state.ExecuteMetadataQueryWithStringBinds(query, {schema, schema, table, table});
		for (auto &row : result.rows) {
			if (row.size() < 3 || row[0].empty()) {
				continue;
			}
			auto col_name = StringUtil::Upper(row[0]);
			auto dim_str = row[1];
			StringUtil::Trim(dim_str);
			auto fmt_str = StringUtil::Upper(row[2]);
			StringUtil::Trim(fmt_str);
			if (!dim_str.empty() || !fmt_str.empty()) {
				vec_map[col_name] = StringUtil::Format("VECTOR(%s, %s)", dim_str.empty() ? "*" : dim_str.c_str(),
				                                       fmt_str.empty() ? "*" : fmt_str.c_str());
			}
		}
	} catch (...) {
	}
	return vec_map;
}

void LoadColumns(OracleCatalogState &state, string &schema, string &table, vector<ColumnDefinition> &columns,
                 vector<OracleColumnMetadata> &metadata, vector<idx_t> &not_null_columns,
                 optional_idx &out_estimated_rows) {
	auto query = "SELECT c.owner, c.table_name, c.column_name, c.data_type, c.data_length, c.data_precision, "
	             "c.data_scale, c.nullable, c.data_type_owner, c.char_used, c.char_length, t.num_rows "
	             "FROM all_tab_columns c "
	             "LEFT JOIN all_tables t ON t.owner = c.owner AND t.table_name = c.table_name "
	             "WHERE (c.owner = :1 OR c.owner = UPPER(:2)) "
	             "AND (c.table_name = :3 OR c.table_name = UPPER(:4)) "
	             "ORDER BY CASE WHEN c.owner = :5 THEN 0 WHEN c.owner = UPPER(:6) THEN 1 ELSE 2 END, "
	             "CASE WHEN c.table_name = :7 THEN 0 WHEN c.table_name = UPPER(:8) THEN 1 ELSE 2 END, "
	             "c.owner, c.table_name, c.column_id";
	auto result =
	    state.ExecuteMetadataQueryWithStringBinds(query, {schema, schema, table, table, schema, schema, table, table});
	if (result.rows.empty()) {
		return;
	}

	const string best_owner = result.rows[0][0];
	const string best_table = result.rows[0][1];
	schema = best_owner;
	table = best_table;
	if (result.rows[0].size() >= 12) {
		idx_t parsed_rows = 0;
		if (TryParseOracleMetadataIndex(result.rows[0][11], parsed_rows) && parsed_rows > 0) {
			out_estimated_rows = parsed_rows;
		}
	}

	bool has_spatial = false;
	bool has_vector = false;
	for (auto &row : result.rows) {
		if (row.size() >= 4 && row[0] == best_owner && row[1] == best_table) {
			auto upper = StringUtil::Upper(row[3]);
			if (upper == "SDO_GEOMETRY" || upper == "MDSYS.SDO_GEOMETRY") {
				has_spatial = true;
			} else if (upper == "VECTOR" || StringUtil::StartsWith(upper, "VECTOR(")) {
				has_vector = true;
			}
		}
	}

	unordered_map<string, idx_t> srid_map;
	if (has_spatial) {
		srid_map = LoadSpatialSRIDs(state, best_owner, best_table);
	}
	unordered_map<string, string> vec_map;
	if (has_vector) {
		vec_map = LoadVectorColumnTypes(state, best_owner, best_table);
	}

	for (auto &row : result.rows) {
		if (row.size() < 11) {
			continue;
		}
		if (row[0] != best_owner || row[1] != best_table) {
			continue;
		}
		const auto &col_name = row[2];
		auto data_type = row[3];
		auto upper_col = StringUtil::Upper(col_name);
		if (StringUtil::Upper(data_type) == "VECTOR") {
			auto vec_it = vec_map.find(upper_col);
			if (vec_it != vec_map.end()) {
				data_type = vec_it->second;
			}
		}

		idx_t data_len = 0;
		TryParseOracleMetadataIndex(row[4], data_len);
		idx_t precision = 0;
		bool has_precision = TryParseOracleMetadataIndex(row[5], precision) && precision > 0;
		int32_t scale = 0;
		bool has_scale = TryParseOracleMetadataInt(row[6], scale);
		idx_t char_len = 0;
		TryParseOracleMetadataIndex(row[10], char_len);

		OracleTypeMetadata type_metadata;
		type_metadata.schema_name = best_owner;
		type_metadata.table_name = best_table;
		type_metadata.column_name = col_name;
		type_metadata.oracle_data_type = data_type;
		type_metadata.data_length = data_len;
		type_metadata.precision = precision;
		type_metadata.has_precision = has_precision;
		type_metadata.scale = scale;
		type_metadata.has_scale = has_scale;
		type_metadata.type_owner = row[8];
		type_metadata.char_used = row[9] == "C";
		type_metadata.char_length = char_len;

		auto decision = OracleTypeRegistry::ResolveMetadata(type_metadata, state.settings);
		OracleTypeRegistry::ValidateSupported(decision, type_metadata);
		type_metadata.srid = 0;
		if (decision.category == OracleTypeCategory::SPATIAL) {
			auto it = srid_map.find(upper_col);
			if (it != srid_map.end()) {
				type_metadata.srid = it->second;
				decision = OracleTypeRegistry::ResolveMetadata(type_metadata, state.settings);
				OracleTypeRegistry::ValidateSupported(decision, type_metadata);
			}
		}

		OracleColumnMetadata meta;
		meta.column_name = col_name;
		meta.oracle_data_type = data_type;
		meta.schema_name = best_owner;
		meta.table_name = best_table;
		meta.srid = type_metadata.srid;
		meta.data_length = data_len;
		meta.char_length = char_len;
		meta.charset_form = decision.charset_form;
		meta.decision = decision;

		if (row[7] == "N") {
			not_null_columns.push_back(columns.size());
		}

		ColumnDefinition col_def(Identifier(col_name), decision.duckdb_type);
		columns.push_back(std::move(col_def));

		metadata.push_back(std::move(meta));
	}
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

	const idx_t col_count = oracle_bind->column_names.size();
	oracle_bind->oracle_type_names.reserve(col_count);
	oracle_bind->pushdown_eligible.reserve(col_count);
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
			oracle_bind->oci_sizes.push_back(
			    ComputeOracleFetchBufferSize(meta.Category(), rewrites, meta.data_length, meta.char_length));
			oracle_bind->charset_forms.push_back(rewrites ? SQLCS_IMPLICIT : meta.charset_form);
		} else {
			oracle_bind->oracle_type_names.emplace_back();
			oracle_bind->pushdown_eligible.push_back(false);
			oracle_bind->oci_sizes.push_back(4000);
			oracle_bind->charset_forms.push_back(SQLCS_IMPLICIT);
		}
	}

	if (OracleDebugEnabled() || oracle_bind->settings.debug_show_queries) {
		std::fprintf(stderr, "[oracle] bind (cached metadata): %s\n", oracle_bind->query.c_str());
	}

	bind_data = std::move(oracle_bind);

	TableFunction tf({}, OracleQueryFunction, nullptr, OracleInitGlobal, nullptr);
	tf.filter_pushdown = false;
	tf.pushdown_complex_filter = OraclePushdownComplexFilter;
	tf.projection_pushdown = true;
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

unique_ptr<BaseStatistics> OracleTableEntry::GetStatistics(ClientContext &, column_t) {
	return nullptr;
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

	auto info = make_uniq<CreateTableInfo>();
	info->SetSchema(schema.name);
	info->SetTableName(Identifier(duckdb_entry_name.empty() ? resolved_table : duckdb_entry_name));
	for (auto &col : cols) {
		info->columns.AddColumn(col.Copy());
	}
	for (auto col_idx : not_null_columns) {
		info->constraints.push_back(make_uniq<NotNullConstraint>(LogicalIndex(col_idx)));
	}
	info->on_conflict = OnCreateConflict::IGNORE_ON_CONFLICT;
	return make_uniq<OracleTableEntry>(catalog, schema, std::move(info), std::move(state), resolved_schema,
	                                   resolved_table, std::move(metadata), estimated_rows);
}

} // namespace duckdb
