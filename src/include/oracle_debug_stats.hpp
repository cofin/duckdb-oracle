#pragma once

#include "duckdb.hpp"

namespace duckdb {

struct OracleSettings;

void OracleDebugResetStats();
void OracleDebugRecordFetch(idx_t rows);
void OracleDebugRecordScanBufferBytes(idx_t bytes);
void OracleDebugRecordWriteExecute(idx_t rows);
void OracleDebugRecordWriteBufferBytes(idx_t bytes);
void OracleDebugRecordQuery(const string &query);
void OracleDebugRecordSettings(const OracleSettings &settings);
idx_t OracleDebugGetCounter(const string &name);
string OracleDebugGetLastQuery();

} // namespace duckdb
