#include "oracle_connection_manager.hpp"
#include "oracle_utils.hpp"
#include "duckdb/common/limits.hpp"
#include "duckdb/common/string_util.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace duckdb {

namespace {

constexpr auto IDLE_PING_THRESHOLD = std::chrono::seconds(30);
constexpr ub4 DEFAULT_CONNECT_TIMEOUT_MS = 10000;

std::mutex &WalletEnvLock() {
	static std::mutex lock;
	return lock;
}

struct ScopedTnsAdmin {
	explicit ScopedTnsAdmin(const std::string &wallet_path) : lock(WalletEnvLock(), std::defer_lock) {
		if (wallet_path.empty()) {
			return;
		}
		lock.lock();
		const auto *current = std::getenv("TNS_ADMIN");
		if (current) {
			had_previous = true;
			previous_value = current;
			if (wallet_path == current) {
				return;
			}
		}
		mutated = true;
		SetOracleEnvVar("TNS_ADMIN", wallet_path.c_str());
	}

	void Release() {
		if (mutated) {
			if (had_previous) {
				SetOracleEnvVar("TNS_ADMIN", previous_value.c_str());
			} else {
				UnsetOracleEnvVar("TNS_ADMIN");
			}
			mutated = false;
		}
		if (lock.owns_lock()) {
			lock.unlock();
		}
	}

	~ScopedTnsAdmin() {
		Release();
	}

	std::unique_lock<std::mutex> lock;
	std::string previous_value;
	bool had_previous = false;
	bool mutated = false;
};

ub4 ToOciUb4(idx_t value) {
	return static_cast<ub4>(MinValue<idx_t>(value, NumericLimits<ub4>::Maximum()));
}

void ApplyCallTimeout(OracleContext &ctx, ub4 timeout_ms) {
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(ctx.srvhp, OCI_HTYPE_SERVER, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx.errhp), ctx.errhp,
	    "Failed to set OCI call timeout on server handle");
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(ctx.svchp, OCI_HTYPE_SVCCTX, &timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx.errhp), ctx.errhp,
	    "Failed to set OCI call timeout on service context");
	ctx.applied_call_timeout_ms = timeout_ms;
}

void ApplyStmtCacheSize(OracleContext &ctx, ub4 stmt_cache_size) {
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(ctx.svchp, OCI_HTYPE_SVCCTX, &stmt_cache_size, 0, OCI_ATTR_STMTCACHESIZE, ctx.errhp), ctx.errhp,
	    "Failed to set OCI statement cache size");
	ctx.applied_stmt_cache_size = stmt_cache_size;
}

bool IsOracleContextHealthy(OracleContext &ctx, bool ping_server) {
	if (!ctx.srvhp || !ctx.svchp || !ctx.errhp) {
		return false;
	}
	ub4 server_status = OCI_SERVER_NOT_CONNECTED;
	if (OCIAttrGet(ctx.srvhp, OCI_HTYPE_SERVER, &server_status, nullptr, OCI_ATTR_SERVER_STATUS, ctx.errhp) !=
	        OCI_SUCCESS ||
	    server_status != OCI_SERVER_NORMAL) {
		return false;
	}
	if (ping_server) {
		if (OCIPing(ctx.svchp, ctx.errhp, OCI_DEFAULT) != OCI_SUCCESS) {
			return false;
		}
	}
	return true;
}

bool HasSessionTransactionInProgress(OracleContext &ctx) noexcept {
	if (!ctx.authp || !ctx.errhp) {
		return true;
	}
	ub4 tx_in_progress = 1;
	ub4 val_len = sizeof(tx_in_progress);
	auto status = OCIAttrGet(ctx.authp, OCI_HTYPE_SESSION, &tx_in_progress, &val_len, OCI_ATTR_TRANSACTION_IN_PROGRESS,
	                         ctx.errhp);
	return status != OCI_SUCCESS || tx_in_progress != 0;
}

