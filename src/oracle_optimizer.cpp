#include "oracle_optimizer.hpp"

#include "oracle_pushdown.hpp"
#include "oracle_table_function.hpp"
#include "oracle_utils.hpp"

#include "duckdb/common/string_util.hpp"
#include "duckdb/common/unordered_set.hpp"
#include "duckdb/main/config.hpp"
#include "duckdb/optimizer/column_binding_replacer.hpp"
#include "duckdb/optimizer/optimizer_extension.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/planner/expression/bound_aggregate_expression.hpp"
#include "duckdb/planner/expression/bound_columnref_expression.hpp"
#include "duckdb/planner/expression/bound_conjunction_expression.hpp"
#include "duckdb/planner/expression/bound_reference_expression.hpp"
#include "duckdb/planner/expression_iterator.hpp"
#include "duckdb/planner/filter/expression_filter.hpp"
#include "duckdb/planner/operator/logical_aggregate.hpp"
#include "duckdb/planner/operator/logical_distinct.hpp"
#include "duckdb/planner/operator/logical_filter.hpp"
#include "duckdb/planner/operator/logical_get.hpp"
#include "duckdb/planner/operator/logical_limit.hpp"
#include "duckdb/planner/operator/logical_projection.hpp"
#include "duckdb/planner/operator/logical_top_n.hpp"

