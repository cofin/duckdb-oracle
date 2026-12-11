#include "oracle_pushdown.hpp"
#include "oracle_table_function.hpp"
#include "oracle_utils.hpp"
#include "duckdb/catalog/catalog_entry/table_catalog_entry.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/date.hpp"
#include "duckdb/common/types/interval.hpp"
#include "duckdb/common/types/time.hpp"
#include "duckdb/common/types/timestamp.hpp"
#include "duckdb/parser/keyword_helper.hpp"
#include "duckdb/planner/expression/bound_between_expression.hpp"
#include "duckdb/planner/expression/bound_columnref_expression.hpp"
#include "duckdb/planner/expression/bound_comparison_expression.hpp"
#include "duckdb/planner/expression/bound_conjunction_expression.hpp"
#include "duckdb/planner/expression/bound_constant_expression.hpp"
#include "duckdb/planner/expression/bound_function_expression.hpp"
#include "duckdb/planner/expression/bound_operator_expression.hpp"
#include "duckdb/planner/expression/bound_reference_expression.hpp"
#include "duckdb/planner/filter/expression_filter.hpp"
#include "duckdb/storage/statistics/base_statistics.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace duckdb {

namespace {

constexpr idx_t MAX_PUSHDOWN_DEPTH = 32;
constexpr idx_t MAX_ORACLE_IN_ELEMENTS = 1000;

string ColumnRefSQL(const string &col_name) {
	return KeywordHelper::WriteQuotedAndEscaped(col_name, '"');
}

bool IsOracleTimeZoneType(const string &oracle_type_name) {
	return StringUtil::Upper(oracle_type_name).find("TIME ZONE") != string::npos;
}

bool FormatOracleUtcTimestampLiteral(timestamp_t ts_val, string &out_sql) {
	if (!ts_val.IsFinite()) {
		return false;
	}
	date_t date_part;
	dtime_t time_part;
	Timestamp::Convert(ts_val, date_part, time_part);
	int32_t year;
	int32_t month;
	int32_t day;
	Date::Convert(date_part, year, month, day);
	if (year < 1 || year > 9999) {
		return false;
	}
	int32_t hour;
	int32_t min;
	int32_t sec;
	int32_t micros;
	Time::Convert(time_part, hour, min, sec, micros);
	out_sql = StringUtil::Format("TIMESTAMP '%04d-%02d-%02d %02d:%02d:%02d.%06d +00:00'", year, month, day, hour, min,
	                             sec, micros);
	return true;
}

bool IsNationalCharOracleType(const string &oracle_type_name) {
	auto upper = StringUtil::Upper(oracle_type_name);
	StringUtil::Trim(upper);
	return upper == "NVARCHAR2" || upper == "NCHAR" || upper == "NATIONAL CHAR" || upper == "NATIONAL CHARACTER";
}

string OracleQuoteStringLiteral(const string &value, bool national = false) {
	return (national ? "N'" : "'") + StringUtil::Replace(value, "'", "''") + "'";
}

void AppendUnistrHex4(string &out, uint32_t code_unit) {
	static constexpr char kHex[] = "0123456789ABCDEF";
	out.push_back('\\');
	out.push_back(kHex[(code_unit >> 12) & 0xF]);
	out.push_back(kHex[(code_unit >> 8) & 0xF]);
	out.push_back(kHex[(code_unit >> 4) & 0xF]);
	out.push_back(kHex[code_unit & 0xF]);
}

bool TryQuoteOracleStringLiteral(const string &value, bool national, string &out_sql) {
	static constexpr size_t kMaxOracleVarcharLiteralBytes = 4000;
	static constexpr size_t kMaxOracleNCharLiteralBytes = 2000;
	if (value.find('\0') != string::npos) {
		return false;
	}
	if (!national) {
		auto escaped = StringUtil::Replace(value, "'", "''");
		if (escaped.size() > kMaxOracleVarcharLiteralBytes) {
			return false;
		}
		out_sql = "'" + escaped + "'";
		return true;
	}
	bool has_non_ascii = false;
	for (unsigned char ch : value) {
		if (ch >= 0x80) {
			has_non_ascii = true;
			break;
		}
	}
	if (!has_non_ascii) {
		auto escaped = StringUtil::Replace(value, "'", "''");
		if (escaped.size() > kMaxOracleNCharLiteralBytes) {
			return false;
		}
		out_sql = "N'" + escaped + "'";
		return true;
	}
	string body;
	body.reserve(MinValue<size_t>(value.size() * 2, kMaxOracleVarcharLiteralBytes));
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
			if (body.size() > kMaxOracleVarcharLiteralBytes) {
				return false;
			}
			i += 1;
			continue;
		}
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
		if (body.size() > kMaxOracleVarcharLiteralBytes) {
			return false;
		}
		i += seq_len;
	}
	out_sql = "UNISTR('" + body + "')";
	return true;
}