void ParseOracleConnectionString(const std::string &connection_string, std::string &user, std::string &password,
                                 std::string &db) {
	auto slash_pos = connection_string.find('/');
	auto at_pos = connection_string.rfind('@');
	if (slash_pos == std::string::npos || at_pos == std::string::npos || slash_pos >= at_pos ||
	    at_pos + 1 >= connection_string.size()) {
		throw IOException(
		    "Invalid Oracle connection string. Expected user/password@connect_identifier or /@connect_identifier");
	}
	if (slash_pos == 0) {
		if (at_pos != 1) {
			throw IOException(
			    "Invalid Oracle connection string. Expected user/password@connect_identifier or /@connect_identifier");
		}
		user.clear();
		password.clear();
		db = connection_string.substr(2);
		return;
	}
	if (at_pos <= slash_pos + 1) {
		throw IOException(
		    "Invalid Oracle connection string. Expected user/password@connect_identifier or /@connect_identifier");
	}
	user = connection_string.substr(0, slash_pos);
	password = connection_string.substr(slash_pos + 1, at_pos - slash_pos - 1);
	db = connection_string.substr(at_pos + 1);
}

} // namespace

OracleContext::~OracleContext() {
	if (svchp && authp && errhp) {
		OCISessionEnd(svchp, errhp, authp, OCI_DEFAULT);
	}
	if (authp) {
		OCIHandleFree(authp, OCI_HTYPE_SESSION);
		authp = nullptr;
	}
	if (svchp) {
		OCIHandleFree(svchp, OCI_HTYPE_SVCCTX);
		svchp = nullptr;
	}
	if (srvhp) {
		if (errhp) {
			OCIServerDetach(srvhp, errhp, OCI_DEFAULT);
		}
		OCIHandleFree(srvhp, OCI_HTYPE_SERVER);
		srvhp = nullptr;
	}
	if (errhp) {
		OCIHandleFree(errhp, OCI_HTYPE_ERROR);
		errhp = nullptr;
	}
	envhp = nullptr;
	env_owner.reset();
}

OracleConnectionHandle::OracleConnectionHandle(std::shared_ptr<OracleConnectionPool> pool_p,
                                               std::shared_ptr<OracleContext> ctx_p, idx_t pool_generation_p)
    : pool(std::move(pool_p)), ctx(std::move(ctx_p)), pool_generation(pool_generation_p) {
}

OracleConnectionHandle::~OracleConnectionHandle() {
	if (pool && ctx) {
		if (!unusable && !pool->stale.load(std::memory_order_acquire) && ctx->svchp && ctx->errhp) {
			if (transaction_dirty || HasSessionTransactionInProgress(*ctx)) {
				const sword rb_status = OCITransRollback(ctx->svchp, ctx->errhp, OCI_DEFAULT);
				if (rb_status != OCI_SUCCESS && rb_status != OCI_SUCCESS_WITH_INFO) {
					unusable = true;
				}
			}
			transaction_dirty = false;
			if (!unusable && !IsOracleContextHealthy(*ctx, false)) {
				unusable = true;
			}
		}
		std::shared_ptr<OracleContext> ctx_to_close;
		std::unique_lock<std::mutex> guard(pool->lock);
		if (unusable || pool->stale.load(std::memory_order_acquire) || pool_generation != pool->generation ||
		    pool->total > pool->limit) {
			if (pool->total > 0) {
				pool->total--;
			}
			ctx_to_close = std::move(ctx);
		} else {
			ctx->last_used = std::chrono::steady_clock::now();
			pool->idle.push_back(std::move(ctx));
		}
		guard.unlock();
		pool->cv.notify_one();
	}
}

OracleConnectionManager &OracleConnectionManager::Instance() {
	static OracleConnectionManager instance;
	return instance;
}

OracleConnectionManager::OracleConnectionManager() {
	(void)OracleDebugEnabled();
}

OracleConnectionManager::~OracleConnectionManager() {
	Clear();
	env.reset();
}

