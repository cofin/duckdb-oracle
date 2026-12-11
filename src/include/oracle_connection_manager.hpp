#pragma once

#include "duckdb/common/common.hpp"
#include "duckdb/common/types.hpp"
#include "duckdb/common/exception.hpp"
#include "oracle_oci_api.hpp"
#include "oracle_settings.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace duckdb {

struct OracleContext {
	std::shared_ptr<OCIEnv> env_owner;
	OCIEnv *envhp = nullptr;
	OCIError *errhp = nullptr;
	OCISvcCtx *svchp = nullptr;
	OCIServer *srvhp = nullptr;
	OCISession *authp = nullptr;
	std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();
	ub4 applied_call_timeout_ms = 0;
	ub4 applied_stmt_cache_size = 0;

	~OracleContext();
};

struct OracleConnectionPool {
	std::mutex lock;
	std::vector<std::shared_ptr<OracleContext>> idle;
	idx_t total = 0;
	idx_t limit = DEFAULT_ORACLE_CONNECTION_LIMIT;
	idx_t generation = 0;
	std::atomic<bool> stale {false};
	std::condition_variable cv;
};

struct OraclePoolKey {
	std::string connection_string;
	std::string wallet_path;

	bool operator==(const OraclePoolKey &other) const {
		return connection_string == other.connection_string && wallet_path == other.wallet_path;
	}
};

struct OraclePoolKeyHash {
	std::size_t operator()(const OraclePoolKey &key) const {
		auto connection_hash = std::hash<std::string> {}(key.connection_string);
		auto wallet_hash = std::hash<std::string> {}(key.wallet_path);
		return connection_hash ^
		       (wallet_hash + 0x9e3779b97f4a7c15ULL + (connection_hash << 6U) + (connection_hash >> 2U));
	}
};

struct OracleConnectionHandle {
	OracleConnectionHandle(std::shared_ptr<OracleConnectionPool> pool, std::shared_ptr<OracleContext> ctx,
	                       idx_t pool_generation = 0);
	~OracleConnectionHandle();

	std::shared_ptr<OracleContext> Get() {
		return ctx;
	}

	void MarkUnusable() {
		unusable = true;
	}

	void MarkTransactionDirty() noexcept {
		transaction_dirty = true;
	}

	void ClearTransactionDirty() noexcept {
		transaction_dirty = false;
	}

private:
	std::shared_ptr<OracleConnectionPool> pool;
	std::shared_ptr<OracleContext> ctx;
	idx_t pool_generation;
	bool unusable = false;
	bool transaction_dirty = false;
};

class OracleConnectionManager {
public:
	static OracleConnectionManager &Instance();

	std::shared_ptr<OracleConnectionHandle> Acquire(const std::string &connection_string,
	                                                const std::string &wallet_path, const OracleSettings &settings,
	                                                idx_t wait_timeout_ms = 10000);

	void Clear();

private:
	OracleConnectionManager();
	~OracleConnectionManager();

	std::shared_ptr<OCIEnv> GetOrCreateEnv();
	std::shared_ptr<OracleContext> CreateConnection(const std::string &connection_string,
	                                                const std::string &wallet_path, const OracleSettings &settings);

	std::mutex manager_mutex;
	std::shared_ptr<OCIEnv> env;
	std::unordered_map<OraclePoolKey, std::shared_ptr<OracleConnectionPool>, OraclePoolKeyHash> pools;
	idx_t generation = 0;
};

} // namespace duckdb
