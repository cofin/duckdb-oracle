#pragma once

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/unordered_set.hpp"
#include "oracle_oci_api.hpp"
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace duckdb {

inline int SetOracleEnvVar(const char *name, const char *value) {
#ifdef _WIN32
	std::string entry = std::string(name ? name : "") + "=" + std::string(value ? value : "");
	return _putenv(entry.c_str());
#else
	return setenv(name, value ? value : "", 1);
#endif
}

inline int UnsetOracleEnvVar(const char *name) {
#ifdef _WIN32
	return _putenv_s(name, "");
#else
	return unsetenv(name);
#endif
}

inline bool OracleDebugEnabled() noexcept {
	static const bool enabled = []() noexcept {
		const char *val = std::getenv("ORACLE_DEBUG");
		return val != nullptr && val[0] != '\0';
	}();
	return enabled;
}

inline std::string RedactOracleConnectionString(const std::string &conn_str) {
	auto slash_pos = conn_str.find('/');
	auto at_pos = conn_str.rfind('@');
	if (slash_pos == std::string::npos || at_pos == std::string::npos || slash_pos >= at_pos) {
		return conn_str;
	}
	if (slash_pos == 0 && at_pos == 1) {
		return conn_str;
	}
	return conn_str.substr(0, slash_pos + 1) + "***" + conn_str.substr(at_pos);
}

struct OCIHandleFreeDeleter {
	OCIHandleFreeDeleter() : handle_type(0) {
	}

	explicit OCIHandleFreeDeleter(ub4 handle_type) : handle_type(handle_type) {
	}

	ub4 handle_type;

	void operator()(void *handle) const {
		if (handle) {
			OCIHandleFree(handle, handle_type);
		}
	}
};

template <class T>
using OCIHandlePtr = std::unique_ptr<T, OCIHandleFreeDeleter>;

struct OCIDescriptorFreeDeleter {
	OCIDescriptorFreeDeleter() : descriptor_type(0) {
	}

	explicit OCIDescriptorFreeDeleter(ub4 descriptor_type) : descriptor_type(descriptor_type) {
	}

	ub4 descriptor_type;

	void operator()(void *descriptor) const {
		if (descriptor) {
			OCIDescriptorFree(descriptor, descriptor_type);
		}
	}
};

template <class T>
using OCIDescriptorPtr = std::unique_ptr<T, OCIDescriptorFreeDeleter>;

struct OCIStmtReleaseDeleter {
	OCIError *errhp = nullptr;
	ub4 release_mode = OCI_DEFAULT;

	void operator()(OCIStmt *stmt) const noexcept {
		if (stmt && errhp) {
			(void)OCIStmtRelease(stmt, errhp, nullptr, 0, release_mode);
		}
	}
};

using OCIStmtPtr = std::unique_ptr<OCIStmt, OCIStmtReleaseDeleter>;

inline bool OCIErrorCodeMatches(OCIError *errhp, sb4 expected_errcode) {
	if (!errhp) {
		return false;
	}
	text errbuf[512] = {0};
	sb4 errcode = 0;
	sword rc = OCIErrorGet(reinterpret_cast<dvoid *>(errhp), (ub4)1, nullptr, &errcode, errbuf, (ub4)sizeof(errbuf),
	                       OCI_HTYPE_ERROR);
	return rc == OCI_SUCCESS && errcode == expected_errcode;
}

inline std::string FormatOCIErrorMessage(sword status, OCIError *errhp, const std::string &msg) {
	if (status == OCI_INVALID_HANDLE || !errhp) {
		return StringUtil::Format("%s: Invalid OCI handle (status=%d)", msg, static_cast<int>(status));
	}
	text errbuf[512] = {0};
	sb4 errcode = 0;
	const sword get_rc = OCIErrorGet(reinterpret_cast<dvoid *>(errhp), static_cast<ub4>(1), nullptr, &errcode, errbuf,
	                                 static_cast<ub4>(sizeof(errbuf)), OCI_HTYPE_ERROR);
	if (get_rc != OCI_SUCCESS) {
		return StringUtil::Format("%s: OCI call failed with status %d (OCIErrorGet returned %d)", msg,
		                          static_cast<int>(status), static_cast<int>(get_rc));
	}
	return StringUtil::Format("%s: %s (Error code: %d)", msg, std::string(reinterpret_cast<char *>(errbuf)), errcode);
}

inline void CheckOCIError(sword status, OCIError *errhp, const std::string &msg) {
	if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO) {
		throw IOException("%s", FormatOCIErrorMessage(status, errhp, msg));
	}
}

inline void CheckOCIAllocStatus(sword status, const std::string &msg) {
	if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO) {
		throw IOException("%s (OCI status=%d)", msg, static_cast<int>(status));
	}
}

inline void CheckOCIOptionalAttributeORA24315(sword status, OCIError *errhp, const std::string &msg) {
	if (status == OCI_SUCCESS || status == OCI_SUCCESS_WITH_INFO) {
		return;
	}
	// OCI 23.x Instant Client can reject timeout attrs on server pre-attach and statement handles with ORA-24315.
	// Keep only that compatibility case optional; every other failure remains fatal.
	if (OCIErrorCodeMatches(errhp, 24315)) {
		return;
	}
	CheckOCIError(status, errhp, msg);
}