namespace duckdb {

namespace {

bool TryGetOracleGet(LogicalOperator &op, LogicalGet *&out_get, OracleBindData *&out_bind) {
	if (op.type != LogicalOperatorType::LOGICAL_GET) {
		return false;
	}
	auto &get = op.Cast<LogicalGet>();
	if (get.function.function != OracleQueryFunction || !get.bind_data) {
		return false;
	}
	out_get = &get;
	out_bind = &get.bind_data->Cast<OracleBindData>();
	return true;
}

bool IsEligibleDirectOracleScan(const LogicalGet &get, const OracleBindData &bind) {
	return !bind.direct_from_sql.empty() && bind.settings.enable_pushdown &&
	       !HasDuplicateColumnNames(bind.original_names) && !HasDuplicateColumnNames(bind.column_names) &&
	       !get.ordinality_idx.IsValid() && !get.extra_info.sample_options && get.children.empty() &&
	       !get.table_filters.HasFilters() && !get.table_filters.HasMultiColumnFilters();
}

bool TryMatchScanOrProjection(LogicalOperator &child, LogicalGet *&out_get, OracleBindData *&out_bind,
                              optional_ptr<const LogicalProjection> &out_proj) {
	out_proj = nullptr;
	if (child.type == LogicalOperatorType::LOGICAL_PROJECTION) {
		if (child.children.size() != 1 || !child.children[0]) {
			return false;
		}
		if (!TryGetOracleGet(*child.children[0], out_get, out_bind)) {
			return false;
		}
		out_proj = &child.Cast<LogicalProjection>();
	} else if (!TryGetOracleGet(child, out_get, out_bind)) {
		return false;
	}
	return IsEligibleDirectOracleScan(*out_get, *out_bind);
}

vector<idx_t> CollectBindColumnsForExplain(const LogicalGet &get, const OracleBindData &bind) {
	vector<idx_t> active_cols;
	const auto &column_ids = get.GetColumnIds();
	if (column_ids.empty()) {
		active_cols.reserve(bind.original_names.size());
		for (idx_t i = 0; i < bind.original_names.size(); i++) {
			active_cols.push_back(i);
		}
		return active_cols;
	}

	unordered_set<idx_t> seen;
	auto append_col = [&](const ColumnIndex &col_index) {
		if (col_index.IsVirtualColumn() || !col_index.HasPrimaryIndex()) {
			return;
		}
		const idx_t primary_idx = col_index.GetPrimaryIndex();
		if (primary_idx < bind.original_names.size() && seen.insert(primary_idx).second) {
			active_cols.push_back(primary_idx);
		}
	};

	if (!get.projection_ids.empty()) {
		active_cols.reserve(get.projection_ids.size());
		for (const auto &proj_id : get.projection_ids) {
			if (proj_id.IsValid() && proj_id.GetIndex() < column_ids.size()) {
				append_col(column_ids[proj_id.GetIndex()]);
			}
		}
	} else {
		active_cols.reserve(column_ids.size());
		for (const auto &col_index : column_ids) {
			append_col(col_index);
		}
	}
	return active_cols;
}

bool HasUnsafeProjectionExpression(const LogicalProjection &proj) {
	for (const auto &expr : proj.expressions) {
		if (expr && (expr->IsVolatile() || expr->CanThrow())) {
			return true;
		}
	}
	return false;
}

void LiftStaticTableFilters(unique_ptr<LogicalOperator> &op) {
	if (!op) {
		return;
	}
	for (auto &child : op->children) {
		LiftStaticTableFilters(child);
	}

	LogicalGet *get = nullptr;
	OracleBindData *bind = nullptr;
	if (!TryGetOracleGet(*op, get, bind)) {
		return;
	}
	if (!get->table_filters.HasFilters() && !get->table_filters.HasMultiColumnFilters()) {
		return;
	}

	const auto &column_ids = get->GetColumnIds();
	vector<unique_ptr<Expression>> static_predicates;

	for (const auto &entry : get->table_filters) {
		const auto proj_idx = entry.GetIndex();
		if (!proj_idx.IsValid() || proj_idx.GetIndex() >= column_ids.size()) {
			return;
		}
		const auto &col_type = get->GetColumnType(column_ids[proj_idx.GetIndex()]);
		BoundColumnRefExpression col_ref(col_type, ColumnBinding(get->table_index, proj_idx));
		auto full_expr = entry.Filter().ToExpression(col_ref);
		if (full_expr) {
			StripOptionalAndCollectStaticExpressions(*full_expr, static_predicates);
		}
	}

	for (const auto &filter : get->table_filters.GetMultiColumnFilters()) {
		if (!filter || filter->filter_type != TableFilterType::EXPRESSION_FILTER) {
			return;
		}
		const auto &ef = filter->Cast<ExpressionFilter>();
		if (!ef.expr) {
			continue;
		}
		auto expr_copy = ef.expr->Copy();
		bool all_refs_valid = true;
		ExpressionIterator::VisitExpressionMutable<BoundReferenceExpression>(
		    expr_copy, [&](BoundReferenceExpression &ref, unique_ptr<Expression> &expr_ptr) {
			    const idx_t r = ref.Index();
			    if (r >= ef.column_indexes.size()) {
				    all_refs_valid = false;
				    return;
			    }
			    const auto proj_idx = ef.column_indexes[r];
			    if (!proj_idx.IsValid() || proj_idx.GetIndex() >= column_ids.size()) {
				    all_refs_valid = false;
				    return;
			    }
			    const auto &col_type = get->GetColumnType(column_ids[proj_idx.GetIndex()]);
			    expr_ptr = make_uniq<BoundColumnRefExpression>(col_type, ColumnBinding(get->table_index, proj_idx));
		    });
		if (!all_refs_valid) {
			return;
		}
		StripOptionalAndCollectStaticExpressions(*expr_copy, static_predicates);
	}

	get->table_filters.ClearFilters();

	if (!static_predicates.empty()) {
		auto filter_op = make_uniq<LogicalFilter>();
		if (!get->projection_ids.empty()) {
			filter_op->projection_map.reserve(get->projection_ids.size());
			for (const auto &proj_id : get->projection_ids) {
				filter_op->projection_map.push_back(proj_id);
			}
			get->projection_ids.clear();
		}
		get->ResolveOperatorTypes();
		for (auto &pred : static_predicates) {
			filter_op->expressions.push_back(std::move(pred));
		}
		filter_op->SplitPredicates();
		filter_op->children.push_back(std::move(op));
		filter_op->ResolveOperatorTypes();
		op = std::move(filter_op);
	}
}

bool ResolveDirectScanColumn(const Expression &expr, const LogicalGet &get, const OracleBindData &bind,
                             optional_ptr<const LogicalProjection> proj, idx_t &out_bind_col_idx) {
	const Expression *current = &expr;
	if (proj != nullptr && current->GetExpressionClass() == ExpressionClass::BOUND_COLUMN_REF) {
		const auto &proj_ref = current->Cast<BoundColumnRefExpression>();
		if (proj_ref.Depth() == 0 && proj_ref.Binding().table_index == proj->table_index) {
			if (!proj_ref.Binding().column_index.IsValid()) {
				return false;
			}
			const idx_t expr_idx = proj_ref.Binding().column_index.GetIndex();
			if (expr_idx >= proj->expressions.size() || !proj->expressions[expr_idx]) {
				return false;
			}
			current = proj->expressions[expr_idx].get();
		}
	}

	if (current->GetExpressionClass() != ExpressionClass::BOUND_COLUMN_REF) {
		return false;
	}
	const auto &colref = current->Cast<BoundColumnRefExpression>();
	if (colref.Depth() != 0 || colref.Binding().table_index != get.table_index) {
		return false;
	}
	if (!colref.Binding().column_index.IsValid() ||
	    colref.Binding().column_index.GetIndex() >= get.GetColumnIds().size()) {
		return false;
	}

	const auto &col_index = get.GetColumnIndex(colref.Binding());
	if (col_index.IsVirtualColumn() || !col_index.HasPrimaryIndex()) {
		return false;
	}
	const idx_t bind_col_idx = col_index.GetPrimaryIndex();
	if (bind_col_idx >= bind.column_names.size() || bind_col_idx >= bind.original_names.size() ||
	    bind_col_idx >= bind.pushdown_eligible.size() || !bind.pushdown_eligible[bind_col_idx]) {
		return false;
	}
	out_bind_col_idx = bind_col_idx;
	return true;
}

bool TryPushdownAggregate(unique_ptr<LogicalOperator> &op, CorrelatedColumnBindingReplacer &replacer) {
	if (op->type != LogicalOperatorType::LOGICAL_AGGREGATE_AND_GROUP_BY || op->children.size() != 1 ||
	    !op->children[0]) {
		return false;
	}
	auto &aggr = op->Cast<LogicalAggregate>();
	LogicalGet *get = nullptr;
	OracleBindData *bind = nullptr;
	if (!TryGetOracleGet(*aggr.children[0], get, bind) || !IsEligibleDirectOracleScan(*get, *bind)) {
		return false;
	}
	if (get->dynamic_filters || bind->has_pushed_aggregate || bind->pushed_distinct || bind->pushed_limit.IsValid() ||
	    bind->pushed_offset.IsValid() || !bind->pushed_order_by.empty()) {
		return false;
	}
	if (!aggr.grouping_functions.empty() || aggr.grouping_sets.size() > 1 ||
	    (aggr.groups.empty() && aggr.expressions.empty())) {
		return false;
	}
	if (aggr.grouping_sets.size() == 1 && aggr.grouping_sets[0].size() != aggr.groups.size()) {
		return false;
	}

	const idx_t group_count = aggr.groups.size();
	const idx_t agg_count = aggr.expressions.size();
	const idx_t total_cols = group_count + agg_count;

	vector<string> new_pushed_select_exprs;
	vector<string> new_pushed_group_by;
	vector<string> new_column_names;
	vector<LogicalType> new_original_types;
	vector<ub2> new_oci_types;
	vector<ub4> new_oci_sizes;
	vector<string> new_oracle_type_names;
	vector<ub1> new_charset_forms;

	new_pushed_select_exprs.reserve(total_cols);
	new_pushed_group_by.reserve(group_count);
	new_column_names.reserve(total_cols);
	new_original_types.reserve(total_cols);
	new_oci_types.reserve(total_cols);
	new_oci_sizes.reserve(total_cols);
	new_oracle_type_names.reserve(total_cols);
	new_charset_forms.reserve(total_cols);

	for (idx_t grp_idx = 0; grp_idx < group_count; grp_idx++) {
		if (!aggr.groups[grp_idx]) {
			return false;
		}
		idx_t bind_col_idx = 0;
		if (!ResolveDirectScanColumn(*aggr.groups[grp_idx], *get, *bind, nullptr, bind_col_idx)) {
			return false;
		}
		if (bind_col_idx >= bind->original_types.size() || bind_col_idx >= bind->oci_types.size() ||
		    bind_col_idx >= bind->oci_sizes.size() || bind_col_idx >= bind->oracle_type_names.size() ||
		    bind_col_idx >= bind->charset_forms.size()) {
			return false;
		}
		if (aggr.groups[grp_idx]->GetReturnType() != bind->original_types[bind_col_idx]) {
			return false;
		}
		const string quoted_col = KeywordHelper::WriteQuotedAndEscaped(bind->original_names[bind_col_idx], '"');
		new_pushed_select_exprs.push_back(quoted_col);
		new_pushed_group_by.push_back(quoted_col);
		new_column_names.push_back("__oracle_grp_" + std::to_string(grp_idx));
		new_original_types.push_back(bind->original_types[bind_col_idx]);
		new_oci_types.push_back(bind->oci_types[bind_col_idx]);
		new_oci_sizes.push_back(bind->oci_sizes[bind_col_idx]);
		new_oracle_type_names.push_back(bind->oracle_type_names[bind_col_idx]);
		new_charset_forms.push_back(bind->charset_forms[bind_col_idx]);
	}

	for (idx_t agg_idx = 0; agg_idx < agg_count; agg_idx++) {
		if (!aggr.expressions[agg_idx] ||
		    aggr.expressions[agg_idx]->GetExpressionClass() != ExpressionClass::BOUND_AGGREGATE) {
			return false;
		}
		const auto &agg = aggr.expressions[agg_idx]->Cast<BoundAggregateExpression>();
		if (agg.IsDistinct() || agg.GetFilter() || agg.GetOrderBys() ||
		    agg.StateExportMode() != AggregateStateExportMode::NONE) {
			return false;
		}

		const string fname = StringUtil::Lower(agg.Function().GetName().GetIdentifierName());
		if (fname == "count_star") {
			if (!agg.GetChildren().empty() || agg.GetReturnType() != LogicalType::BIGINT) {
				return false;
			}
			new_pushed_select_exprs.emplace_back("COUNT(*)");
			new_column_names.push_back("__oracle_agg_" + std::to_string(agg_idx));
			new_original_types.push_back(LogicalType::BIGINT);
			new_oci_types.push_back(SQLT_INT);
			new_oci_sizes.push_back(8);
			new_oracle_type_names.emplace_back("OCI INTEGER");
			new_charset_forms.push_back(SQLCS_IMPLICIT);
		} else if (fname == "count") {
			if (agg.GetChildren().size() != 1 || !agg.GetChildren()[0] || agg.GetReturnType() != LogicalType::BIGINT) {
				return false;
			}
			idx_t bind_col_idx = 0;
			if (!ResolveDirectScanColumn(*agg.GetChildren()[0], *get, *bind, nullptr, bind_col_idx)) {
				return false;
			}
			const string quoted_col = KeywordHelper::WriteQuotedAndEscaped(bind->original_names[bind_col_idx], '"');
			new_pushed_select_exprs.push_back("COUNT(" + quoted_col + ")");
			new_column_names.push_back("__oracle_agg_" + std::to_string(agg_idx));
			new_original_types.push_back(LogicalType::BIGINT);
			new_oci_types.push_back(SQLT_INT);
			new_oci_sizes.push_back(8);
			new_oracle_type_names.emplace_back("OCI INTEGER");
			new_charset_forms.push_back(SQLCS_IMPLICIT);
		} else if (fname == "min" || fname == "max") {
			if (agg.GetChildren().size() != 1 || !agg.GetChildren()[0]) {
				return false;
			}
			idx_t bind_col_idx = 0;
			if (!ResolveDirectScanColumn(*agg.GetChildren()[0], *get, *bind, nullptr, bind_col_idx)) {
				return false;
			}
			if (bind_col_idx >= bind->original_types.size() || bind_col_idx >= bind->oci_types.size() ||
			    bind_col_idx >= bind->oci_sizes.size() || bind_col_idx >= bind->oracle_type_names.size() ||
			    bind_col_idx >= bind->charset_forms.size()) {
				return false;
			}
			// AL16UTF16 binary order differs from UTF-8 code-point order above U+DFFF.
			if (bind->charset_forms[bind_col_idx] == SQLCS_NCHAR) {
				return false;
			}
			if (agg.GetReturnType() != bind->original_types[bind_col_idx]) {
				return false;
			}
			const string quoted_col = KeywordHelper::WriteQuotedAndEscaped(bind->original_names[bind_col_idx], '"');
			const string prefix = (fname == "min") ? "MIN(" : "MAX(";
			new_pushed_select_exprs.push_back(prefix + quoted_col + ")");
			new_column_names.push_back("__oracle_agg_" + std::to_string(agg_idx));
			new_original_types.push_back(bind->original_types[bind_col_idx]);
			new_oci_types.push_back(bind->oci_types[bind_col_idx]);
			new_oci_sizes.push_back(bind->oci_sizes[bind_col_idx]);
			new_oracle_type_names.push_back(bind->oracle_type_names[bind_col_idx]);
			new_charset_forms.push_back(bind->charset_forms[bind_col_idx]);
		} else {
			return false;
		}
	}

	auto old_bindings = aggr.GetColumnBindings();

	bind->has_pushed_aggregate = true;
	bind->table_entry = nullptr;
	bind->is_base_table = false;
	bind->estimated_rows = (group_count == 0) ? optional_idx(1) : optional_idx();
	bind->pushed_select_exprs = new_pushed_select_exprs;
	bind->pushed_group_by = std::move(new_pushed_group_by);
	bind->converted_select_exprs = std::move(new_pushed_select_exprs);
	bind->direct_select_list_sql = StringUtil::Join(bind->pushed_select_exprs, ", ");
	bind->column_names = new_column_names;
	bind->original_names = std::move(new_column_names);
	bind->original_types = std::move(new_original_types);
	bind->oci_types = std::move(new_oci_types);
	bind->oci_sizes = std::move(new_oci_sizes);
	bind->oracle_type_names = std::move(new_oracle_type_names);
	bind->charset_forms = std::move(new_charset_forms);
	bind->pushdown_eligible.assign(total_cols, false);

	get->returned_types = bind->original_types;
	get->names.clear();
	get->names.reserve(total_cols);
	for (const auto &col_name : bind->column_names) {
		get->names.emplace_back(col_name);
	}

	vector<ColumnIndex> new_col_ids;
	vector<idx_t> all_cols;
	new_col_ids.reserve(total_cols);
	all_cols.reserve(total_cols);
	for (idx_t i = 0; i < total_cols; i++) {
		new_col_ids.emplace_back(i);
		all_cols.push_back(i);
	}
	get->SetColumnIds(std::move(new_col_ids));
	get->projection_ids.clear();
	get->has_estimated_cardinality = false;
	get->ResolveOperatorTypes();

	bind->query = BuildOracleScanQuery(*bind, all_cols);
	replacer.AddReplacements(old_bindings, get->GetColumnBindings());
	auto child = std::move(aggr.children[0]);
	op = std::move(child);
	return true;
}

bool TryPushdownDistinct(unique_ptr<LogicalOperator> &op) {
	if (op->type != LogicalOperatorType::LOGICAL_DISTINCT || op->children.size() != 1 || !op->children[0]) {
		return false;
	}
	auto &distinct = op->Cast<LogicalDistinct>();
	if (distinct.distinct_type != DistinctType::DISTINCT || distinct.order_by) {
		return false;
	}
	LogicalGet *get = nullptr;
	OracleBindData *bind = nullptr;
	optional_ptr<const LogicalProjection> proj;
	if (!TryMatchScanOrProjection(*distinct.children[0], get, bind, proj)) {
		return false;
	}
	if (bind->has_pushed_aggregate || bind->pushed_distinct || bind->pushed_limit.IsValid() ||
	    bind->pushed_offset.IsValid() || !bind->pushed_order_by.empty()) {
		return false;
	}

	const auto get_bindings = get->GetColumnBindings();
	const auto child_bindings = distinct.children[0]->GetColumnBindings();
	if (get_bindings.empty() || child_bindings.empty() || distinct.distinct_targets.size() != child_bindings.size()) {
		return false;
	}

	const auto &column_ids = get->GetColumnIds();
	unordered_set<idx_t> emitted_bind_cols;
	emitted_bind_cols.reserve(get_bindings.size());
	for (const auto &binding : get_bindings) {
		if (binding.table_index != get->table_index || !binding.column_index.IsValid() ||
		    binding.column_index.GetIndex() >= column_ids.size()) {
			return false;
		}
		const auto &col_index = get->GetColumnIndex(binding);
		if (col_index.IsVirtualColumn() || !col_index.HasPrimaryIndex()) {
			return false;
		}
		const idx_t bind_col_idx = col_index.GetPrimaryIndex();
		if (bind_col_idx >= bind->pushdown_eligible.size() || !bind->pushdown_eligible[bind_col_idx]) {
			return false;
		}
		emitted_bind_cols.insert(bind_col_idx);
	}

	if (proj != nullptr) {
		for (const auto &proj_expr : proj->expressions) {
			if (!proj_expr) {
				return false;
			}
			idx_t bind_col_idx = 0;
			if (!ResolveDirectScanColumn(*proj_expr, *get, *bind, nullptr, bind_col_idx)) {
				return false;
			}
			if (bind_col_idx >= bind->original_types.size() ||
			    proj_expr->GetReturnType() != bind->original_types[bind_col_idx]) {
				return false;
			}
		}
	}

	unordered_set<idx_t> target_bind_cols;
	target_bind_cols.reserve(distinct.distinct_targets.size());
	for (const auto &target : distinct.distinct_targets) {
		if (!target) {
			return false;
		}
		idx_t bind_col_idx = 0;
		if (!ResolveDirectScanColumn(*target, *get, *bind, proj, bind_col_idx)) {
			return false;
		}
		target_bind_cols.insert(bind_col_idx);
	}
	if (target_bind_cols != emitted_bind_cols) {
		return false;
	}

	bind->pushed_distinct = true;
	bind->query = BuildOracleScanQuery(*bind, CollectBindColumnsForExplain(*get, *bind));
	auto child = std::move(distinct.children[0]);
	op = std::move(child);
	return true;
}

bool TryPushdownTopN(ClientContext &context, unique_ptr<LogicalOperator> &op) {
	if (op->type != LogicalOperatorType::LOGICAL_TOP_N || op->children.size() != 1 || !op->children[0]) {
		return false;
	}
	auto &topn = op->Cast<LogicalTopN>();
	if (topn.orders.empty() || topn.unpruned_offset.IsValid()) {
		return false;
	}

	LogicalGet *get = nullptr;
	OracleBindData *bind = nullptr;
	optional_ptr<const LogicalProjection> proj;
	if (!TryMatchScanOrProjection(*topn.children[0], get, bind, proj)) {
		return false;
	}
	if (get->dynamic_filters || bind->has_pushed_aggregate || bind->pushed_limit.IsValid() ||
	    bind->pushed_offset.IsValid() || !bind->pushed_order_by.empty()) {
		return false;
	}
	if (proj != nullptr && HasUnsafeProjectionExpression(*proj)) {
		return false;
	}

	const auto &db_config = DBConfig::GetConfig(context);
	vector<string> order_by_clauses;
	order_by_clauses.reserve(topn.orders.size());
	for (const auto &node : topn.orders) {
		if (!node.expression) {
			return false;
		}
		idx_t bind_col_idx = 0;
		if (!ResolveDirectScanColumn(*node.expression, *get, *bind, proj, bind_col_idx)) {
			return false;
		}
		// AL16UTF16 binary order differs from UTF-8 code-point order above U+DFFF.
		if (bind_col_idx < bind->charset_forms.size() && bind->charset_forms[bind_col_idx] == SQLCS_NCHAR) {
			return false;
		}
		const auto order = db_config.ResolveOrder(context, node.type);
		const auto null_order = db_config.ResolveNullOrder(context, order, node.null_order);
		if ((order != OrderType::ASCENDING && order != OrderType::DESCENDING) ||
		    (null_order != OrderByNullType::NULLS_FIRST && null_order != OrderByNullType::NULLS_LAST)) {
			return false;
		}
		const string quoted_col = KeywordHelper::WriteQuotedAndEscaped(bind->original_names[bind_col_idx], '"');
		const string dir_sql = (order == OrderType::DESCENDING) ? " DESC" : " ASC";
		const string nulls_sql = (null_order == OrderByNullType::NULLS_FIRST) ? " NULLS FIRST" : " NULLS LAST";
		order_by_clauses.push_back(quoted_col + dir_sql + nulls_sql);
	}

	bind->pushed_order_by = std::move(order_by_clauses);
	bind->pushed_limit = topn.limit;
	if (topn.offset > 0) {
		bind->pushed_offset = topn.offset;
	}
	bind->query = BuildOracleScanQuery(*bind, CollectBindColumnsForExplain(*get, *bind));
	auto child = std::move(topn.children[0]);
	op = std::move(child);
	return true;
}

bool TryPushdownLimit(unique_ptr<LogicalOperator> &op) {
	if (op->type != LogicalOperatorType::LOGICAL_LIMIT || op->children.size() != 1 || !op->children[0]) {
		return false;
	}
	auto &limit = op->Cast<LogicalLimit>();
	if (limit.unpruned_offset.IsValid()) {
		return false;
	}

	const auto limit_type = limit.limit_val.Type();
	const auto offset_type = limit.offset_val.Type();
	const bool limit_ok = (limit_type == LimitNodeType::CONSTANT_VALUE || limit_type == LimitNodeType::UNSET);
	const bool offset_ok = (offset_type == LimitNodeType::CONSTANT_VALUE || offset_type == LimitNodeType::UNSET);
	const bool has_const =
	    (limit_type == LimitNodeType::CONSTANT_VALUE || offset_type == LimitNodeType::CONSTANT_VALUE);
	if (!limit_ok || !offset_ok || !has_const) {
		return false;
	}
	if (limit_type == LimitNodeType::UNSET && offset_type == LimitNodeType::CONSTANT_VALUE &&
	    limit.offset_val.GetConstantValue() == 0) {
		return false;
	}

	LogicalGet *get = nullptr;
	OracleBindData *bind = nullptr;
	optional_ptr<const LogicalProjection> proj;
	if (!TryMatchScanOrProjection(*limit.children[0], get, bind, proj)) {
		return false;
	}
	if (get->dynamic_filters || bind->pushed_limit.IsValid() || bind->pushed_offset.IsValid()) {
		return false;
	}
	if (proj != nullptr && HasUnsafeProjectionExpression(*proj)) {
		return false;
	}

	if (limit_type == LimitNodeType::CONSTANT_VALUE) {
		bind->pushed_limit = limit.limit_val.GetConstantValue();
	}
	if (offset_type == LimitNodeType::CONSTANT_VALUE && limit.offset_val.GetConstantValue() > 0) {
		bind->pushed_offset = limit.offset_val.GetConstantValue();
	}
	bind->query = BuildOracleScanQuery(*bind, CollectBindColumnsForExplain(*get, *bind));
	auto child = std::move(limit.children[0]);
	op = std::move(child);
	return true;
}

void RewriteOracleOperators(ClientContext &context, unique_ptr<LogicalOperator> &op,
                            CorrelatedColumnBindingReplacer &replacer) {
	if (!op) {
		return;
	}
	for (auto &child : op->children) {
		RewriteOracleOperators(context, child, replacer);
	}
	if (TryPushdownAggregate(op, replacer)) {
		return;
	}
	if (TryPushdownDistinct(op)) {
		return;
	}
	if (TryPushdownTopN(context, op)) {
		return;
	}
	TryPushdownLimit(op);
}

void OracleOptimizePlan(OptimizerExtensionInput &input, unique_ptr<LogicalOperator> &plan) {
	if (!plan) {
		return;
	}
	LiftStaticTableFilters(plan);
	CorrelatedColumnBindingReplacer replacer;
	RewriteOracleOperators(input.context, plan, replacer);
	if (!replacer.replacement_bindings.empty()) {
		replacer.BuildIndex();
		replacer.VisitOperator(*plan);
		plan->ResolveOperatorTypes();
	}
}

} // namespace

void RegisterOracleOptimizerExtension(DBConfig &config) {
	OptimizerExtension extension;
	extension.optimize_function = OracleOptimizePlan;
	OptimizerExtension::Register(config, std::move(extension));
}

} // namespace duckdb
