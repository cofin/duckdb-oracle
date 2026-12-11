#pragma once

#include "duckdb.hpp"
#include "duckdb/common/column_index.hpp"
#include "duckdb/planner/operator/logical_get.hpp"
#include "duckdb/planner/table_filter_set.hpp"

namespace duckdb {

struct OracleBindData;

//! Rewrite supported DuckDB filters/projections into Oracle SQL for table functions.
void OraclePushdownComplexFilter(ClientContext &context, LogicalGet &get, FunctionData *bind_data_p,
                                 vector<unique_ptr<Expression>> &expressions);

//! Report whether a scan column supports DuckDB table and dynamic filter pushdown.
bool OracleSupportsPushdownType(const FunctionData &bind_data, idx_t col_idx);

//! Extract translatable additive SQL WHERE predicates from DuckDB runtime TableFilterSet entries.
bool TryExtractOracleDynamicFilters(const OracleBindData &bind, const TableFilterSet &filters,
                                    const vector<ColumnIndex> &column_indexes, vector<string> &out_clauses);

//! Flatten conjunctions and collect non-optional static filter expressions.
void StripOptionalAndCollectStaticExpressions(const Expression &expr, vector<unique_ptr<Expression>> &out);

} // namespace duckdb
