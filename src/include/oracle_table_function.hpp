#pragma once

#include "duckdb.hpp"
#include "duckdb/common/insertion_order_preserving_map.hpp"
#include "duckdb/storage/statistics/node_statistics.hpp"
#include "oracle_oci_api.hpp"
#include "oracle_settings.hpp"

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

string BuildOracleScanQuery(const OracleBindData &bind, const vector<idx_t> &active_bind_cols,
                            const vector<string> &extra_where_clauses = {}, const string &from_override = "");

BindInfo OracleGetBindInfo(TableFunctionGetBindInfoInput &input);

optional_ptr<TableCatalogEntry> OracleGetTableEntry(optional_ptr<const FunctionData> bind_data);

unique_ptr<NodeStatistics> OracleCardinality(ClientContext &context, const FunctionData *bind_data);

InsertionOrderPreservingMap<string> OracleToString(TableFunctionToStringInput &input);

unique_ptr<FunctionData> OracleScanBind(ClientContext &context, TableFunctionBindInput &input,
                                        vector<LogicalType> &return_types, vector<Identifier> &names);

unique_ptr<FunctionData> OracleQueryBind(ClientContext &context, TableFunctionBindInput &input,
                                         vector<LogicalType> &return_types, vector<Identifier> &names);

unique_ptr<GlobalTableFunctionState> OracleInitGlobal(ClientContext &context, TableFunctionInitInput &input);

unique_ptr<LocalTableFunctionState> OracleInitLocal(ExecutionContext &context, TableFunctionInitInput &input,
                                                    GlobalTableFunctionState *global_state);

void OracleQueryFunction(ClientContext &context, TableFunctionInput &data, DataChunk &output);

} // namespace duckdb
