#include "oracle_catalog_state.hpp"
#include "oracle_type_conversion.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types/value.hpp"
#include "duckdb/common/algorithm.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/vector_size.hpp"
#include <algorithm>
#include <mutex>
#include <memory>

namespace duckdb {
namespace {
static std::mutex &RegistryLock() {
	static std::mutex lock;
	return lock;
}

static std::vector<weak_ptr<OracleCatalogState>> &Registry() {
	static std::vector<weak_ptr<OracleCatalogState>> registry;
	return registry;
}

static unordered_map<string, weak_ptr<OracleCatalogState>> &AliasRegistry() {
	static unordered_map<string, weak_ptr<OracleCatalogState>> registry;
	return registry;
}

static vector<string> FirstColumnValues(const OracleResult &result) {
	vector<string> values;
	values.reserve(result.rows.size());
	for (auto &row : result.rows) {
		if (!row.empty()) {
			values.push_back(row[0]);
		}
	}
	return values;
}
static vector<string> ParseNormalizedObjectTypes(const string &object_types) {
	auto raw_types = StringUtil::Split(object_types, ',');
	vector<string> normalized;
	for (auto &raw : raw_types) {
		string token = raw;
		StringUtil::Trim(token);
		if (token.size() >= 2 && token.front() == '\'' && token.back() == '\'') {
			token = token.substr(1, token.size() - 2);
			StringUtil::Trim(token);
		}
		if (!token.empty()) {
			normalized.push_back(StringUtil::Upper(token));
		}
	}
	return normalized;
}
} // namespace

string OraclePartitionMetadata::ToDebugString() const {
	return StringUtil::Format(
	    "partitioned=%s;partitioning=%s;subpartitioning=%s;keys=%s;subkeys=%s;partitions=%s;"
	    "subpartitions=%s",
	    is_partitioned ? "true" : "false", partitioning_type.c_str(), subpartitioning_type.c_str(),
	    StringUtil::Join(partition_keys, ",").c_str(), StringUtil::Join(subpartition_keys, ",").c_str(),
	    StringUtil::Join(partition_names, ",").c_str(), StringUtil::Join(subpartition_names, ",").c_str());
}

void OracleCatalogState::InitializeMetadata() {
	string detected_current;
	string detected_session_user;
	OracleVersionInfo detected_version;
	bool version_ok = false;

	{
		OracleConnection conn;
		conn.Connect(connection_string, wallet_path, settings);
		try {
			auto result = conn.Query(
			    "SELECT SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA'), SYS_CONTEXT('USERENV', 'SESSION_USER') FROM DUAL");
			if (!result.rows.empty()) {
				const auto &row = result.rows[0];
				if (!row.empty() && !row[0].empty()) {
					detected_current = row[0];
				}
				if (row.size() >= 2 && !row[1].empty()) {
					detected_session_user = row[1];
				}
			}
		} catch (const std::exception &) {
		}
		version_ok = ProbeOracleVersionWithConnection(conn, detected_version);
	}

	lock_guard<std::mutex> guard(lock);
	if (current_schema.empty() && !detected_current.empty()) {
		current_schema = std::move(detected_current);
	}
	if (!detected_session_user.empty()) {
		session_user = std::move(detected_session_user);
	}
	if (!version_detected && version_ok) {
		version_info = detected_version;
		version_detected = true;
	}
}

OracleResult OracleCatalogState::ExecuteMetadataQuery(const std::string &query) {
	OracleConnection conn;
	conn.Connect(connection_string, wallet_path, settings);
	return conn.Query(query);
}

OracleResult OracleCatalogState::ExecuteMetadataQueryWithStringBinds(const std::string &query,
                                                                     const std::vector<std::string> &bind_values) {
	OracleConnection conn;
	conn.Connect(connection_string, wallet_path, settings);
	return conn.QueryWithStringBinds(query, bind_values);
}

void OracleCatalogState::ApplyOptions(const unordered_map<string, Value> &options) {
	case_insensitive_map_t<Value> ci_options;
	for (auto &entry : options) {
		auto key = StringUtil::Lower(entry.first);
		if (key == "secret" || key == "wallet_path" || key == "type" || key == "read_only" || key == "readwrite" ||
		    key == "read_write") {
			continue;
		}
		if (key == "current_schema" || key == "oracle_current_schema") {
			lock_guard<std::mutex> guard(lock);
			configured_current_schema = entry.second.ToString();
			current_schema = configured_current_schema;
		} else if (key == "enable_pushdown" || key == "oracle_enable_pushdown" || key == "prefetch_rows" ||
		           key == "oracle_prefetch_rows" || key == "prefetch_memory" || key == "oracle_prefetch_memory" ||
		           key == "array_size" || key == "oracle_array_size" || key == "connection_cache" ||
		           key == "oracle_connection_cache" || key == "connection_limit" || key == "oracle_connection_limit" ||
		           key == "debug_show_queries" || key == "oracle_debug_show_queries" || key == "lazy_schema_loading" ||
		           key == "oracle_lazy_schema_loading" || key == "metadata_object_types" ||
		           key == "oracle_metadata_object_types" || key == "metadata_result_limit" ||
		           key == "oracle_metadata_result_limit" || key == "use_current_schema" ||
		           key == "oracle_use_current_schema" || key == "enable_spatial_types" ||
		           key == "oracle_enable_spatial_types" || key == "spatial_as_wkt" || key == "oracle_spatial_as_wkt" ||
		           key == "number_as" || key == "oracle_number_as" || key == "call_timeout_ms" ||
		           key == "oracle_call_timeout_ms" || key == "stmt_cache_size" || key == "oracle_stmt_cache_size") {
			ci_options[entry.first] = entry.second;
		} else {
			throw InvalidInputException("Unknown Oracle attach option \"%s\"", entry.first.c_str());
		}
	}
	ApplyAttachOptions(ci_options, settings);
}

void OracleCatalogState::ClearCaches() {
	lock_guard<std::mutex> guard(lock);
	schema_cache.clear();
	object_cache.clear();
	current_schema = configured_current_schema;
	cache_generation.fetch_add(1, std::memory_order_acq_rel);
}

void OracleCatalogState::Register(const shared_ptr<OracleCatalogState> &state, const string &alias) {
	lock_guard<std::mutex> guard(RegistryLock());
	auto &registry = Registry();
	registry.erase(std::remove_if(registry.begin(), registry.end(),
	                              [](const weak_ptr<OracleCatalogState> &entry) { return entry.expired(); }),
	               registry.end());
	registry.push_back(weak_ptr<OracleCatalogState>(state));

	auto &alias_registry = AliasRegistry();
	for (auto it = alias_registry.begin(); it != alias_registry.end();) {
		if (it->second.expired()) {
			it = alias_registry.erase(it);
		} else {
			++it;
		}
	}
	if (!alias.empty()) {
		auto key = StringUtil::Lower(alias);
		alias_registry[key] = weak_ptr<OracleCatalogState>(state);
	}
}

void OracleCatalogState::ClearAllCaches() {
	lock_guard<std::mutex> guard(RegistryLock());
	auto &registry = Registry();
	for (auto it = registry.begin(); it != registry.end();) {
		auto ptr = it->lock();
		if (!ptr) {
			it = registry.erase(it);
			continue;
		}
		ptr->ClearCaches();
		++it;
	}
}

shared_ptr<OracleCatalogState> OracleCatalogState::LookupByAlias(const string &alias) {
	lock_guard<std::mutex> guard(RegistryLock());
	auto key = StringUtil::Lower(alias);
	auto &areg = AliasRegistry();
	auto entry = areg.find(key);
	if (entry == areg.end()) {
		return nullptr;
	}
	auto ptr = entry->second.lock();
	if (!ptr) {
		areg.erase(entry);
		return nullptr;
	}
	return ptr;
}

void OracleCatalogState::DetectCurrentSchema() {
	{
		lock_guard<std::mutex> guard(lock);
		if (!current_schema.empty()) {
			return;
		}
	}
	string detected_current;
	string detected_session_user;
	try {
		auto result = ExecuteMetadataQuery(
		    "SELECT SYS_CONTEXT('USERENV', 'CURRENT_SCHEMA'), SYS_CONTEXT('USERENV', 'SESSION_USER') FROM DUAL");
		if (!result.rows.empty()) {
			const auto &row = result.rows[0];
			if (!row.empty() && !row[0].empty()) {
				detected_current = row[0];
			}
			if (row.size() >= 2 && !row[1].empty()) {
				detected_session_user = row[1];
			}
		}
	} catch (const std::exception &) {
		return;
	}
	lock_guard<std::mutex> guard(lock);
	if (current_schema.empty() && !detected_current.empty()) {
		current_schema = std::move(detected_current);
	}
	if (session_user.empty() && !detected_session_user.empty()) {
		session_user = std::move(detected_session_user);
	}
}

string OracleCatalogState::GetCurrentSchema() const {
	lock_guard<std::mutex> guard(lock);
	return current_schema;
}

string OracleCatalogState::GetSessionUser() const {
	lock_guard<std::mutex> guard(lock);
	return session_user;
}

bool OracleCatalogState::IsSessionUserOwner(const string &owner) const {
	lock_guard<std::mutex> guard(lock);
	return !session_user.empty() && owner == session_user;
}

OracleVersionInfo OracleCatalogState::GetVersionInfo() {
	{
		lock_guard<std::mutex> guard(lock);
		if (version_detected) {
			return version_info;
		}
	}

	OracleVersionInfo detected_version;
	bool version_ok = false;
	try {
		OracleConnection conn;
		conn.Connect(connection_string, wallet_path, settings);
		version_ok = ProbeOracleVersionWithConnection(conn, detected_version);
	} catch (const std::exception &e) {
		if (settings.debug_show_queries) {
			fprintf(stderr, "[oracle] Version detection connection failed: %s\n", e.what());
		}
	}

	lock_guard<std::mutex> guard(lock);
	if (!version_detected && version_ok) {
		version_info = detected_version;
		version_detected = true;
	}
	return version_info;
}

vector<string> OracleCatalogState::ListSchemas() {
	uint64_t gen = 0;
	string current;
	{
		lock_guard<std::mutex> guard(lock);
		if (!schema_cache.empty()) {
			return schema_cache;
		}
		gen = GetCacheGeneration();
		current = current_schema;
	}

	vector<string> schemas;
	if (settings.lazy_schema_loading) {
		if (current.empty()) {
			DetectCurrentSchema();
			current = GetCurrentSchema();
		}
		if (!current.empty()) {
			if (settings.use_current_schema) {
				schemas.push_back("main");
			}
			if (current != "main") {
				schemas.push_back(current);
			}
			lock_guard<std::mutex> guard(lock);
			if (GetCacheGeneration() == gen && schema_cache.empty()) {
				schema_cache = schemas;
			}
			return schemas;
		}
	}

	if (settings.use_current_schema) {
		schemas.push_back("main");
	}
	auto result = ExecuteMetadataQuery("SELECT username FROM all_users ORDER BY username");
	for (auto &row : result.rows) {
		if (!row.empty() && row[0] != "main") {
			schemas.push_back(row[0]);
		}
	}

	lock_guard<std::mutex> guard(lock);
	if (GetCacheGeneration() == gen && schema_cache.empty()) {
		schema_cache = schemas;
	}
	return schemas;
}

vector<string> OracleCatalogState::ListObjects(const string &schema, const string &object_types) {
	auto cache_key = schema + ":" + object_types;
	uint64_t gen = 0;
	bool use_user_views = false;
	{
		lock_guard<std::mutex> guard(lock);
		auto entry = object_cache.find(cache_key);
		if (entry != object_cache.end()) {
			return entry->second;
		}
		gen = GetCacheGeneration();
		use_user_views = !session_user.empty() && schema == session_user;
	}

	auto normalized_types = ParseNormalizedObjectTypes(object_types);
	if (normalized_types.empty()) {
		lock_guard<std::mutex> guard(lock);
		if (GetCacheGeneration() == gen) {
			object_cache.emplace(cache_key, vector<string> {});
		}
		return {};
	}

	const bool schema_upper = IsUppercaseOracleIdentifier(schema);

	vector<string> placeholders;
	placeholders.reserve(normalized_types.size());
	vector<string> bind_values;
	string owner_pred;
	if (!use_user_views) {
		bind_values.reserve((schema_upper ? 1 : 2) + normalized_types.size());
		owner_pred = BuildOracleIdentifierPredicate("o.owner", schema, schema_upper, bind_values);
	} else {
		bind_values.reserve(normalized_types.size());
	}
	for (const auto &type : normalized_types) {
		bind_values.push_back(type);
		placeholders.push_back(":" + std::to_string(bind_values.size()));
	}
	string types_sql = StringUtil::Join(placeholders, ", ");

	auto metadata_result_limit = OracleEffectiveMetadataResultLimit(settings);
	string query;
	if (use_user_views) {
		query = StringUtil::Format(
		    "SELECT * FROM ("
		    "SELECT DISTINCT o.object_name FROM user_objects o "
		    "WHERE o.object_type IN (%s) "
		    "AND (o.object_type != 'SYNONYM' OR EXISTS ("
		    "SELECT 1 FROM user_synonyms s "
		    "JOIN all_objects target_obj ON target_obj.owner = s.table_owner AND target_obj.object_name = s.table_name "
		    "WHERE s.synonym_name = o.object_name "
		    "AND s.db_link IS NULL AND target_obj.object_type IN ('TABLE', 'VIEW', 'MATERIALIZED VIEW')"
		    ")) "
		    "ORDER BY o.object_name"
		    ") WHERE ROWNUM <= %llu",
		    types_sql.c_str(), static_cast<uint64_t>(metadata_result_limit));
	} else {
		query = StringUtil::Format(
		    "SELECT * FROM ("
		    "SELECT DISTINCT o.object_name FROM all_objects o "
		    "WHERE %s AND o.object_type IN (%s) "
		    "AND (o.object_type != 'SYNONYM' OR EXISTS ("
		    "SELECT 1 FROM all_synonyms s "
		    "JOIN all_objects target_obj ON target_obj.owner = s.table_owner AND target_obj.object_name = s.table_name "
		    "WHERE s.owner = o.owner AND s.synonym_name = o.object_name "
		    "AND s.db_link IS NULL AND target_obj.object_type IN ('TABLE', 'VIEW', 'MATERIALIZED VIEW')"
		    ")) "
		    "ORDER BY o.object_name"
		    ") WHERE ROWNUM <= %llu",
		    owner_pred.c_str(), types_sql.c_str(), static_cast<uint64_t>(metadata_result_limit));
	}

	auto result = ExecuteMetadataQueryWithStringBinds(query, bind_values);
	vector<string> objects;
	for (auto &row : result.rows) {
		if (!row.empty()) {
			objects.push_back(row[0]);
		}
	}

	if (objects.size() >= metadata_result_limit) {
		fprintf(stderr,
		        "[oracle] Warning: Metadata enumeration limit reached (%lu objects). "
		        "Tables beyond this limit are still accessible via on-demand loading, "
		        "but may not appear in autocomplete. Increase oracle_metadata_result_limit "
		        "or filter with oracle_metadata_object_types for better discovery.\n",
		        (unsigned long)metadata_result_limit);
	}

	lock_guard<std::mutex> guard(lock);
	if (GetCacheGeneration() == gen) {
		object_cache.emplace(cache_key, objects);
	}
	return objects;
}

OraclePartitionMetadata OracleCatalogState::LoadPartitionMetadata(const string &schema, const string &table) {
	try {
		OracleConnection conn;
		conn.Connect(connection_string, wallet_path, settings);
		return LoadPartitionMetadataWithConnection(conn, schema, table);
	} catch (...) {
		return OraclePartitionMetadata();
	}
}

OraclePartitionMetadata OracleCatalogState::LoadPartitionMetadataWithConnection(OracleConnection &conn,
                                                                                const string &schema,
                                                                                const string &table) {
	OraclePartitionMetadata metadata;
	try {
		const bool use_user_views = IsSessionUserOwner(schema);
		const bool table_upper = IsUppercaseOracleIdentifier(table);
		string resolved_owner;
		string resolved_table;

		if (use_user_views) {
			vector<string> bind_values;
			auto table_pred = BuildOracleIdentifierPredicate("table_name", table, table_upper, bind_values);
			string order_sql;
			if (!table_upper) {
				bind_values.push_back(table);
				order_sql =
				    " ORDER BY CASE WHEN table_name = :" + std::to_string(bind_values.size()) + " THEN 0 ELSE 1 END";
			}
			auto table_query = StringUtil::Format("SELECT table_name, partitioning_type, subpartitioning_type "
			                                      "FROM user_part_tables WHERE %s%s FETCH FIRST 1 ROWS ONLY",
			                                      table_pred.c_str(), order_sql.c_str());
			auto table_result = conn.QueryWithStringBinds(table_query, bind_values);
			if (table_result.rows.empty() || table_result.rows[0].size() < 3) {
				return metadata;
			}
			resolved_owner = GetSessionUser();
			resolved_table = table_result.rows[0][0];
			metadata.is_partitioned = true;
			metadata.partitioning_type = table_result.rows[0][1];
			metadata.subpartitioning_type = table_result.rows[0][2];
		} else {
			const bool schema_upper = IsUppercaseOracleIdentifier(schema);
			vector<string> bind_values;
			auto owner_pred = BuildOracleIdentifierPredicate("owner", schema, schema_upper, bind_values);
			auto table_pred = BuildOracleIdentifierPredicate("table_name", table, table_upper, bind_values);
			vector<string> order_terms;
			if (!schema_upper) {
				bind_values.push_back(schema);
				order_terms.push_back("CASE WHEN owner = :" + std::to_string(bind_values.size()) +
				                      " THEN 0 ELSE 1 END");
			}
			if (!table_upper) {
				bind_values.push_back(table);
				order_terms.push_back("CASE WHEN table_name = :" + std::to_string(bind_values.size()) +
				                      " THEN 0 ELSE 1 END");
			}
			string order_sql = order_terms.empty() ? "" : (" ORDER BY " + StringUtil::Join(order_terms, ", "));
			auto table_query = StringUtil::Format("SELECT owner, table_name, partitioning_type, subpartitioning_type "
			                                      "FROM all_part_tables WHERE %s AND %s%s FETCH FIRST 1 ROWS ONLY",
			                                      owner_pred.c_str(), table_pred.c_str(), order_sql.c_str());
			auto table_result = conn.QueryWithStringBinds(table_query, bind_values);
			if (table_result.rows.empty() || table_result.rows[0].size() < 4) {
				return metadata;
			}
			resolved_owner = table_result.rows[0][0];
			resolved_table = table_result.rows[0][1];
			metadata.is_partitioned = true;
			metadata.partitioning_type = table_result.rows[0][2];
			metadata.subpartitioning_type = table_result.rows[0][3];
		}

		const bool use_user_views_resolved = use_user_views || IsSessionUserOwner(resolved_owner);
		const bool has_subpartitions =
		    !metadata.subpartitioning_type.empty() && !StringUtil::CIEquals(metadata.subpartitioning_type, "NONE");

		OracleResult key_result;
		if (use_user_views_resolved) {
			key_result = conn.QueryWithStringBinds("SELECT column_name FROM user_part_key_columns "
			                                       "WHERE name = :1 AND object_type = 'TABLE' "
			                                       "ORDER BY column_position",
			                                       {resolved_table});
		} else {
			key_result = conn.QueryWithStringBinds("SELECT column_name FROM all_part_key_columns "
			                                       "WHERE owner = :1 AND name = :2 AND object_type = 'TABLE' "
			                                       "ORDER BY column_position",
			                                       {resolved_owner, resolved_table});
		}
		metadata.partition_keys = FirstColumnValues(key_result);

		if (has_subpartitions) {
			try {
				OracleResult subkey_result;
				if (use_user_views_resolved) {
					subkey_result = conn.QueryWithStringBinds("SELECT column_name FROM user_subpart_key_columns "
					                                          "WHERE name = :1 AND object_type = 'TABLE' "
					                                          "ORDER BY column_position",
					                                          {resolved_table});
				} else {
					subkey_result =
					    conn.QueryWithStringBinds("SELECT column_name FROM all_subpart_key_columns "
					                              "WHERE owner = :1 AND name = :2 AND object_type = 'TABLE' "
					                              "ORDER BY column_position",
					                              {resolved_owner, resolved_table});
				}
				metadata.subpartition_keys = FirstColumnValues(subkey_result);
			} catch (...) {
				metadata.subpartition_keys.clear();
			}
		}

		auto metadata_result_limit = OracleEffectiveMetadataResultLimit(settings);
		auto limit_sql = std::to_string(metadata_result_limit);
		OracleResult partition_result;
		if (use_user_views_resolved) {
			auto partition_query = StringUtil::Format("SELECT partition_name FROM ("
			                                          "SELECT partition_name FROM user_tab_partitions "
			                                          "WHERE table_name = :1 "
			                                          "ORDER BY partition_position"
			                                          ") WHERE ROWNUM <= %s",
			                                          limit_sql.c_str());
			partition_result = conn.QueryWithStringBinds(partition_query, {resolved_table});
		} else {
			auto partition_query = StringUtil::Format("SELECT partition_name FROM ("
			                                          "SELECT partition_name FROM all_tab_partitions "
			                                          "WHERE table_owner = :1 AND table_name = :2 "
			                                          "ORDER BY partition_position"
			                                          ") WHERE ROWNUM <= %s",
			                                          limit_sql.c_str());
			partition_result = conn.QueryWithStringBinds(partition_query, {resolved_owner, resolved_table});
		}
		metadata.partition_names = FirstColumnValues(partition_result);

		if (has_subpartitions) {
			try {
				OracleResult subpartition_result;
				if (use_user_views_resolved) {
					auto subpartition_query = StringUtil::Format("SELECT subpartition_name FROM ("
					                                             "SELECT subpartition_name FROM user_tab_subpartitions "
					                                             "WHERE table_name = :1 "
					                                             "ORDER BY subpartition_position"
					                                             ") WHERE ROWNUM <= %s",
					                                             limit_sql.c_str());
					subpartition_result = conn.QueryWithStringBinds(subpartition_query, {resolved_table});
				} else {
					auto subpartition_query = StringUtil::Format("SELECT subpartition_name FROM ("
					                                             "SELECT subpartition_name FROM all_tab_subpartitions "
					                                             "WHERE table_owner = :1 AND table_name = :2 "
					                                             "ORDER BY subpartition_position"
					                                             ") WHERE ROWNUM <= %s",
					                                             limit_sql.c_str());
					subpartition_result =
					    conn.QueryWithStringBinds(subpartition_query, {resolved_owner, resolved_table});
				}
				metadata.subpartition_names = FirstColumnValues(subpartition_result);
			} catch (...) {
				metadata.subpartition_names.clear();
			}
		}
	} catch (...) {
		return OraclePartitionMetadata();
	}
	return metadata;
}

pair<string, string> OracleCatalogState::ResolveSynonym(const string &schema, const string &synonym_name, bool &found) {
	auto query = "SELECT s.table_owner, s.table_name FROM all_synonyms s "
	             "WHERE (s.owner = :1 OR s.owner = UPPER(:2) OR s.owner = 'PUBLIC') "
	             "AND (s.synonym_name = :3 OR s.synonym_name = UPPER(:4)) "
	             "AND s.db_link IS NULL "
	             "AND EXISTS ("
	             "SELECT 1 FROM all_objects o "
	             "WHERE o.owner = s.table_owner AND o.object_name = s.table_name "
	             "AND o.object_type IN ('TABLE', 'VIEW', 'MATERIALIZED VIEW')"
	             ") "
	             "ORDER BY CASE WHEN s.owner = :5 THEN 0 WHEN s.owner = UPPER(:6) THEN 1 ELSE 2 END, "
	             "CASE WHEN s.synonym_name = :7 THEN 0 WHEN s.synonym_name = UPPER(:8) THEN 1 ELSE 2 END "
	             "FETCH FIRST 1 ROWS ONLY";

	auto result = ExecuteMetadataQueryWithStringBinds(
	    query, {schema, schema, synonym_name, synonym_name, schema, schema, synonym_name, synonym_name});
	if (result.rows.empty() || result.rows[0].size() < 2) {
		found = false;
		return std::make_pair("", "");
	}

	found = true;
	return std::make_pair(result.rows[0][0], result.rows[0][1]);
}

bool OracleCatalogState::GetObjectName(const string &schema, const string &object, const string &object_type,
                                       string &out_owner, string &out_name) {
	auto normalized_types = ParseNormalizedObjectTypes(object_type);
	if (normalized_types.empty()) {
		normalized_types = {"TABLE", "VIEW", "MATERIALIZED VIEW"};
	}

	const bool use_user_views = IsSessionUserOwner(schema);
	const bool object_upper = IsUppercaseOracleIdentifier(object);

	if (use_user_views) {
		vector<string> bind_values;
		auto object_pred = BuildOracleIdentifierPredicate("object_name", object, object_upper, bind_values);
		vector<string> placeholders;
		placeholders.reserve(normalized_types.size());
		for (const auto &type : normalized_types) {
			bind_values.push_back(type);
			placeholders.push_back(":" + std::to_string(bind_values.size()));
		}
		auto types_sql = StringUtil::Join(placeholders, ", ");

		string order_sql;
		if (object_upper) {
			order_sql = "ORDER BY object_name";
		} else {
			bind_values.push_back(object);
			auto p1 = std::to_string(bind_values.size());
			bind_values.push_back(object);
			auto p2 = std::to_string(bind_values.size());
			order_sql = StringUtil::Format(
			    "ORDER BY CASE WHEN object_name = :%s THEN 0 WHEN object_name = UPPER(:%s) THEN 1 ELSE 2 END, "
			    "object_name",
			    p1.c_str(), p2.c_str());
		}

		auto query = StringUtil::Format("SELECT object_name FROM user_objects "
		                                "WHERE %s AND object_type IN (%s) %s "
		                                "FETCH FIRST 1 ROWS ONLY",
		                                object_pred.c_str(), types_sql.c_str(), order_sql.c_str());
		auto result = ExecuteMetadataQueryWithStringBinds(query, bind_values);
		if (!result.rows.empty() && !result.rows[0].empty()) {
			out_owner = GetSessionUser();
			out_name = result.rows[0][0];
			return true;
		}
		return false;
	}

	const bool schema_upper = IsUppercaseOracleIdentifier(schema);
	vector<string> bind_values;
	auto owner_pred = BuildOracleIdentifierPredicate("owner", schema, schema_upper, bind_values);
	auto object_pred = BuildOracleIdentifierPredicate("object_name", object, object_upper, bind_values);

	vector<string> placeholders;
	placeholders.reserve(normalized_types.size());
	for (const auto &type : normalized_types) {
		bind_values.push_back(type);
		placeholders.push_back(":" + std::to_string(bind_values.size()));
	}
	auto types_sql = StringUtil::Join(placeholders, ", ");

	vector<string> order_terms;
	if (!schema_upper) {
		bind_values.push_back(schema);
		auto p1 = std::to_string(bind_values.size());
		bind_values.push_back(schema);
		auto p2 = std::to_string(bind_values.size());
		order_terms.push_back(StringUtil::Format(
		    "CASE WHEN owner = :%s THEN 0 WHEN owner = UPPER(:%s) THEN 1 ELSE 2 END", p1.c_str(), p2.c_str()));
	}
	if (!object_upper) {
		bind_values.push_back(object);
		auto p3 = std::to_string(bind_values.size());
		bind_values.push_back(object);
		auto p4 = std::to_string(bind_values.size());
		order_terms.push_back(
		    StringUtil::Format("CASE WHEN object_name = :%s THEN 0 WHEN object_name = UPPER(:%s) THEN 1 ELSE 2 END",
		                       p3.c_str(), p4.c_str()));
	}
	order_terms.push_back("owner");
	order_terms.push_back("object_name");
	auto order_sql = StringUtil::Join(order_terms, ", ");

	auto query = StringUtil::Format("SELECT owner, object_name FROM all_objects "
	                                "WHERE %s AND %s AND object_type IN (%s) "
	                                "ORDER BY %s "
	                                "FETCH FIRST 1 ROWS ONLY",
	                                owner_pred.c_str(), object_pred.c_str(), types_sql.c_str(), order_sql.c_str());

	auto result = ExecuteMetadataQueryWithStringBinds(query, bind_values);
	if (!result.rows.empty() && result.rows[0].size() >= 2) {
		out_owner = result.rows[0][0];
		out_name = result.rows[0][1];
		return true;
	}
	return false;
}

string OracleCatalogState::GetRealSchemaName(const string &name) {
	if (IsSessionUserOwner(name)) {
		return name;
	}

	OracleResult result;
	if (IsUppercaseOracleIdentifier(name)) {
		result = ExecuteMetadataQueryWithStringBinds(
		    "SELECT username FROM all_users WHERE username = :1 FETCH FIRST 1 ROWS ONLY", {name});
	} else {
		result = ExecuteMetadataQueryWithStringBinds("SELECT username FROM all_users "
		                                             "WHERE (username = :1 OR username = UPPER(:2)) "
		                                             "ORDER BY CASE WHEN username = :3 THEN 0 ELSE 1 END, username "
		                                             "FETCH FIRST 1 ROWS ONLY",
		                                             {name, name, name});
	}
	if (!result.rows.empty() && !result.rows[0].empty()) {
		return result.rows[0][0];
	}
	auto current = GetCurrentSchema();
	if (!current.empty() && StringUtil::CIEquals(name, current)) {
		return current;
	}
	return "";
}

bool OracleCatalogState::ProbeOracleVersionWithConnection(OracleConnection &conn,
                                                          OracleVersionInfo &out_version) const {
	string version_str;
	bool any_query_succeeded = false;

	try {
		auto result = conn.Query("SELECT VERSION_FULL FROM V$INSTANCE");
		any_query_succeeded = true;
		if (!result.rows.empty() && !result.rows[0].empty()) {
			version_str = result.rows[0][0];
			StringUtil::Trim(version_str);
		}
	} catch (const std::exception &e) {
		if (settings.debug_show_queries) {
			fprintf(stderr, "[oracle] V$INSTANCE version detection failed: %s\n", e.what());
		}
	}

	if (version_str.empty()) {
		try {
			auto result = conn.Query("SELECT VERSION FROM PRODUCT_COMPONENT_VERSION WHERE ROWNUM = 1");
			any_query_succeeded = true;
			if (!result.rows.empty() && !result.rows[0].empty()) {
				version_str = result.rows[0][0];
				StringUtil::Trim(version_str);
			}
		} catch (const std::exception &e) {
			if (settings.debug_show_queries) {
				fprintf(stderr, "[oracle] PRODUCT_COMPONENT_VERSION detection failed: %s\n", e.what());
			}
		}
	}

	if (!version_str.empty()) {
		out_version = OracleVersionInfo {};
		auto parts = StringUtil::Split(version_str, '.');
		int32_t parsed = 0;
		if (!parts.empty() && TryParseOracleMetadataInt(parts[0], parsed)) {
			out_version.major = parsed;
		}
		if (parts.size() >= 2 && TryParseOracleMetadataInt(parts[1], parsed)) {
			out_version.minor = parsed;
		}
		if (parts.size() >= 3 && TryParseOracleMetadataInt(parts[2], parsed)) {
			out_version.patch = parsed;
		}

		out_version.supports_json_type = (out_version.major >= 21);
		out_version.supports_vector = (out_version.major >= 23);
		out_version.supports_vector_serialize =
		    (out_version.major > 23) || (out_version.major == 23 && out_version.minor >= 4);

		if (settings.debug_show_queries) {
			fprintf(stderr, "[oracle] Detected Oracle version: %d.%d.%d (JSON=%s, VECTOR=%s, VECTOR_SERIALIZE=%s)\n",
			        out_version.major, out_version.minor, out_version.patch,
			        out_version.supports_json_type ? "yes" : "no", out_version.supports_vector ? "yes" : "no",
			        out_version.supports_vector_serialize ? "yes" : "no");
		}
		return true;
	}
	return any_query_succeeded;
}

} // namespace duckdb