bool ConstantToSQL(const Expression &expr, string &out_sql, const string &oracle_type_name = "") {
	if (expr.GetExpressionType() != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto &c = expr.Cast<BoundConstantExpression>();
	const auto &val = c.GetValue();
	if (val.IsNull()) {
		out_sql = "NULL";
		return true;
	}

	switch (val.type().id()) {
	case LogicalTypeId::VARCHAR: {
		auto str_val = StringValue::Get(val);
		if (str_val.empty()) {
			return false;
		}
		return TryQuoteOracleStringLiteral(str_val, IsNationalCharOracleType(oracle_type_name), out_sql);
	}
	case LogicalTypeId::DATE: {
		auto date = DateValue::Get(val);
		if (!date.IsFinite()) {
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
		auto dval = val.GetValue<double>();
		if (!std::isfinite(dval)) {
			return false;
		}
		out_sql = val.ToString();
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
		out_sql = val.ToString();
		return true;
	case LogicalTypeId::TIMESTAMP_TZ:
		return FormatOracleUtcTimestampLiteral(TimestampValue::Get(val), out_sql);
	case LogicalTypeId::TIMESTAMP:
	case LogicalTypeId::TIMESTAMP_SEC:
	case LogicalTypeId::TIMESTAMP_MS:
	case LogicalTypeId::TIMESTAMP_NS: {
		auto ts_value = val.type().id() == LogicalTypeId::TIMESTAMP ? val : val.DefaultCastAs(LogicalType::TIMESTAMP);
		auto ts_val = TimestampValue::Get(ts_value);
		if (!ts_val.IsFinite()) {
			return false;
		}
		if (IsOracleTimeZoneType(oracle_type_name)) {
			return FormatOracleUtcTimestampLiteral(ts_val, out_sql);
		}
		date_t date_part;
		dtime_t time_part;
		Timestamp::Convert(ts_val, date_part, time_part);
		int32_t year, month, day;
		Date::Convert(date_part, year, month, day);
		if (year < 1 || year > 9999) {
			return false;
		}
		if (StringUtil::Upper(oracle_type_name) == "DATE" && (time_part.value % Interval::MICROS_PER_SEC == 0)) {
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

bool StringConstantValue(const Expression &expr, string &out_value) {
	if (expr.GetExpressionType() != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto &constant = expr.Cast<BoundConstantExpression>();
	const auto &val = constant.GetValue();
	if (val.IsNull() || val.type().id() != LogicalTypeId::VARCHAR) {
		return false;
	}
	out_value = val.GetValue<string>();
	return true;
}

string EscapeOracleLikePattern(const string &pattern) {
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

idx_t ResolveBoundRefColumnIndex(idx_t ref_idx, const vector<ColumnIndex> &column_ids) {
	if (ref_idx < column_ids.size()) {
		auto &column_id = column_ids[ref_idx];
		if (column_id.HasPrimaryIndex()) {
			return column_id.GetPrimaryIndex();
		}
	}
	return ref_idx;
}

bool IsColumnRef(const Expression *expr) {
	return expr->GetExpressionType() == ExpressionType::BOUND_REF ||
	       expr->GetExpressionType() == ExpressionType::BOUND_COLUMN_REF;
}

idx_t GetColumnIndex(const Expression *expr, const vector<ColumnIndex> &column_ids) {
	if (expr->GetExpressionType() == ExpressionType::BOUND_REF) {
		return ResolveBoundRefColumnIndex(expr->Cast<BoundReferenceExpression>().Index(), column_ids);
	}
	if (expr->GetExpressionType() == ExpressionType::BOUND_COLUMN_REF) {
		return ResolveBoundRefColumnIndex(expr->Cast<BoundColumnRefExpression>().Binding().column_index, column_ids);
	}
	return DConstants::INVALID_INDEX;
}

bool CanPushdownColumn(idx_t col_idx, const vector<string> &names, const vector<bool> &pushdown_eligible) {
	return col_idx != DConstants::INVALID_INDEX && col_idx < names.size() && col_idx < pushdown_eligible.size() &&
	       pushdown_eligible[col_idx];
}

bool CanPushdownLike(idx_t col_idx, const vector<string> &oracle_type_names) {
	if (col_idx >= oracle_type_names.size()) {
		return false;
	}
	auto oracle_type = StringUtil::Upper(oracle_type_names[col_idx]);
	return oracle_type == "VARCHAR2" || oracle_type == "NVARCHAR2" || oracle_type == "VARCHAR";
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

bool TryExtractComparison(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                          const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                          string &out_clause) {
	auto expr_type = expr.GetExpressionType();
	if (expr_type != ExpressionType::COMPARE_EQUAL && expr_type != ExpressionType::COMPARE_LESSTHAN &&
	    expr_type != ExpressionType::COMPARE_GREATERTHAN && expr_type != ExpressionType::COMPARE_LESSTHANOREQUALTO &&
	    expr_type != ExpressionType::COMPARE_GREATERTHANOREQUALTO && expr_type != ExpressionType::COMPARE_NOTEQUAL) {
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] TryExtractComparison: not a comparison, type=%d\n", (int)expr_type);
		}
		return false;
	}
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_FUNCTION) {
		return false;
	}
	auto &cmp = expr.Cast<BoundFunctionExpression>();
	const auto &left = BoundComparisonExpression::Left(cmp);
	const auto &right = BoundComparisonExpression::Right(cmp);
	if (OracleDebugEnabled()) {
		fprintf(stderr, "[oracle] TryExtractComparison: left_type=%d, right_type=%d\n", (int)left.GetExpressionType(),
		        (int)right.GetExpressionType());
	}
	const Expression *const_expr = nullptr;
	ExpressionType op_type = expr_type;

	idx_t col_idx = DConstants::INVALID_INDEX;
	if (IsColumnRef(&left) && right.GetExpressionType() == ExpressionType::VALUE_CONSTANT) {
		col_idx = GetColumnIndex(&left, column_ids);
		const_expr = &right;
	} else if (IsColumnRef(&right) && left.GetExpressionType() == ExpressionType::VALUE_CONSTANT) {
		col_idx = GetColumnIndex(&right, column_ids);
		const_expr = &left;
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
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] TryExtractComparison: no column_ref + VALUE_CONSTANT pattern\n");
		}
		return false;
	}

	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		if (OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] TryExtractComparison: col_idx=%lu >= names.size()=%lu\n", (unsigned long)col_idx,
			        (unsigned long)names.size());
		}
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	string const_sql;
	if (!ConstantToSQL(*const_expr, const_sql, oracle_type)) {
		if (OracleDebugEnabled()) {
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

bool TryExtractBetween(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                       const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                       string &out_clause) {
	if (expr.GetExpressionType() != ExpressionType::COMPARE_BETWEEN ||
	    expr.GetExpressionClass() != ExpressionClass::BOUND_FUNCTION) {
		return false;
	}
	auto &between = expr.Cast<BoundFunctionExpression>();
	const auto &input = BoundBetweenExpression::Input(between);
	const auto &lower = BoundBetweenExpression::LowerBound(between);
	const auto &upper = BoundBetweenExpression::UpperBound(between);
	if (!IsColumnRef(&input) || lower.GetExpressionType() != ExpressionType::VALUE_CONSTANT ||
	    upper.GetExpressionType() != ExpressionType::VALUE_CONSTANT) {
		return false;
	}
	auto col_idx = GetColumnIndex(&input, column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	string lower_sql;
	string upper_sql;
	if (!ConstantToSQL(lower, lower_sql, oracle_type) || !ConstantToSQL(upper, upper_sql, oracle_type)) {
		return false;
	}
	if (lower_sql == "NULL" || upper_sql == "NULL") {
		return false;
	}

	auto column = ColumnRefSQL(names[col_idx]);
	bool lower_inclusive = BoundBetweenExpression::LowerInclusive(between);
	bool upper_inclusive = BoundBetweenExpression::UpperInclusive(between);
	if (lower_inclusive && upper_inclusive) {
		out_clause = StringUtil::Format("%s BETWEEN %s AND %s", column.c_str(), lower_sql.c_str(), upper_sql.c_str());
	} else {
		auto lower_op = lower_inclusive ? ">=" : ">";
		auto upper_op = upper_inclusive ? "<=" : "<";
		out_clause = StringUtil::Format("%s %s %s AND %s %s %s", column.c_str(), lower_op, lower_sql.c_str(),
		                                column.c_str(), upper_op, upper_sql.c_str());
	}
	return true;
}

bool TryExtractIsNull(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                      const vector<bool> &pushdown_eligible, string &out_clause) {
	auto expr_type = expr.GetExpressionType();
	if (expr_type != ExpressionType::OPERATOR_IS_NULL && expr_type != ExpressionType::OPERATOR_IS_NOT_NULL) {
		return false;
	}
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_OPERATOR) {
		return false;
	}
	auto &op = expr.Cast<BoundOperatorExpression>();
	const auto &children = op.GetChildren();
	if (children.size() != 1) {
		return false;
	}

	idx_t col_idx = DConstants::INVALID_INDEX;
	if (IsColumnRef(children[0].get())) {
		col_idx = GetColumnIndex(children[0].get(), column_ids);
	} else {
		return false;
	}

	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	out_clause =
	    ColumnRefSQL(names[col_idx]) + (expr_type == ExpressionType::OPERATOR_IS_NULL ? " IS NULL" : " IS NOT NULL");
	return true;
}

bool TryExtractIn(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                  const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names, string &out_clause) {
	const Expression *in_expr = &expr;
	bool is_not_in = false;
	if (expr.GetExpressionType() == ExpressionType::OPERATOR_NOT &&
	    expr.GetExpressionClass() == ExpressionClass::BOUND_OPERATOR) {
		const auto &not_op = expr.Cast<BoundOperatorExpression>();
		const auto &not_children = not_op.GetChildren();
		if (not_children.size() != 1 || !not_children[0] ||
		    not_children[0]->GetExpressionType() != ExpressionType::COMPARE_IN) {
			return false;
		}
		in_expr = not_children[0].get();
		is_not_in = true;
	}
	auto expr_type = in_expr->GetExpressionType();
	if (expr_type == ExpressionType::COMPARE_NOT_IN) {
		is_not_in = true;
	} else if (expr_type != ExpressionType::COMPARE_IN) {
		return false;
	}
	if (in_expr->GetExpressionClass() != ExpressionClass::BOUND_OPERATOR) {
		return false;
	}
	const auto &op = in_expr->Cast<BoundOperatorExpression>();
	const auto &children = op.GetChildren();
	if (children.size() < 2 || children.size() > MAX_ORACLE_IN_ELEMENTS + 1 || !IsColumnRef(children[0].get())) {
		return false;
	}
	auto col_idx = GetColumnIndex(children[0].get(), column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible)) {
		return false;
	}
	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	vector<string> constants;
	constants.reserve(children.size() - 1);
	for (idx_t i = 1; i < children.size(); i++) {
		if (children[i]->GetExpressionType() != ExpressionType::VALUE_CONSTANT) {
			return false;
		}
		string constant_sql;
		if (!ConstantToSQL(*children[i], constant_sql, oracle_type) || constant_sql == "NULL") {
			return false;
		}
		constants.push_back(std::move(constant_sql));
	}
	const auto *in_op = is_not_in ? "NOT IN" : "IN";
	out_clause = StringUtil::Format("%s %s (%s)", ColumnRefSQL(names[col_idx]).c_str(), in_op,
	                                StringUtil::Join(constants, ", ").c_str());
	return true;
}

bool TryExtractLike(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                    const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                    string &out_clause) {
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_FUNCTION) {
		return false;
	}
	auto &fn = expr.Cast<BoundFunctionExpression>();
	auto function_name = StringUtil::Lower(fn.Function().GetName().GetIdentifierName());
	const auto &children = fn.GetChildren();
	if (children.empty()) {
		return false;
	}
	if (!IsColumnRef(children[0].get())) {
		return false;
	}
	auto col_idx = GetColumnIndex(children[0].get(), column_ids);
	if (!CanPushdownColumn(col_idx, names, pushdown_eligible) || !CanPushdownLike(col_idx, oracle_type_names)) {
		return false;
	}

	auto oracle_type = col_idx < oracle_type_names.size() ? oracle_type_names[col_idx] : string();
	const bool is_national = IsNationalCharOracleType(oracle_type);

	if (function_name == "~~" && children.size() == 2) {
		string pattern_sql;
		if (!ConstantToSQL(*children[1], pattern_sql, oracle_type) || pattern_sql == "NULL") {
			return false;
		}
		out_clause = StringUtil::Format("%s LIKE %s", ColumnRefSQL(names[col_idx]).c_str(), pattern_sql.c_str());
		return true;
	}

	if (function_name == "like_escape" && children.size() == 3) {
		string pattern_sql;
		string escape_value;
		if (!ConstantToSQL(*children[1], pattern_sql, oracle_type) ||
		    !StringConstantValue(*children[2], escape_value) || pattern_sql == "NULL" || escape_value.size() != 1) {
			return false;
		}
		string escape_sql;
		if (!TryQuoteOracleStringLiteral(escape_value, is_national, escape_sql)) {
			return false;
		}
		out_clause = StringUtil::Format("%s LIKE %s ESCAPE %s", ColumnRefSQL(names[col_idx]).c_str(),
		                                pattern_sql.c_str(), escape_sql.c_str());
		return true;
	}

	if ((function_name == "prefix" || function_name == "suffix" || function_name == "contains") &&
	    children.size() == 2) {
		string pattern;
		if (!StringConstantValue(*children[1], pattern) || pattern.empty()) {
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

bool TryExtractPredicate(Expression &expr, const vector<string> &names, const vector<ColumnIndex> &column_ids,
                         const vector<bool> &pushdown_eligible, const vector<string> &oracle_type_names,
                         string &out_clause, idx_t depth = 0) {
	if (depth > MAX_PUSHDOWN_DEPTH) {
		return false;
	}
	auto expr_type = expr.GetExpressionType();
	if (expr_type == ExpressionType::CONJUNCTION_OR || expr_type == ExpressionType::CONJUNCTION_AND) {
		if (expr.GetExpressionClass() != ExpressionClass::BOUND_CONJUNCTION) {
			return false;
		}
		auto &conj = expr.Cast<BoundConjunctionExpression>();
		const auto &children = conj.GetChildren();
		if (children.empty()) {
			return false;
		}
		vector<string> parts;
		parts.reserve(children.size());
		for (const auto &child : children) {
			if (!child) {
				return false;
			}
			string child_clause;
			if (!TryExtractPredicate(*child, names, column_ids, pushdown_eligible, oracle_type_names, child_clause,
			                         depth + 1)) {
				return false;
			}
			if (child->GetExpressionClass() == ExpressionClass::BOUND_CONJUNCTION) {
				parts.push_back(std::move(child_clause));
			} else {
				parts.push_back("(" + child_clause + ")");
			}
		}
		const char *joiner = expr_type == ExpressionType::CONJUNCTION_OR ? " OR " : " AND ";
		out_clause = "(" + StringUtil::Join(parts, joiner) + ")";
		return true;
	}
	return TryExtractComparison(expr, names, column_ids, pushdown_eligible, oracle_type_names, out_clause) ||
	       TryExtractBetween(expr, names, column_ids, pushdown_eligible, oracle_type_names, out_clause) ||
	       TryExtractIsNull(expr, names, column_ids, pushdown_eligible, out_clause) ||
	       TryExtractIn(expr, names, column_ids, pushdown_eligible, oracle_type_names, out_clause) ||
	       TryExtractLike(expr, names, column_ids, pushdown_eligible, oracle_type_names, out_clause);
}

bool ShouldDeferNullCheckToStats(ClientContext &context, const Expression &expr, const OracleBindData &bind,
                                 const vector<ColumnIndex> &column_ids) {
	if (!bind.table_entry) {
		return false;
	}
	auto expr_type = expr.GetExpressionType();
	if (expr_type != ExpressionType::OPERATOR_IS_NULL && expr_type != ExpressionType::OPERATOR_IS_NOT_NULL) {
		return false;
	}
	if (expr.GetExpressionClass() != ExpressionClass::BOUND_OPERATOR) {
		return false;
	}
	const auto &op = expr.Cast<BoundOperatorExpression>();
	const auto &children = op.GetChildren();
	if (children.size() != 1 || !children[0] || !IsColumnRef(children[0].get())) {
		return false;
	}
	auto col_idx = GetColumnIndex(children[0].get(), column_ids);
	if (col_idx == DConstants::INVALID_INDEX || col_idx >= bind.column_names.size()) {
		return false;
	}
	auto stats = bind.table_entry.get_mutable()->GetStatistics(context, col_idx);
	return stats && !stats->CanHaveNull();
}

void ExtractDynamicFilterExpr(const Expression &expr, idx_t bind_col_idx, const OracleBindData &bind,
                              vector<string> &clauses, idx_t depth) {
	if (depth > MAX_PUSHDOWN_DEPTH) {
		return;
	}
	if (auto optional_child = ExpressionFilter::GetOptionalFilterChild(expr)) {
		ExtractDynamicFilterExpr(*optional_child, bind_col_idx, bind, clauses, depth + 1);
		return;
	}
	auto expr_type = expr.GetExpressionType();
	if (expr_type == ExpressionType::CONJUNCTION_AND) {
		if (expr.GetExpressionClass() != ExpressionClass::BOUND_CONJUNCTION) {
			return;
		}
		const auto &conj = expr.Cast<BoundConjunctionExpression>();
		for (const auto &child : conj.GetChildren()) {
			if (child) {
				ExtractDynamicFilterExpr(*child, bind_col_idx, bind, clauses, depth + 1);
			}
		}
		return;
	}
	if (expr.GetExpressionClass() == ExpressionClass::BOUND_FUNCTION) {
		const auto &func = expr.Cast<BoundFunctionExpression>();
		if (!BoundComparisonExpression::IsComparison(expr) || func.GetChildren().size() != 2) {
			return;
		}
		ExpressionType cmp_type = ExpressionType::INVALID;
		auto const_expr = ExpressionFilter::TryGetColumnConstantComparison(func, cmp_type);
		if (!const_expr) {
			return;
		}
		string op;
		switch (cmp_type) {
		case ExpressionType::COMPARE_EQUAL:
			op = "=";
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
			return;
		}
		const auto &other = (&BoundComparisonExpression::Left(func) == const_expr.get())
		                        ? BoundComparisonExpression::Right(func)
		                        : BoundComparisonExpression::Left(func);
		if (other.GetExpressionClass() != ExpressionClass::BOUND_REF ||
		    other.Cast<BoundReferenceExpression>().Index() != 0) {
			return;
		}
		auto oracle_type =
		    bind_col_idx < bind.oracle_type_names.size() ? bind.oracle_type_names[bind_col_idx] : string();
		string const_sql;
		if (!ConstantToSQL(*const_expr, const_sql, oracle_type) || const_sql == "NULL") {
			return;
		}
		clauses.push_back(ColumnRefSQL(bind.column_names[bind_col_idx]) + " " + op + " " + const_sql);
		return;
	}
	if (expr_type == ExpressionType::COMPARE_IN) {
		if (expr.GetExpressionClass() != ExpressionClass::BOUND_OPERATOR) {
			return;
		}
		const auto &op = expr.Cast<BoundOperatorExpression>();
		const auto &children = op.GetChildren();
		if (children.size() < 2 || children.size() > MAX_ORACLE_IN_ELEMENTS + 1 || !children[0] ||
		    children[0]->GetExpressionClass() != ExpressionClass::BOUND_REF ||
		    children[0]->Cast<BoundReferenceExpression>().Index() != 0) {
			return;
		}
		auto oracle_type =
		    bind_col_idx < bind.oracle_type_names.size() ? bind.oracle_type_names[bind_col_idx] : string();
		vector<string> constants;
		constants.reserve(children.size() - 1);
		for (idx_t i = 1; i < children.size(); i++) {
			if (!children[i] || children[i]->GetExpressionType() != ExpressionType::VALUE_CONSTANT) {
				return;
			}
			string constant_sql;
			if (!ConstantToSQL(*children[i], constant_sql, oracle_type) || constant_sql == "NULL") {
				return;
			}
			constants.push_back(std::move(constant_sql));
		}
		clauses.push_back(StringUtil::Format("%s IN (%s)", ColumnRefSQL(bind.column_names[bind_col_idx]).c_str(),
		                                     StringUtil::Join(constants, ", ").c_str()));
	}
}

} // namespace

void OraclePushdownComplexFilter(ClientContext &context, LogicalGet &get, FunctionData *bind_data_p,
                                 vector<unique_ptr<Expression>> &expressions) {
	auto &bind = bind_data_p->Cast<OracleBindData>();
	if (!bind.settings.enable_pushdown) {
		return;
	}

	if (HasDuplicateColumnNames(bind.original_names) || HasDuplicateColumnNames(bind.column_names)) {
		if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] pushdown: duplicate column names; leaving filters/projection to DuckDB\n");
		}
		return;
	}

	if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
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
		if (!expr) {
			continue;
		}
		if (ShouldDeferNullCheckToStats(context, *expr, bind, get.GetColumnIds())) {
			if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
				fprintf(stderr,
				        "[oracle] pushdown: deferring null check on NOT NULL column to statistics propagator\n");
			}
			plan.residual_expressions.push_back(std::move(expr));
			continue;
		}
		string clause;
		if (TryExtractPredicate(*expr, bind.column_names, get.GetColumnIds(), bind.pushdown_eligible,
		                        bind.oracle_type_names, clause)) {
			if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
				fprintf(stderr, "[oracle] pushdown: extracted clause: %s\n", clause.c_str());
			}
			plan.clauses.push_back(std::move(clause));
			continue;
		}
		if (bind.settings.debug_show_queries || OracleDebugEnabled()) {
			fprintf(stderr, "[oracle] pushdown: could not extract expression type=%d\n",
			        static_cast<int>(expr->GetExpressionType()));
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

bool OracleSupportsPushdownType(const FunctionData &bind_data, idx_t col_idx) {
	const auto &bind = bind_data.Cast<OracleBindData>();
	return bind.settings.enable_pushdown && col_idx < bind.pushdown_eligible.size() &&
	       bind.pushdown_eligible[col_idx] && !HasDuplicateColumnNames(bind.original_names) &&
	       !HasDuplicateColumnNames(bind.column_names);
}

bool TryExtractOracleDynamicFilters(const OracleBindData &bind, const TableFilterSet &filters,
                                    const vector<ColumnIndex> &column_indexes, vector<string> &out_clauses) {
	if (!bind.settings.enable_pushdown || HasDuplicateColumnNames(bind.original_names) ||
	    HasDuplicateColumnNames(bind.column_names)) {
		return false;
	}

	for (const auto &entry : filters) {
		if (!entry.GetIndex().IsValid()) {
			continue;
		}
		auto col_pos = entry.GetIndex().GetIndex();
		if (col_pos >= column_indexes.size() || column_indexes[col_pos].IsVirtualColumn() ||
		    !column_indexes[col_pos].HasPrimaryIndex()) {
			continue;
		}
		auto bind_col_idx = column_indexes[col_pos].GetPrimaryIndex();
		if (!CanPushdownColumn(bind_col_idx, bind.column_names, bind.pushdown_eligible)) {
			continue;
		}
		const auto &filter = entry.Filter();
		if (filter.filter_type != TableFilterType::EXPRESSION_FILTER) {
			continue;
		}
		const auto &expr_filter = filter.Cast<ExpressionFilter>();
		if (!expr_filter.expr || expr_filter.column_indexes.size() > 1) {
			continue;
		}
		vector<string> extracted;
		ExtractDynamicFilterExpr(*expr_filter.expr, bind_col_idx, bind, extracted, 0);
		for (auto &clause : extracted) {
			if (std::find(bind.pushdown_clauses.begin(), bind.pushdown_clauses.end(), clause) !=
			        bind.pushdown_clauses.end() ||
			    std::find(out_clauses.begin(), out_clauses.end(), clause) != out_clauses.end()) {
				continue;
			}
			out_clauses.push_back(std::move(clause));
		}
	}

	return !out_clauses.empty();
}

void StripOptionalAndCollectStaticExpressions(const Expression &expr, vector<unique_ptr<Expression>> &out) {
	if (ExpressionFilter::IsOptionalExpression(expr)) {
		return;
	}
	if (expr.GetExpressionClass() == ExpressionClass::BOUND_CONJUNCTION &&
	    expr.GetExpressionType() == ExpressionType::CONJUNCTION_AND) {
		const auto &conj = expr.Cast<BoundConjunctionExpression>();
		for (const auto &child : conj.GetChildren()) {
			if (child) {
				StripOptionalAndCollectStaticExpressions(*child, out);
			}
		}
		return;
	}
	out.push_back(expr.Copy());
}

} // namespace duckdb
