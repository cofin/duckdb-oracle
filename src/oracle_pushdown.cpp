#include "oracle_pushdown.hpp"
#include "oracle_table_function.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/date.hpp"
#include "duckdb/common/types/interval.hpp"
#include "duckdb/common/types/time.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/planner/expression/bound_columnref_expression.hpp"
#include "duckdb/planner/expression/bound_comparison_expression.hpp"
#include "duckdb/planner/expression/bound_constant_expression.hpp"
#include "duckdb/planner/expression/bound_between_expression.hpp"
#include "duckdb/planner/expression/bound_function_expression.hpp"
#include "duckdb/planner/expression/bound_operator_expression.hpp"
#include "duckdb/planner/expression/bound_reference_expression.hpp"
#include <cmath>
#include <cstdio>

namespace duckdb {

static string ColumnRefSQL(const string &col_name) {
	return KeywordHelper::WriteQuoted(col_name, '"');
}

static string OracleQuoteStringLiteral(const string &value) {
	return "'" + StringUtil::Replace(value, "'", "''") + "'";
}

static bool IsNationalCharOracleType(const string &oracle_type_name) {
	auto upper = StringUtil::Upper(oracle_type_name);
	StringUtil::Trim(upper);
	return upper == "NVARCHAR2" || upper == "NCHAR" || upper == "NATIONAL CHAR" || upper == "NATIONAL CHARACTER";
}

static void AppendUnistrHex4(string &out, uint32_t code_unit) {
	static const char hex_digits[] = "0123456789ABCDEF";
	out.push_back('\\');
	out.push_back(hex_digits[(code_unit >> 12) & 0xF]);
	out.push_back(hex_digits[(code_unit >> 8) & 0xF]);
	out.push_back(hex_digits[(code_unit >> 4) & 0xF]);
	out.push_back(hex_digits[code_unit & 0xF]);
}

//! Quote a UTF-8 string as an Oracle literal. National character set targets use N'...' for ASCII values and
//! UNISTR('...') with UTF-16 code units otherwise, so the literal survives a non-Unicode database character set.
static bool TryQuoteOracleStringLiteral(const string &value, bool national, string &out_sql) {
	static const size_t max_varchar_literal_bytes = 4000;
	static const size_t max_nchar_literal_bytes = 2000;
	if (value.find('\0') != string::npos) {
		return false;
	}
	if (!national) {
		out_sql = OracleQuoteStringLiteral(value);
		return true;
	}
	bool has_non_ascii = false;
	for (auto ch : value) {
		if (static_cast<unsigned char>(ch) >= 0x80) {
			has_non_ascii = true;
			break;
		}
	}
	if (!has_non_ascii) {
		auto escaped = StringUtil::Replace(value, "'", "''");
		if (escaped.size() > max_nchar_literal_bytes) {
			return false;
		}
		out_sql = "N'" + escaped + "'";
		return true;
	}
	string body;
	for (size_t i = 0; i < value.size();) {
		auto b0 = static_cast<unsigned char>(value[i]);
		if (b0 < 0x80) {
			if (b0 == '\'') {
				body += "''";
			} else if (b0 == '\\') {
				body += "\\\\";
			} else if (b0 < 0x20 || b0 == 0x7F) {
				AppendUnistrHex4(body, b0);
			} else {
				body.push_back(static_cast<char>(b0));
			}
			i += 1;
		} else {
			uint32_t cp = 0;
			size_t seq_len = 0;
			if ((b0 & 0xE0) == 0xC0) {
				seq_len = 2;
				cp = b0 & 0x1F;
			} else if ((b0 & 0xF0) == 0xE0) {
				seq_len = 3;
				cp = b0 & 0x0F;
			} else if ((b0 & 0xF8) == 0xF0) {
				seq_len = 4;
				cp = b0 & 0x07;
			} else {
				return false;
			}
			if (i + seq_len > value.size()) {
				return false;
			}
			for (size_t k = 1; k < seq_len; k++) {
				auto bk = static_cast<unsigned char>(value[i + k]);
				if ((bk & 0xC0) != 0x80) {
					return false;
				}
				cp = (cp << 6) | (bk & 0x3F);
			}
			if ((seq_len == 2 && cp < 0x80) || (seq_len == 3 && cp < 0x800) || (seq_len == 4 && cp < 0x10000) ||
			    cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
				return false;
			}
			if (cp <= 0xFFFF) {
				AppendUnistrHex4(body, cp);
			} else {
				uint32_t adjusted = cp - 0x10000;
				AppendUnistrHex4(body, 0xD800 | (adjusted >> 10));
				AppendUnistrHex4(body, 0xDC00 | (adjusted & 0x3FF));
			}
			i += seq_len;
		}
		if (body.size() > max_varchar_literal_bytes) {
			return false;
		}
	}
	out_sql = "UNISTR('" + body + "')";
	return true;
}

static bool ConstantToSQL(Expression &expr, string &out_sql, const string &oracle_type_name = "") {
	if (expr.type != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto &c = expr.Cast<BoundConstantExpression>();
	if (c.value.IsNull()) {
		out_sql = "NULL";
		return true;
	}

	switch (c.value.type().id()) {
	case LogicalTypeId::VARCHAR: {
		auto str_val = StringValue::Get(c.value);
		if (str_val.empty()) {
			return false;
		}
		return TryQuoteOracleStringLiteral(str_val, IsNationalCharOracleType(oracle_type_name), out_sql);
	}
	case LogicalTypeId::DATE: {
		auto date = DateValue::Get(c.value);
		if (!Date::IsFinite(date)) {
			return false;
		}
		int32_t year, month, day;
		Date::Convert(date, year, month, day);
		if (year < 1 || year > 9999) {
			return false;
		}
		out_sql = "DATE " + OracleQuoteStringLiteral(Date::Format(year, month, day));
		return true;
	}
	case LogicalTypeId::FLOAT:
	case LogicalTypeId::DOUBLE: {
		auto dval = c.value.GetValue<double>();
		if (!std::isfinite(dval)) {
			return false;
		}
		out_sql = c.value.ToString();
		return true;
	}
	case LogicalTypeId::TINYINT:
	case LogicalTypeId::SMALLINT:
	case LogicalTypeId::INTEGER:
	case LogicalTypeId::BIGINT:
	case LogicalTypeId::UTINYINT:
	case LogicalTypeId::USMALLINT:
	case LogicalTypeId::UINTEGER:
	case LogicalTypeId::UBIGINT:
	case LogicalTypeId::DECIMAL:
		out_sql = c.value.ToString();
		return true;
	case LogicalTypeId::TIMESTAMP_TZ:
		return false;
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_SEC:
	case LogicalTypeId::TIMESTAMP_MS:
	case LogicalTypeId::TIMESTAMP_NS: {
		auto ts_value =
		    c.value.type().id() == LogicalTypeId::TIMESTAMP ? c.value : c.value.DefaultCastAs(LogicalType::TIMESTAMP);
		auto ts_val = TimestampValue::Get(ts_value);
		if (!Timestamp::IsFinite(ts_val)) {
			return false;
		}
		date_t date_part;
		dtime_t time_part;
		Timestamp::Convert(ts_val, date_part, time_part);
		int32_t year, month, day;
		Date::Convert(date_part, year, month, day);
		if (year < 1 || year > 9999) {
			return false;
		}
		if (StringUtil::Upper(oracle_type_name) == "DATE" && (time_part.micros % Interval::MICROS_PER_SEC == 0)) {
			int32_t hour, min, sec, micros;
			Time::Convert(time_part, hour, min, sec, micros);
			out_sql = StringUtil::Format("TO_DATE('%s %02d:%02d:%02d', 'YYYY-MM-DD HH24:MI:SS')",
			                             Date::Format(year, month, day).c_str(), hour, min, sec);
			return true;
		}
		out_sql = "TIMESTAMP " + OracleQuoteStringLiteral(Timestamp::ToString(ts_val));
		return true;
	}
	default:
		return false;
	}
}

static bool StringConstantValue(Expression &expr, string &out_value) {
	if (expr.type != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto &constant = expr.Cast<BoundConstantExpression>();
	if (constant.value.IsNull() || constant.value.type().id() != LogicalTypeId::VARCHAR) {
		return false;
	}
	out_value = constant.value.GetValue<string>();
	return true;
}

static string EscapeOracleLikePattern(const string &pattern) {
	string escaped;
	escaped.reserve(pattern.size());
	for (auto c : pattern) {
		if (c == '\\' || c == '%' || c == '_') {
			escaped += '\\';
		}
		escaped += c;
	}
	return escaped;
}

static idx_t ResolveBoundRefColumnIndex(idx_t ref_idx, const vector<ColumnIndex> &column_ids) {
	if (ref_idx < column_ids.size()) {
		auto &column_id = column_ids[ref_idx];
		if (column_id.HasPrimaryIndex()) {
			return column_id.GetPrimaryIndex();
		}
	}
	return ref_idx;
}

static bool IsColumnRef(Expression *expr) {
	return expr->type == ExpressionType::BOUND_REF || expr->type == ExpressionType::BOUND_COLUMN_REF;
}

static idx_t GetColumnIndex(Expression *expr, const vector<ColumnIndex> &column_ids) {
	if (expr->type == ExpressionType::BOUND_REF) {
		return ResolveBoundRefColumnIndex(expr->Cast<BoundReferenceExpression>().index, column_ids);
	}
	if (expr->type == ExpressionType::BOUND_COLUMN_REF) {
		return ResolveBoundRefColumnIndex(expr->Cast<BoundColumnRefExpression>().binding.column_index, column_ids);
	}
	return DConstants::INVALID_INDEX;
}

static bool CanPushdownColumn(idx_t col_idx, const vector<string> &names, const vector<bool> &pushdown_eligible) {
	return col_idx != DConstants::INVALID_INDEX && col_idx < names.size() && col_idx < pushdown_eligible.size() &&
	       pushdown_eligible[col_idx];
}

static bool CanPushdownLike(idx_t col_idx, const vector<string> &oracle_type_names) {
	if (col_idx >= oracle_type_names.size()) {
		return false;
	}
	auto oracle_type = StringUtil::Upper(oracle_type_names[col_idx]);
	return oracle_type == "VARCHAR2" || oracle_type == "NVARCHAR2" || oracle_type == "VARCHAR" ||
	       oracle_type == "OCI CHARACTER";
}

struct OraclePushdownPlan {
	vector<unique_ptr<Expression>> residual_expressions;
	vector<string> clauses;
	vector<string> projected_names;
	string query;

	string WhereSQL() const {
		if (clauses.empty()) {
			return string();
		}
		return " WHERE " + StringUtil::Join(clauses, " AND ");
	}

	string ProjectedSelectListSQL() const {
		vector<string> select_list;
		select_list.reserve(projected_names.size());
		for (auto &name : projected_names) {
			select_list.push_back(ColumnRefSQL(name));
		}
		return StringUtil::Join(select_list, ", ");
	}

	string BuildQuery(const OracleBindData &bind) {
		if (!bind.direct_from_sql.empty() && !bind.direct_select_list_sql.empty()) {
			query = "SELECT " + bind.direct_select_list_sql + " FROM " + bind.direct_from_sql + WhereSQL();
			return query;
		}
		if (clauses.empty()) {
			query = bind.base_query;
			return query;
		}
		auto projected_select_list = ProjectedSelectListSQL();
		query = "SELECT " + projected_select_list + " FROM (\n" + bind.base_query + "\n)" + WhereSQL();
		return query;
	}
};

static bool TryExtractComparison(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                                 const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                                 string &out_clause) {
	if (expr.type != ExpressionType::COMPARE_EQUAL && expr.type != ExpressionType::COMPARE_LESSTHAN &&
	    expr.type != ExpressionType::COMPARE_GREATERTHAN && expr.type != ExpressionType::COMPARE_LESSTHANOREQUALTO &&
	    expr.type != ExpressionType::COMPARE_GREATERTHANOREQUALTO && expr.type != ExpressionType::COMPARE_NOTEQUAL) {
		if (getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] TryExtractComparison: not a comparison, type=%d\n", (int)expr.type);
		}
		return false;
	}
	auto &cmp = expr.Cast<BoundComparisonExpression>();
	if (getenv("ORACLE_DEBUG")) {
		fprintf(stderr, "[oracle] TryExtractComparison: left_type=%d, right_type=%d\n", (int)cmp.left->type,
		        (int)cmp.right->type);
	}
	Expression *const_expr = nullptr;
	ExpressionType op_type = expr.type;

	idx_t col_idx = DConstants::INVALID_INDEX;
	if (IsColumnRef(cmp.left.get()) && cmp.right->type == ExpressionType::VALUE_CONSTANT) {
		col_idx = GetColumnIndex(cmp.left.get(), column_ids);
		const_expr = cmp.right.get();
	} else if (IsColumnRef(cmp.right.get()) && cmp.left->type == ExpressionType::VALUE_CONSTANT) {
		col_idx = GetColumnIndex(cmp.right.get(), column_ids);
		const_expr = cmp.left.get();
		switch (op_type) {
		case ExpressionType::COMPARE_GREATERTHAN:
			op_type = ExpressionType::COMPARE_LESSTHAN;
			break;
		case ExpressionType::COMPARE_GREATERTHANOREQUALTO:
			op_type = ExpressionType::COMPARE_LESSTHANOREQUALTO;
			break;
		case ExpressionType::COMPARE_LESSTHAN:
			op_type = ExpressionType::COMPARE_GREATERTHAN;
			break;
		case ExpressionType::COMPARE_LESSTHANOREQUALTO:
			op_type = ExpressionType::COMPARE_GREATERTHANOREQUALTO;
			break;
		default:
			break;
		}
	} else {
		if (getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] TryExtractComparison: no column_ref + VALUE_CONSTANT pattern\n");
		}
		return false;
	}

	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		if (getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] TryExtractComparison: col_idx=%lu >= names.size()=%lu\n", (unsigned long)col_idx,
			        (unsigned long)names.size());
		}
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	string const_sql;
	if (!ConstantToSQL(*const_expr, const_sql, oracle_type)) {
		if (getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] TryExtractComparison: ConstantToSQL failed\n");
		}
		return false;
	}
	if (const_sql == "NULL") {
		return false;
	}

	string op;
	switch (op_type) {
	case ExpressionType::COMPARE_EQUAL:
		op = "=";
		break;
	case ExpressionType::COMPARE_NOTEQUAL:
		op = "<>";
		break;
	case ExpressionType::COMPARE_GREATERTHAN:
		op = ">";
		break;
	case ExpressionType::COMPARE_GREATERTHANOREQUALTO:
		op = ">=";
		break;
	case ExpressionType::COMPARE_LESSTHAN:
		op = "<";
		break;
	case ExpressionType::COMPARE_LESSTHANOREQUALTO:
		op = "<=";
		break;
	default:
		return false;
	}

	out_clause = ColumnRefSQL(names[col_idx]) + " " + op + " " + const_sql;
	return true;
}

