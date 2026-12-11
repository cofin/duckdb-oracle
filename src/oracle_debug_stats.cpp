#include "oracle_debug_stats.hpp"
#include "oracle_settings.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include <atomic>
#include <mutex>

namespace duckdb {
namespace {

struct OracleDebugStatsSnapshot {
	std::atomic<idx_t> fetch_calls {0};
	std::atomic<idx_t> max_rows_per_fetch {0};
	std::atomic<idx_t> scan_buffer_bytes {0};
	std::atomic<idx_t> write_execute_calls {0};
	std::atomic<idx_t> max_write_iters {0};
	std::atomic<idx_t> write_buffer_bytes {0};
	std::atomic<idx_t> effective_array_size {0};
	std::atomic<idx_t> effective_prefetch_rows {0};
	std::atomic<idx_t> effective_prefetch_memory {0};
	std::atomic<idx_t> effective_connection_limit {0};
	std::atomic<idx_t> effective_metadata_result_limit {0};
	string last_query;
};

std::mutex &QueryLock() {
	static std::mutex lock;
	return lock;
}

OracleDebugStatsSnapshot &MutableStats() {
	static OracleDebugStatsSnapshot stats;
	return stats;
}

void UpdateAtomicMax(std::atomic<idx_t> &target, idx_t value) noexcept {
	idx_t current = target.load(std::memory_order_relaxed);
	while (value > current &&
	       !target.compare_exchange_weak(current, value, std::memory_order_relaxed, std::memory_order_relaxed)) {
	}
}

} // namespace

void OracleDebugResetStats() {
	auto &stats = MutableStats();
	stats.fetch_calls.store(0, std::memory_order_relaxed);
	stats.max_rows_per_fetch.store(0, std::memory_order_relaxed);
	stats.scan_buffer_bytes.store(0, std::memory_order_relaxed);
	stats.write_execute_calls.store(0, std::memory_order_relaxed);
	stats.max_write_iters.store(0, std::memory_order_relaxed);
	stats.write_buffer_bytes.store(0, std::memory_order_relaxed);
	stats.effective_array_size.store(0, std::memory_order_relaxed);
	stats.effective_prefetch_rows.store(0, std::memory_order_relaxed);
	stats.effective_prefetch_memory.store(0, std::memory_order_relaxed);
	stats.effective_connection_limit.store(0, std::memory_order_relaxed);
	stats.effective_metadata_result_limit.store(0, std::memory_order_relaxed);
	lock_guard<std::mutex> guard(QueryLock());
	stats.last_query.clear();
}

void OracleDebugRecordFetch(idx_t rows) {
	auto &stats = MutableStats();
	stats.fetch_calls.fetch_add(1, std::memory_order_relaxed);
	UpdateAtomicMax(stats.max_rows_per_fetch, rows);
}

void OracleDebugRecordScanBufferBytes(idx_t bytes) {
	UpdateAtomicMax(MutableStats().scan_buffer_bytes, bytes);
}

void OracleDebugRecordWriteExecute(idx_t rows) {
	auto &stats = MutableStats();
	stats.write_execute_calls.fetch_add(1, std::memory_order_relaxed);
	UpdateAtomicMax(stats.max_write_iters, rows);
}

void OracleDebugRecordWriteBufferBytes(idx_t bytes) {
	UpdateAtomicMax(MutableStats().write_buffer_bytes, bytes);
}

void OracleDebugRecordQuery(const string &query) {
	lock_guard<std::mutex> guard(QueryLock());
	MutableStats().last_query = query;
}

void OracleDebugRecordSettings(const OracleSettings &settings) {
	auto &stats = MutableStats();
	stats.effective_array_size.store(OracleEffectiveArraySize(settings), std::memory_order_relaxed);
	stats.effective_prefetch_rows.store(OracleEffectivePrefetchRows(settings), std::memory_order_relaxed);
	stats.effective_prefetch_memory.store(OracleEffectivePrefetchMemory(settings), std::memory_order_relaxed);
	stats.effective_connection_limit.store(OracleEffectiveConnectionLimit(settings), std::memory_order_relaxed);
	stats.effective_metadata_result_limit.store(OracleEffectiveMetadataResultLimit(settings),
	                                            std::memory_order_relaxed);
}

idx_t OracleDebugGetCounter(const string &name) {
	auto key = StringUtil::Lower(name);
	const auto &stats = MutableStats();
	if (key == "fetch_calls") {
		return stats.fetch_calls.load(std::memory_order_relaxed);
	}
	if (key == "max_rows_per_fetch") {
		return stats.max_rows_per_fetch.load(std::memory_order_relaxed);
	}
	if (key == "scan_buffer_bytes") {
		return stats.scan_buffer_bytes.load(std::memory_order_relaxed);
	}
	if (key == "write_execute_calls") {
		return stats.write_execute_calls.load(std::memory_order_relaxed);
	}
	if (key == "max_write_iters") {
		return stats.max_write_iters.load(std::memory_order_relaxed);
	}
	if (key == "write_buffer_bytes") {
		return stats.write_buffer_bytes.load(std::memory_order_relaxed);
	}
	if (key == "effective_array_size") {
		return stats.effective_array_size.load(std::memory_order_relaxed);
	}
	if (key == "effective_prefetch_rows") {
		return stats.effective_prefetch_rows.load(std::memory_order_relaxed);
	}
	if (key == "effective_prefetch_memory") {
		return stats.effective_prefetch_memory.load(std::memory_order_relaxed);
	}
	if (key == "effective_connection_limit") {
		return stats.effective_connection_limit.load(std::memory_order_relaxed);
	}
	if (key == "effective_metadata_result_limit") {
		return stats.effective_metadata_result_limit.load(std::memory_order_relaxed);
	}
	throw InvalidInputException("Unknown Oracle debug counter \"%s\"", name.c_str());
}

string OracleDebugGetLastQuery() {
	lock_guard<std::mutex> guard(QueryLock());
	return MutableStats().last_query;
}

} // namespace duckdb