std::shared_ptr<OCIEnv> OracleConnectionManager::GetOrCreateEnv() {
	std::lock_guard<std::mutex> lock(manager_mutex);
	if (!env) {
		EnsureOCILoaded();
		OCIEnv *raw_env = nullptr;
		CheckOCIError(OCIEnvNlsCreate(&raw_env, OCI_THREADED | OCI_OBJECT, nullptr, nullptr, nullptr, nullptr, 0,
		                              nullptr, OCI_CHARSET_AL32UTF8, OCI_CHARSET_AL32UTF8),
		              nullptr, "Failed to create OCI environment");
		env = std::shared_ptr<OCIEnv>(raw_env, [](OCIEnv *p) {
			if (p) {
				OCIHandleFree(p, OCI_HTYPE_ENV);
			}
		});
	}
	return env;
}

void OracleConnectionManager::Clear() {
	std::vector<std::shared_ptr<OracleConnectionPool>> old_pools;
	{
		std::lock_guard<std::mutex> lock(manager_mutex);
		generation++;
		old_pools.reserve(pools.size());
		for (auto &entry : pools) {
			old_pools.push_back(entry.second);
		}
		pools.clear();
	}

	for (auto &pool : old_pools) {
		std::vector<std::shared_ptr<OracleContext>> idle_to_close;
		{
			std::lock_guard<std::mutex> lock(pool->lock);
			pool->stale.store(true, std::memory_order_release);
			pool->generation++;
			idle_to_close.swap(pool->idle);
			if (pool->total >= idle_to_close.size()) {
				pool->total -= idle_to_close.size();
			} else {
				pool->total = 0;
			}
			pool->cv.notify_all();
		}
	}
}