static bool TryExtractBetween(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                              const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                              string &out_clause) {
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_BETWEEN) {
		return false;
	}
	auto &between = expr.Cast<BoundBetweenExpression>();
	if (!IsColumnRef(between.input.get()) || between.lower->type != ExpressionType::VALUE_CONSTANT ||
	    between.upper->type != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto col_idx = GetColumnIndex(between.input.get(), column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	string lower_sql;
	string upper_sql;
	if (!ConstantToSQL(*between.lower, lower_sql, oracle_type) ||
	    !ConstantToSQL(*between.upper, upper_sql, oracle_type)) {
		return false;
	}
	if (lower_sql == "NULL" || upper_sql == "NULL") {
		return false;
	}

	auto column = ColumnRefSQL(names[col_idx]);
	if (between.lower_inclusive && between.upper_inclusive) {
		out_clause = StringUtil::Format("%s BETWEEN %s AND %s", column.c_str(), lower_sql.c_str(), upper_sql.c_str());
	} else {
		auto lower_op = between.lower_inclusive ? ">=" : ">";
		auto upper_op = between.upper_inclusive ? "<=" : "<";
		out_clause = StringUtil::Format("%s %s %s AND %s %s %s", column.c_str(), lower_op, lower_sql.c_str(),
		                                column.c_str(), upper_op, upper_sql.c_str());
	}
	return true;
}

static bool TryExtractIsNull(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                             const vector<bool> &pushdown_eligible, string &out_clause) {
	if (expr.type != ExpressionType::OPERATOR_IS_NULL && expr.type != ExpressionType::OPERATOR_IS_NOT_NULL) {
		return false;
	}
	auto &op = expr.Cast<BoundOperatorExpression>();
	if (op.children.size() != 1) {
		return false;
	}

	idx_t col_idx = DConstants::INVALID_INDEX;
	if (IsColumnRef(op.children[0].get())) {
		col_idx = GetColumnIndex(op.children[0].get(), column_ids);
	} else {
		return false;
	}

	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	out_clause =
	    ColumnRefSQL(names[col_idx]) + (expr.type == ExpressionType::OPERATOR_IS_NULL ? " IS NULL" : " IS NOT NULL");
	return true;
}

static bool TryExtractIn(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                         const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                         string &out_clause) {
	if (expr.type != ExpressionType::COMPARE_IN) {
		return false;
	}
	auto &op = expr.Cast<BoundOperatorExpression>();
	if (op.children.size() < 2 || op.children.size() > 101 || !IsColumnRef(op.children[0].get())) {
		return false;
	}
	auto col_idx = GetColumnIndex(op.children[0].get(), column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	vector<string> constants;
	constants.reserve(op.children.size() - 1);
	for (idx_t i = 1; i < op.children.size(); i++) {
		if (op.children[i]->type != ExpressionType::VALUE_CONSTANT) {
			return false;
		}
		string constant_sql;
		if (!ConstantToSQL(*op.children[i], constant_sql, oracle_type) || constant_sql == "NULL") {
			return false;
		}
		constants.push_back(std::move(constant_sql));
	}
	out_clause = StringUtil::Format("%s IN (%s)", ColumnRefSQL(names[col_idx]).c_str(),
	                                StringUtil::Join(constants, ", ").c_str());
	return true;
}

static bool TryExtractLike(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                           const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                           string &out_clause) {
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_FUNCTION) {
		return false;
	}
	auto &fn = expr.Cast<BoundFunctionExpression>();
	auto function_name = StringUtil::Lower(fn.function.name);
	if (fn.children.empty()) {
		return false;
	}
	if (!IsColumnRef(fn.children[0].get())) {
		return false;
	}
	auto col_idx = GetColumnIndex(fn.children[0].get(), column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible) || !CanPushdownLike(col_idx, oracle_type_names)) {
		return false;
	}

	const auto &oracle_type = oracle_type_names[col_idx];
	const bool is_national = IsNationalCharOracleType(oracle_type);

	if (function_name == "~~" && fn.children.size() == 2) {
		string pattern_sql;
		if (!ConstantToSQL(*fn.children[1], pattern_sql, oracle_type) || pattern_sql == "NULL") {
			return false;
		}
		out_clause = StringUtil::Format("%s LIKE %s", ColumnRefSQL(names[col_idx]).c_str(), pattern_sql.c_str());
		return true;
	}

	if (function_name == "like_escape" && fn.children.size() == 3) {
		string pattern_sql;
		string escape_value;
		string escape_sql;
		if (!ConstantToSQL(*fn.children[1], pattern_sql, oracle_type) ||
		    !StringConstantValue(*fn.children[2], escape_value) || pattern_sql == "NULL" || escape_value.size() != 1 ||
		    !TryQuoteOracleStringLiteral(escape_value, is_national, escape_sql)) {
			return false;
		}
		out_clause = StringUtil::Format("%s LIKE %s ESCAPE %s", ColumnRefSQL(names[col_idx]).c_str(),
		                                pattern_sql.c_str(), escape_sql.c_str());
		return true;
	}

	if ((function_name == "prefix" || function_name == "suffix" || function_name == "contains") &&
	    fn.children.size() == 2) {
		string pattern;
		if (!StringConstantValue(*fn.children[1], pattern) || pattern.empty()) {
			return false;
		}
		auto escaped = EscapeOracleLikePattern(pattern);
		if (function_name == "prefix") {
			escaped += "%";
		} else if (function_name == "suffix") {
			escaped = "%" + escaped;
		} else {
			escaped = "%" + escaped + "%";
		}
		string pattern_sql;
		string escape_sql;
		if (!TryQuoteOracleStringLiteral(escaped, is_national, pattern_sql) ||
		    !TryQuoteOracleStringLiteral("\\", is_national, escape_sql)) {
			return false;
		}
		out_clause = StringUtil::Format("%s LIKE %s ESCAPE %s", ColumnRefSQL(names[col_idx]).c_str(),
		                                pattern_sql.c_str(), escape_sql.c_str());
		return true;
	}

	return false;
}