inline OCIStmtPtr PrepareOCIStatement(OCISvcCtx *svchp, OCIError *errhp, const std::string &sql, const std::string &msg,
                                      ub4 release_mode = OCI_DEFAULT) {
	if (sql.size() > static_cast<size_t>(std::numeric_limits<ub4>::max())) {
		throw IOException("%s: SQL statement exceeds maximum OCI length", msg);
	}
	OCIStmt *stmt = nullptr;
	CheckOCIError(OCIStmtPrepare2(svchp, &stmt, errhp, reinterpret_cast<const OraText *>(sql.c_str()),
	                              static_cast<ub4>(sql.size()), nullptr, 0, OCI_NTV_SYNTAX, OCI_DEFAULT),
	              errhp, msg);
	return OCIStmtPtr(stmt, OCIStmtReleaseDeleter {errhp, release_mode});
}

class OCIDateTimeArray {
public:
	OCIDateTimeArray() = default;
	OCIDateTimeArray(OCIEnv *envhp, ub4 descriptor_type, idx_t count) {
		Allocate(envhp, descriptor_type, count);
	}
	OCIDateTimeArray(const OCIDateTimeArray &) = delete;
	OCIDateTimeArray &operator=(const OCIDateTimeArray &) = delete;
	OCIDateTimeArray(OCIDateTimeArray &&other) noexcept
	    : descriptors(std::move(other.descriptors)), dtype(other.dtype) {
		other.descriptors.clear();
		other.dtype = 0;
	}
	OCIDateTimeArray &operator=(OCIDateTimeArray &&other) noexcept {
		if (this != &other) {
			Reset();
			descriptors = std::move(other.descriptors);
			dtype = other.dtype;
			other.descriptors.clear();
			other.dtype = 0;
		}
		return *this;
	}
	~OCIDateTimeArray() noexcept {
		Reset();
	}

	void Allocate(OCIEnv *envhp, ub4 descriptor_type, idx_t count) {
		Reset();
		if (count == 0) {
			return;
		}
		if (count > static_cast<idx_t>(std::numeric_limits<ub4>::max())) {
			throw IOException("OCI datetime descriptor array count exceeds maximum OCI array size");
		}
		dtype = descriptor_type;
		descriptors.assign(count, nullptr);
		auto status = OCIArrayDescriptorAlloc(envhp, reinterpret_cast<dvoid **>(descriptors.data()), dtype,
		                                      static_cast<ub4>(count), 0, nullptr);
		if (status != OCI_SUCCESS && status != OCI_SUCCESS_WITH_INFO) {
			descriptors.clear();
			dtype = 0;
			CheckOCIAllocStatus(status, "Failed to allocate OCI datetime descriptor array");
		}
	}
	void Reset() noexcept {
		if (!descriptors.empty() && descriptors[0] != nullptr) {
			(void)OCIArrayDescriptorFree(reinterpret_cast<dvoid **>(descriptors.data()), dtype);
		}
		descriptors.clear();
		dtype = 0;
	}
	OCIDateTime **Data() noexcept {
		return descriptors.data();
	}
	const OCIDateTime *const *Data() const noexcept {
		return descriptors.data();
	}
	OCIDateTime *operator[](idx_t index) const noexcept {
		return descriptors[index];
	}
	idx_t Size() const noexcept {
		return descriptors.size();
	}
	bool Empty() const noexcept {
		return descriptors.empty();
	}

private:
	std::vector<OCIDateTime *> descriptors;
	ub4 dtype = 0;
};

inline bool OracleYearToDuckDBYear(int32_t oracle_year, int32_t &duck_year) noexcept {
	if (oracle_year == 0 || oracle_year < -4712 || oracle_year > 9999) {
		return false;
	}
	duck_year = oracle_year < 0 ? (oracle_year + 1) : oracle_year;
	return true;
}

inline bool DuckDBYearToOracleYear(int32_t duck_year, sb2 &oracle_year) noexcept {
	const int64_t mapped = duck_year <= 0 ? (static_cast<int64_t>(duck_year) - 1) : static_cast<int64_t>(duck_year);
	if (mapped < -4712 || mapped > 9999 || mapped == 0) {
		return false;
	}
	oracle_year = static_cast<sb2>(mapped);
	return true;
}

inline bool IsUppercaseOracleIdentifier(const string &ident) {
	return !ident.empty() && StringUtil::Upper(ident) == ident;
}

inline string BuildOracleIdentifierPredicate(const string &column, const string &value, bool is_upper,
                                             vector<string> &bind_values) {
	if (is_upper) {
		bind_values.push_back(value);
		return column + " = :" + std::to_string(bind_values.size());
	}
	bind_values.push_back(value);
	auto p1 = std::to_string(bind_values.size());
	bind_values.push_back(value);
	auto p2 = std::to_string(bind_values.size());
	return "(" + column + " = :" + p1 + " OR " + column + " = UPPER(:" + p2 + "))";
}

inline bool HasDuplicateColumnNames(const vector<string> &names) {
	if (names.size() < 2) {
		return false;
	}
	unordered_set<string> seen;
	seen.reserve(names.size());
	for (const auto &name : names) {
		if (!seen.insert(name).second) {
			return true;
		}
	}
	return false;
}

} // namespace duckdb