std::shared_ptr<OracleConnectionHandle> OracleConnectionManager::Acquire(const std::string &connection_string,
                                                                         const std::string &wallet_path,
                                                                         const OracleSettings &settings,
                                                                         idx_t wait_timeout_ms) {
	// If caching disabled, create a standalone connection
	if (!settings.connection_cache) {
		auto ctx = CreateConnection(connection_string, wallet_path, settings);
		return std::make_shared<OracleConnectionHandle>(nullptr, std::move(ctx));
	}

	auto target_call_timeout_ms = ToOciUb4(OracleEffectiveCallTimeoutMs(settings));
	auto target_stmt_cache_size = ToOciUb4(OracleEffectiveStmtCacheSize(settings));
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_timeout_ms);

	while (true) {
		std::vector<std::shared_ptr<OracleContext>> idle_to_close;
		std::shared_ptr<OracleConnectionPool> pool;

		{
			std::unique_lock<std::mutex> lock(manager_mutex);
			OraclePoolKey key {connection_string, wallet_path};
			auto &p = pools[key];
			if (!p) {
				p = std::make_shared<OracleConnectionPool>();
				p->generation = generation;
			}
			pool = p;
		}

		// Lock the specific pool
		std::unique_lock<std::mutex> lock(pool->lock);
		if (pool->stale.load(std::memory_order_acquire)) {
			lock.unlock();
			if (std::chrono::steady_clock::now() >= deadline) {
				throw IOException("Oracle connection pool timeout waiting for available session");
			}
			continue;
		}

		// Update pool limit from the latest settings and close excess idle contexts.
		auto requested_limit = OracleEffectiveConnectionLimit(settings);
		pool->limit = requested_limit;
		while (!pool->idle.empty() && pool->total > pool->limit) {
			idle_to_close.push_back(std::move(pool->idle.back()));
			pool->idle.pop_back();
			pool->total--;
		}
		if (!idle_to_close.empty()) {
			pool->cv.notify_all();
			lock.unlock();
			idle_to_close.clear();
			lock.lock();
			if (pool->stale.load(std::memory_order_acquire)) {
				lock.unlock();
				if (std::chrono::steady_clock::now() >= deadline) {
					throw IOException("Oracle connection pool timeout waiting for available session");
				}
				continue;
			}
		}

		while (true) {
			if (pool->stale.load(std::memory_order_acquire)) {
				if (std::chrono::steady_clock::now() >= deadline) {
					throw IOException("Oracle connection pool timeout waiting for available session");
				}
				break;
			}

			while (!pool->idle.empty()) {
				auto ctx = std::move(pool->idle.back());
				pool->idle.pop_back();
				auto handle_generation = pool->generation;
				lock.unlock();
				bool healthy = ctx && IsOracleContextHealthy(*ctx, false);
				if (healthy) {
					bool should_ping = (std::chrono::steady_clock::now() - ctx->last_used) >= IDLE_PING_THRESHOLD;
					try {
						if (ctx->applied_call_timeout_ms != target_call_timeout_ms) {
							ApplyCallTimeout(*ctx, target_call_timeout_ms);
						}
						if (ctx->applied_stmt_cache_size != target_stmt_cache_size) {
							ApplyStmtCacheSize(*ctx, target_stmt_cache_size);
						}
						if (should_ping) {
							healthy = IsOracleContextHealthy(*ctx, true);
						}
					} catch (const IOException &) {
						healthy = false;
					}
				}
				if (healthy) {
					return std::make_shared<OracleConnectionHandle>(pool, std::move(ctx), handle_generation);
				}
				ctx.reset();
				lock.lock();
				if (pool->total > 0) {
					pool->total--;
				}
				pool->cv.notify_one();
				if (pool->stale.load(std::memory_order_acquire)) {
					break;
				}
			}
			if (pool->stale.load(std::memory_order_acquire)) {
				if (std::chrono::steady_clock::now() >= deadline) {
					throw IOException("Oracle connection pool timeout waiting for available session");
				}
				break;
			}

			if (pool->total < pool->limit) {
				// Reserve a slot
				pool->total++;
				lock.unlock(); // Unlock pool to create connection
				std::shared_ptr<OracleContext> ctx;
				try {
					ctx = CreateConnection(connection_string, wallet_path, settings);
				} catch (...) {
					// Rollback reservation
					lock.lock();
					pool->total--;
					lock.unlock();
					pool->cv.notify_one();
					throw;
				}

				lock.lock();
				if (pool->stale.load(std::memory_order_acquire)) {
					if (pool->total > 0) {
						pool->total--;
					}
					pool->cv.notify_all();
					lock.unlock();
					ctx.reset();
					if (std::chrono::steady_clock::now() >= deadline) {
						throw IOException("Oracle connection pool timeout waiting for available session");
					}
					break;
				}
				auto handle_generation = pool->generation;
				lock.unlock();
				return std::make_shared<OracleConnectionHandle>(pool, std::move(ctx), handle_generation);
			}

			if (pool->cv.wait_until(lock, deadline) == std::cv_status::timeout) {
				throw IOException("Oracle connection pool timeout waiting for available session");
			}
		}
	}
}