void OraclePushdownComplexFilter(ClientContext &, LogicalGet &get, FunctionData *bind_data_p,
                                 vector<unique_ptr<Expression>> &expressions) {
	auto &bind = bind_data_p->Cast<OracleBindData>();
	if (!bind.settings.enable_pushdown) {
		return;
	}

	if (HasDuplicateColumnNames(bind.original_names) || HasDuplicateColumnNames(bind.column_names)) {
		if (bind.settings.debug_show_queries || getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] pushdown: duplicate column names; leaving filters/projection to DuckDB\n");
		}
		return;
	}

	if (bind.settings.debug_show_queries || getenv("ORACLE_DEBUG")) {
		fprintf(stderr, "[oracle] pushdown: expressions=%lu, column_names=%lu\n", (unsigned long)expressions.size(),
		        (unsigned long)bind.column_names.size());
		for (idx_t i = 0; i < bind.column_names.size(); i++) {
			fprintf(stderr, "[oracle] pushdown: column_names[%lu]=%s\n", (unsigned long)i,
			        bind.column_names[i].c_str());
		}
	}

	OraclePushdownPlan plan;
	plan.clauses = bind.pushdown_clauses;
	for (auto &expr : expressions) {
		string clause;
		if (TryExtractComparison(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible,
		                         bind.oracle_type_names, clause) ||
		    TryExtractBetween(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible,
		                      bind.oracle_type_names, clause) ||
		    TryExtractIsNull(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, clause) ||
		    TryExtractIn(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, bind.oracle_type_names,
		                 clause) ||
		    TryExtractLike(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible, bind.oracle_type_names,
		                   clause)) {
			if (bind.settings.debug_show_queries || getenv("ORACLE_DEBUG")) {
				fprintf(stderr, "[oracle] pushdown: extracted clause: %s\n", clause.c_str());
			}
			plan.clauses.push_back(std::move(clause));
			continue;
		}
		if (bind.settings.debug_show_queries || getenv("ORACLE_DEBUG")) {
			fprintf(stderr, "[oracle] pushdown: could not extract expression type=%d\n", (int)expr->type);
		}
		plan.residual_expressions.push_back(std::move(expr));
	}

	plan.projected_names = bind.original_names;
	bind.pushdown_clauses = plan.clauses;
	bind.query = plan.BuildQuery(bind);
	if (bind.settings.debug_show_queries) {
		fprintf(stderr, "[oracle] pushdown query: %s\n", bind.query.c_str());
	}
	expressions = std::move(plan.residual_expressions);
}

} // namespace duckdb