std::shared_ptr<OracleContext> OracleConnectionManager::CreateConnection(const std::string &connection_string,
                                                                         const std::string &wallet_path,
                                                                         const OracleSettings &settings) {
	std::string user, password, db;
	ParseOracleConnectionString(connection_string, user, password, db);

	auto env_ptr = GetOrCreateEnv();
	auto ctx = std::make_shared<OracleContext>();
	ctx->env_owner = env_ptr;
	ctx->envhp = env_ptr.get();

	CheckOCIError(OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&ctx->errhp), OCI_HTYPE_ERROR, 0, nullptr),
	              nullptr, "Failed to allocate OCI error handle");
	CheckOCIError(OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&ctx->srvhp), OCI_HTYPE_SERVER, 0, nullptr),
	              ctx->errhp, "Failed to allocate OCI server handle");
	CheckOCIError(OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&ctx->svchp), OCI_HTYPE_SVCCTX, 0, nullptr),
	              ctx->errhp, "Failed to allocate OCI service context handle");

	ub4 target_call_timeout_ms = ToOciUb4(OracleEffectiveCallTimeoutMs(settings));
	ub4 target_stmt_cache_size = ToOciUb4(OracleEffectiveStmtCacheSize(settings));
	ub4 pre_attach_timeout_ms = target_call_timeout_ms > 0 ? target_call_timeout_ms : DEFAULT_CONNECT_TIMEOUT_MS;
	CheckOCIOptionalAttributeORA24315(
	    OCIAttrSet(ctx->srvhp, OCI_HTYPE_SERVER, &pre_attach_timeout_ms, 0, OCI_ATTR_CALL_TIMEOUT, ctx->errhp),
	    ctx->errhp, "Failed to set pre-attach OCI server call timeout");

	ScopedTnsAdmin tns_guard(wallet_path);

	CheckOCIError(OCIServerAttach(ctx->srvhp, ctx->errhp, reinterpret_cast<const OraText *>(db.c_str()),
	                              static_cast<sb4>(db.size()), OCI_DEFAULT),
	              ctx->errhp, "Failed to attach to Oracle server");

	CheckOCIError(OCIAttrSet(ctx->svchp, OCI_HTYPE_SVCCTX, ctx->srvhp, 0, OCI_ATTR_SERVER, ctx->errhp), ctx->errhp,
	              "Failed to set OCI server on service context");

	CheckOCIError(OCIHandleAlloc(ctx->envhp, reinterpret_cast<dvoid **>(&ctx->authp), OCI_HTYPE_SESSION, 0, nullptr),
	              ctx->errhp, "Failed to allocate OCI session handle");

	ub4 cred_type = OCI_CRED_RDBMS;
	if (user.empty() && password.empty()) {
		cred_type = OCI_CRED_EXT;
	} else {
		CheckOCIError(OCIAttrSet(ctx->authp, OCI_HTYPE_SESSION, user.empty() ? nullptr : &user[0],
		                         static_cast<ub4>(user.size()), OCI_ATTR_USERNAME, ctx->errhp),
		              ctx->errhp, "Failed to set OCI username");
		CheckOCIError(OCIAttrSet(ctx->authp, OCI_HTYPE_SESSION, password.empty() ? nullptr : &password[0],
		                         static_cast<ub4>(password.size()), OCI_ATTR_PASSWORD, ctx->errhp),
		              ctx->errhp, "Failed to set OCI password");
	}

	sword begin_rc = OCISessionBegin(ctx->svchp, ctx->errhp, ctx->authp, cred_type, OCI_STMT_CACHE);
	std::fill(password.begin(), password.end(), '\0');
	password.clear();
	tns_guard.Release();
	CheckOCIError(begin_rc, ctx->errhp, "Failed to begin OCI session");

	CheckOCIError(OCIAttrSet(ctx->svchp, OCI_HTYPE_SVCCTX, ctx->authp, 0, OCI_ATTR_SESSION, ctx->errhp), ctx->errhp,
	              "Failed to set OCI session on service context");

	ApplyStmtCacheSize(*ctx, target_stmt_cache_size);
	ApplyCallTimeout(*ctx, target_call_timeout_ms);

	{
		const std::string sql = "ALTER SESSION SET TIME_ZONE = '+00:00' "
		                        "NLS_DATE_FORMAT = 'YYYY-MM-DD HH24:MI:SS' "
		                        "NLS_TIMESTAMP_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FF' "
		                        "NLS_TIMESTAMP_TZ_FORMAT = 'YYYY-MM-DD HH24:MI:SS.FFTZH:TZM' "
		                        "NLS_NUMERIC_CHARACTERS = '.,' "
		                        "NLS_SORT = 'BINARY' "
		                        "NLS_COMP = 'BINARY'";
		auto stmt = PrepareOCIStatement(ctx->svchp, ctx->errhp, sql, "Failed to prepare NLS setup statement",
		                                OCI_STRLS_CACHE_DELETE);
		CheckOCIError(OCIStmtExecute(ctx->svchp, stmt.get(), ctx->errhp, 1, 0, nullptr, nullptr, OCI_DEFAULT),
		              ctx->errhp, "Failed to execute NLS setup statement");
	}

	ctx->last_used = std::chrono::steady_clock::now();
	return ctx;
}

} // namespace duckdb
