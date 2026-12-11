#!/bin/bash
#
# Copyright 2026 DuckDB-Oracle Extension Authors
#
# Reproducible 6-workload benchmark runner for duckdb-oracle.
# Follows Google Shell Style Guide.
#
# Usage:
#   ./scripts/benchmark_oracle.sh [options]
#
# Options:
#   --conn <conn_str>          External Oracle connection string
#   --parallel-conn <conn_str> Oracle connection string for parallel scans
#   --duckdb-bin <path>        Path to DuckDB CLI binary (default: ./build/release/duckdb)
#   --iterations <N>           Timed iterations per workload (default: 5)
#   --warmup <N>               Warmup iterations per workload (default: 1)
#   --rows <N>                 Rows for bench_bulk and bench_part (default: 100000)
#   --write-rows <N>           Rows per batched INSERT iteration (default: 20000)
#   --json-out <path>          Write structured JSON metrics (zero credentials)
#   --compare <baseline.json>  Compare against prior --json-out metrics
#   --keep-container           Keep disposable Oracle container running on exit
#   --help, -h                 Show usage information
#
# Environment Variables:
#   ORACLE_IMAGE               Oracle container image (default: gvenzl/oracle-free:23-slim)
#   SKIP_BUILD                 Skip make release build when set to 1

set -euo pipefail

# Constants
readonly SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
readonly SETUP_DIR="${REPO_ROOT}/test/integration_tests/init_sql"
readonly DEFAULT_ORACLE_IMAGE="gvenzl/oracle-free:23-slim"
readonly CONTAINER_NAME="duckdb-oracle-bench-db"
readonly DB_PASSWORD="password"
readonly DB_USER="duckdb_test"
readonly DB_USER_PWD="duckdb_test"
readonly PARALLEL_USER="duckdb_parallel"
readonly PARALLEL_USER_PWD="duckdb_parallel"
readonly PORT_START=11601
readonly PORT_END=11700

# Configurable CLI parameters
ORACLE_CONN=""
PARALLEL_CONN=""
DUCKDB_BIN="./build/release/duckdb"
ITERATIONS=5
WARMUP=1
ROWS=100000
WRITE_ROWS=20000
JSON_OUT=""
COMPARE_JSON=""
KEEP_CONTAINER=0

# Runtime state
RUNTIME=""
DB_PORT=""
INIT_STAGE_DIR=""
STARTED_CONTAINER=0
TABLES_CREATED=0

#######################################
# Print usage information to stdout.
#######################################
usage() {
  cat <<EOF
Usage: $0 [options]

Reproducible 6-workload benchmark runner for duckdb-oracle.
Measures median/p95 latency and throughput across:
  1. warm_point_lookups
  2. bulk_single_stream_scan
  3. parallel_large_table_scan (with parallel_large_table_scan_1t companion)
  4. analytical_pushdown_and_join (with analytical_pushdown_off companion)
  5. batched_insert_write
  6. catalog_attach_and_show_tables

Options:
  --conn <conn_str>          External Oracle connection string (default: start disposable container)
  --parallel-conn <conn_str> Oracle connection string for parallel scans
                             (default: duckdb_parallel in container mode, or --conn in external mode)
  --duckdb-bin <path>        DuckDB CLI binary (default: ./build/release/duckdb)
  --iterations <N>           Timed iterations per workload (default: 5)
  --warmup <N>               Warmup iterations per workload (default: 1)
  --rows <N>                 Rows for bench_bulk and bench_part (default: 100000)
  --write-rows <N>           Rows per batched INSERT iteration (default: 20000)
  --json-out <path>          Write structured JSON metrics (zero credentials)
  --compare <baseline.json>  Compare against prior --json-out file and print Speedup
  --keep-container           Keep disposable Oracle container running after benchmark
  --help, -h                 Show this help message and exit

Environment Variables:
  ORACLE_IMAGE               Oracle container image (default: ${DEFAULT_ORACLE_IMAGE})
  SKIP_BUILD                 Skip make release when binary is missing if set to 1
EOF
}

#######################################
# Print error message to stderr.
# Arguments:
#   Message string
#######################################
err() {
  echo "[$(date +'%Y-%m-%dT%H:%M:%S%z')]: $*" >&2
}

#######################################
# Validate that an integer option meets a minimum value.
# Arguments:
#   Flag name
#   Raw value
#   Minimum allowed integer
#######################################
validate_int() {
  local flag="$1"
  local value="$2"
  local min_val="$3"
  if [[ ! "${value}" =~ ^[0-9]+$ ]] || (( value < min_val )); then
    err "Invalid value for ${flag}: expected integer >= ${min_val}, got '${value}'"
    exit 1
  fi
}

#######################################
# Parse command-line arguments.
# Arguments:
#   CLI arguments
#######################################
parse_args() {
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --conn)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --conn"
          exit 1
        fi
        ORACLE_CONN="$2"
        shift 2
        ;;
      --parallel-conn)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --parallel-conn"
          exit 1
        fi
        PARALLEL_CONN="$2"
        shift 2
        ;;
      --duckdb-bin)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --duckdb-bin"
          exit 1
        fi
        DUCKDB_BIN="$2"
        shift 2
        ;;
      --iterations)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --iterations"
          exit 1
        fi
        validate_int "--iterations" "$2" 1
        ITERATIONS="$2"
        shift 2
        ;;
      --warmup)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --warmup"
          exit 1
        fi
        validate_int "--warmup" "$2" 0
        WARMUP="$2"
        shift 2
        ;;
      --rows)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --rows"
          exit 1
        fi
        validate_int "--rows" "$2" 1
        ROWS="$2"
        shift 2
        ;;
      --write-rows)
        if [[ $# -lt 2 ]]; then
          err "Missing value for --write-rows"
          exit 1
        fi
        validate_int "--write-rows" "$2" 1
        WRITE_ROWS="$2"
        shift 2
        ;;
      --json-out)
        if [[ $# -lt 2 || -z "$2" ]]; then
          err "Missing value for --json-out"
          exit 1
        fi
        JSON_OUT="$2"
        shift 2
        ;;
      --compare)
        if [[ $# -lt 2 || -z "$2" ]]; then
          err "Missing value for --compare"
          exit 1
        fi
        COMPARE_JSON="$2"
        shift 2
        ;;
      --keep-container)
        KEEP_CONTAINER=1
        shift
        ;;
      --help|-h)
        usage
        exit 0
        ;;
      *)
        err "Unknown option: $1"
        echo "Use --help for usage information" >&2
        exit 1
        ;;
    esac
  done
}

#######################################
# Detect container runtime (podman or docker).
#######################################
detect_runtime() {
  if command -v podman >/dev/null 2>&1; then
    RUNTIME="podman"
  elif command -v docker >/dev/null 2>&1; then
    RUNTIME="docker"
  else
    err "Neither podman nor docker found; pass --conn <conn_str> to use an external Oracle database."
    exit 1
  fi
}

#######################################
# Find a free TCP port strictly within the specified range.
# Arguments:
#   Start port
#   End port
# Outputs:
#   Available port number to stdout
#######################################
get_free_port() {
  local start_port="$1"
  local end_port="$2"
  python3 - "${start_port}" "${end_port}" <<'PY'
from __future__ import annotations

import socket
import sys

start_port = int(sys.argv[1])
end_port = int(sys.argv[2])
for port in range(start_port, end_port + 1):
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        if probe.connect_ex(("127.0.0.1", port)) == 0:
            continue
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        try:
            sock.bind(("0.0.0.0", port))
            print(port)
            sys.exit(0)
        except OSError:
            continue
sys.exit(1)
PY
}

#######################################
# Remove any stale benchmark container using the same name.
#######################################
remove_stale_container() {
  if ${RUNTIME} ps -a --format '{{.Names}}' | grep -Fxq "${CONTAINER_NAME}"; then
    echo "Removing stale container '${CONTAINER_NAME}'..."
    ${RUNTIME} stop "${CONTAINER_NAME}" >/dev/null 2>&1 || true
    ${RUNTIME} rm "${CONTAINER_NAME}" >/dev/null 2>&1 || true
  fi
}

#######################################
# Wait for Oracle container initialization logs to report readiness.
# Arguments:
#   Container name
#######################################
wait_for_db() {
  local container="$1"
  echo "Waiting for Oracle Database container to become ready..."

  local retries=200
  local count=0
  set +o pipefail
  while [[ "${count}" -lt "${retries}" ]]; do
    if ${RUNTIME} logs "${container}" 2>&1 | grep -Eq "DATABASE IS READY TO USE!"; then
      echo ""
      echo "Oracle Database signalled ready."
      set -o pipefail
      return 0
    fi

    if [[ -z "$(${RUNTIME} ps -q -f name="${container}")" ]]; then
      echo ""
      err "Container '${container}' stopped unexpectedly during startup."
      set -o pipefail
      return 1
    fi

    sleep 2
    ((++count))
    echo -n "."
  done
  set -o pipefail

  echo ""
  err "Timed out waiting for Oracle container '${container}'."
  return 1
}

#######################################
# Ensure the DuckDB CLI binary exists, building via make release if needed.
#######################################
ensure_duckdb_bin() {
  if [[ -x "${DUCKDB_BIN}" ]]; then
    return 0
  fi

  if [[ "${SKIP_BUILD:-0}" != "1" ]] && [[ "${DUCKDB_BIN}" == "./build/release/duckdb" || "${DUCKDB_BIN}" == "${REPO_ROOT}/build/release/duckdb" ]]; then
    echo "DuckDB CLI binary not found at ${DUCKDB_BIN}; building release target..."
    make -C "${REPO_ROOT}" release
  fi

  if [[ ! -x "${DUCKDB_BIN}" ]]; then
    err "DuckDB CLI binary not found or not executable: ${DUCKDB_BIN}"
    exit 1
  fi
}

#######################################
# Poll Oracle connections until both primary and parallel users accept queries.
#######################################
wait_for_connections() {
  echo "Verifying Oracle database connectivity..."
  BENCH_ORACLE_CONN="${ORACLE_CONN}" \
  BENCH_ORACLE_PARALLEL_CONN="${PARALLEL_CONN}" \
  python3 - "${DUCKDB_BIN}" <<'PY'
from __future__ import annotations

import os
import subprocess
import sys
import time


def sql_quote(value: str) -> str:
    return value.replace("'", "''")


def redact(text: str, targets: list[str]) -> str:
    tokens: list[str] = []
    for raw in targets:
        if not raw:
            continue
        tokens.append(raw)
        tokens.append(sql_quote(raw))
        slash_idx = raw.find("/")
        at_idx = raw.find("@")
        if 0 <= slash_idx < at_idx:
            tokens.append(raw[:at_idx])
            pwd = raw[slash_idx + 1 : at_idx]
            if pwd:
                tokens.append(f"/{pwd}@")
                if len(pwd) >= 6:
                    tokens.append(pwd)
    sanitized = text
    for secret in sorted(set(t for t in tokens if t), key=len, reverse=True):
        sanitized = sanitized.replace(secret, "<REDACTED>")
    return sanitized


def probe(duckdb_bin: str, conn: str) -> tuple[bool, str]:
    sql = f"SELECT 1 FROM oracle_query('{sql_quote(conn)}', 'SELECT 1 FROM DUAL');\n"
    proc = subprocess.run(
        [duckdb_bin, "-batch", "-csv", "-noheader", ":memory:"],
        input=sql,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode == 0 and proc.stdout.strip() == "1":
        return True, ""
    detail = (proc.stderr.strip() or proc.stdout.strip() or f"exit code {proc.returncode}")
    return False, detail


def main() -> None:
    duckdb_bin = sys.argv[1]
    conn = os.environ["BENCH_ORACLE_CONN"]
    parallel_conn = os.environ["BENCH_ORACLE_PARALLEL_CONN"]
    targets = [("primary", conn)]
    if parallel_conn != conn:
        targets.append(("parallel", parallel_conn))
    all_conns = [c for _, c in targets]
    last_error = ""
    deadline = time.monotonic() + 60.0
    while time.monotonic() < deadline:
        all_ok = True
        for label, target in targets:
            ok, detail = probe(duckdb_bin, target)
            if not ok:
                all_ok = False
                last_error = f"{label}: {redact(detail, all_conns)}"
                break
        if all_ok:
            return
        time.sleep(2.0)
    print(f"Error: Oracle connectivity check timed out. Last error: {last_error}", file=sys.stderr)
    sys.exit(1)


main()
PY
}

#######################################
# Drop all benchmark tables via --parallel-conn and --conn.
#######################################
drop_benchmark_tables() {
  if [[ "${TABLES_CREATED}" -ne 1 ]] || [[ ! -x "${DUCKDB_BIN}" ]]; then
    return 0
  fi

  echo "Cleaning up benchmark tables..."
  BENCH_ORACLE_CONN="${ORACLE_CONN}" \
  BENCH_ORACLE_PARALLEL_CONN="${PARALLEL_CONN}" \
  python3 - "${DUCKDB_BIN}" <<'PY' || true
from __future__ import annotations

import os
import subprocess
import sys


def sql_quote(value: str) -> str:
    return value.replace("'", "''")


def run_plsql(duckdb_bin: str, conn: str, block: str) -> None:
    sql = (
        "SET oracle_call_timeout_ms = 0;\n"
        f"SELECT oracle_execute('{sql_quote(conn)}', '{sql_quote(block)}');\n"
    )
    subprocess.run(
        [duckdb_bin, "-batch", "-csv", "-noheader", ":memory:"],
        input=sql,
        capture_output=True,
        text=True,
        check=False,
    )


def main() -> None:
    duckdb_bin = sys.argv[1]
    conn = os.environ.get("BENCH_ORACLE_CONN", "")
    parallel_conn = os.environ.get("BENCH_ORACLE_PARALLEL_CONN", "")

    if parallel_conn:
        drop_part = (
            "BEGIN "
            "  BEGIN EXECUTE IMMEDIATE 'DROP TABLE bench_part PURGE'; "
            "  EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END; "
            "END;"
        )
        run_plsql(duckdb_bin, parallel_conn, drop_part)

    if conn:
        drop_main = (
            "BEGIN "
            "  FOR t IN (SELECT column_value AS name FROM TABLE(SYS.ODCIVARCHAR2LIST('BENCH_BULK', 'BENCH_WRITE'))) LOOP "
            "    BEGIN EXECUTE IMMEDIATE 'DROP TABLE ' || t.name || ' PURGE'; "
            "    EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END; "
            "  END LOOP; "
            "  FOR i IN 1..25 LOOP "
            "    BEGIN EXECUTE IMMEDIATE 'DROP TABLE BENCH_META_' || LPAD(TO_CHAR(i), 2, '0') || ' PURGE'; "
            "    EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END; "
            "  END LOOP; "
            "END;"
        )
        run_plsql(duckdb_bin, conn, drop_main)


main()
PY
}

#######################################
# Cleanup benchmark tables and disposable container on EXIT.
#######################################
cleanup() {
  local exit_code=$?

  drop_benchmark_tables

  if [[ "${STARTED_CONTAINER}" -eq 1 ]]; then
    if [[ "${KEEP_CONTAINER}" -eq 1 ]]; then
      echo ""
      echo "Container cleanup disabled (--keep-container)."
      echo "Container '${CONTAINER_NAME}' is still running on port ${DB_PORT:-unknown}."
      echo "To stop and remove manually:"
      echo "  ${RUNTIME} stop ${CONTAINER_NAME}"
      echo "  ${RUNTIME} rm ${CONTAINER_NAME}"
    else
      echo "Stopping and removing container '${CONTAINER_NAME}'..."
      ${RUNTIME} stop "${CONTAINER_NAME}" >/dev/null 2>&1 || true
      ${RUNTIME} rm "${CONTAINER_NAME}" >/dev/null 2>&1 || true
    fi
  fi

  if [[ -n "${INIT_STAGE_DIR}" && -d "${INIT_STAGE_DIR}" ]]; then
    rm -rf "${INIT_STAGE_DIR}" >/dev/null 2>&1 || true
  fi

  return "${exit_code}"
}

#######################################
# Execute fixture setup and all six timed benchmark workloads.
# Arguments:
#   Execution mode ("container" or "external")
#######################################
run_benchmarks() {
  local mode="$1"
  local git_head="unknown"
  if command -v git >/dev/null 2>&1; then
    git_head=$(git -C "${REPO_ROOT}" rev-parse --short HEAD 2>/dev/null || echo "unknown")
  fi

  BENCH_ORACLE_CONN="${ORACLE_CONN}" \
  BENCH_ORACLE_PARALLEL_CONN="${PARALLEL_CONN}" \
  python3 - \
    --duckdb-bin "${DUCKDB_BIN}" \
    --iterations "${ITERATIONS}" \
    --warmup "${WARMUP}" \
    --rows "${ROWS}" \
    --write-rows "${WRITE_ROWS}" \
    --mode "${mode}" \
    --git-head "${git_head}" \
    --json-out "${JSON_OUT}" \
    --compare "${COMPARE_JSON}" <<'PY'
from __future__ import annotations

import argparse
import datetime
import json
import math
import os
import statistics
import subprocess
import sys
import time
from pathlib import Path


def sql_quote(value: str) -> str:
    return value.replace("'", "''")


def build_redaction_tokens(conn: str, parallel_conn: str) -> list[str]:
    """Collect sensitive strings and credential substrings for output redaction."""
    tokens: list[str] = []
    for raw in (conn, parallel_conn):
        if not raw:
            continue
        tokens.append(raw)
        escaped = sql_quote(raw)
        if escaped != raw:
            tokens.append(escaped)
        slash_idx = raw.find("/")
        at_idx = raw.find("@")
        if 0 <= slash_idx < at_idx:
            user_pass = raw[:at_idx]
            password = raw[slash_idx + 1 : at_idx]
            if user_pass:
                tokens.append(user_pass)
            if password:
                tokens.append(f"/{password}@")
                if len(password) >= 6:
                    tokens.append(password)
    deduped = sorted(set(t for t in tokens if t), key=len, reverse=True)
    return deduped


def redact(text: str, secrets: list[str]) -> str:
    sanitized = text
    for secret in secrets:
        sanitized = sanitized.replace(secret, "<REDACTED>")
    return sanitized


def percentile(values: list[float], pct: float) -> float:
    ordered = sorted(values)
    if len(ordered) == 1:
        return ordered[0]
    pos = (len(ordered) - 1) * (pct / 100.0)
    lower = int(math.floor(pos))
    upper = int(math.ceil(pos))
    if lower == upper:
        return ordered[lower]
    weight = pos - lower
    return ordered[lower] * (1.0 - weight) + ordered[upper] * weight


class DuckDBSession:
    """Persistent DuckDB CLI subprocess for accurate warm-session timing."""

    def __init__(self, duckdb_bin: str, secrets: list[str]) -> None:
        self._duckdb_bin = duckdb_bin
        self._secrets = secrets
        self._proc: subprocess.Popen[str] | None = None
        self._seq = 0

    def __enter__(self) -> DuckDBSession:
        self._proc = subprocess.Popen(
            [self._duckdb_bin, "-batch", "-csv", "-noheader", ":memory:"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        assert self._proc.stdin is not None
        self._proc.stdin.write(".bail on\n")
        self._proc.stdin.flush()
        return self

    def execute(self, sql: str) -> tuple[float, list[str]]:
        assert self._proc is not None
        assert self._proc.stdin is not None
        assert self._proc.stdout is not None
        assert self._proc.stderr is not None

        self._seq += 1
        sentinel = f"__BENCH_SENTINEL_{self._seq}__"
        payload = sql.rstrip() + f"\nSELECT '{sentinel}';\n"

        t0 = time.perf_counter()
        self._proc.stdin.write(payload)
        self._proc.stdin.flush()

        rows: list[str] = []
        while True:
            line = self._proc.stdout.readline()
            if line == "":
                self._proc.stdin.close()
                rc = self._proc.wait()
                err_text = redact(self._proc.stderr.read().strip(), self._secrets)
                raise RuntimeError(f"DuckDB execution failed (exit {rc}): {err_text}")
            stripped = line.strip()
            if stripped == sentinel:
                break
            rows.append(stripped)

        elapsed_ms = (time.perf_counter() - t0) * 1000.0
        return elapsed_ms, rows

    def __exit__(self, exc_type: object, exc_val: object, exc_tb: object) -> None:
        if self._proc is None:
            return
        try:
            if self._proc.stdin and not self._proc.stdin.closed:
                self._proc.stdin.close()
            if exc_type is not None:
                self._proc.terminate()
                self._proc.wait(timeout=10)
            else:
                rc = self._proc.wait()
                stderr_text = self._proc.stderr.read().strip() if self._proc.stderr else ""
                if rc != 0:
                    raise RuntimeError(
                        f"DuckDB session exited with code {rc}: {redact(stderr_text, self._secrets)}"
                    )
        finally:
            if self._proc.poll() is None:
                self._proc.kill()
                self._proc.wait()


def oracle_exec_sql(conn: str, statement: str) -> str:
    return f"SELECT oracle_execute('{sql_quote(conn)}', '{sql_quote(statement)}');"


def setup_fixtures(
    duckdb_bin: str,
    conn: str,
    parallel_conn: str,
    rows: int,
    secrets: list[str],
) -> None:
    """Create and populate benchmark tables and gather exact table statistics."""
    outer_n = max(1, (rows + 999) // 1000)
    print(f"Setting up Oracle benchmark fixtures ({rows} rows)...", flush=True)

    with DuckDBSession(duckdb_bin, secrets) as session:
        session.execute("SET oracle_call_timeout_ms = 0;")

        drop_bulk = (
            "BEGIN EXECUTE IMMEDIATE 'DROP TABLE bench_bulk PURGE'; "
            "EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END;"
        )
        session.execute(oracle_exec_sql(conn, drop_bulk))

        create_bulk = (
            "CREATE TABLE bench_bulk ("
            "  id NUMBER(10) PRIMARY KEY,"
            "  category VARCHAR2(16),"
            "  val_num NUMBER(12,2),"
            "  val_bdbl BINARY_DOUBLE,"
            "  val_dt DATE,"
            "  val_ts TIMESTAMP(6),"
            "  val_tstz TIMESTAMP(6) WITH TIME ZONE,"
            "  val_str VARCHAR2(64)"
            ") STORAGE (INITIAL 64K NEXT 64K)"
        )
        session.execute(oracle_exec_sql(conn, create_bulk))

        populate_bulk = (
            "INSERT /*+ APPEND */ INTO bench_bulk "
            "(id, category, val_num, val_bdbl, val_dt, val_ts, val_tstz, val_str) "
            "SELECT "
            "  id, "
            "  'cat_' || LPAD(TO_CHAR(MOD(id, 20)), 2, '0'), "
            "  CASE WHEN MOD(id, 50) = 0 THEN NULL ELSE ROUND(MOD(id * 37, 100000) / 100, 2) END, "
            "  TO_BINARY_DOUBLE(MOD(id, 1000) + 0.125), "
            "  DATE '2024-01-01' + MOD(id, 365), "
            "  CAST(TIMESTAMP '2024-01-01 00:00:00.000000' + "
            "    NUMTODSINTERVAL(MOD(id, 86400) + MOD(id, 1000) / 1000000, 'SECOND') AS TIMESTAMP(6)), "
            "  FROM_TZ("
            "    CAST(TIMESTAMP '2024-01-01 00:00:00.000000' + "
            "      NUMTODSINTERVAL(MOD(id, 365), 'DAY') + "
            "      NUMTODSINTERVAL(MOD(id, 86400), 'SECOND') AS TIMESTAMP(6)), "
            "    CASE MOD(id, 3) WHEN 0 THEN '+00:00' WHEN 1 THEN '+05:30' ELSE '-04:00' END"
            "  ), "
            "  'payload-' || LPAD(TO_CHAR(id), 8, '0') || '-benchmark-row' "
            "FROM ("
            "  SELECT (b.m - 1) * 1000 + a.n AS id "
            "  FROM (SELECT LEVEL n FROM DUAL CONNECT BY LEVEL <= 1000) a "
            f"  CROSS JOIN (SELECT LEVEL m FROM DUAL CONNECT BY LEVEL <= {outer_n}) b"
            f") WHERE id <= {rows}"
        )
        session.execute(oracle_exec_sql(conn, populate_bulk))
        session.execute(
            oracle_exec_sql(
                conn,
                "BEGIN DBMS_STATS.GATHER_TABLE_STATS(USER, 'BENCH_BULK', estimate_percent => 100); END;",
            )
        )

        drop_write = (
            "BEGIN EXECUTE IMMEDIATE 'DROP TABLE bench_write PURGE'; "
            "EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END;"
        )
        session.execute(oracle_exec_sql(conn, drop_write))
        create_write = (
            "CREATE TABLE bench_write ("
            "  id NUMBER(10),"
            "  val_num NUMBER(12,2),"
            "  val_bdbl BINARY_DOUBLE,"
            "  val_dt DATE,"
            "  val_ts TIMESTAMP(6),"
            "  val_str VARCHAR2(64)"
            ")"
        )
        session.execute(oracle_exec_sql(conn, create_write))

        setup_meta = (
            "BEGIN "
            "  FOR i IN 1..25 LOOP "
            "    DECLARE v_name VARCHAR2(32) := 'BENCH_META_' || LPAD(TO_CHAR(i), 2, '0'); "
            "    BEGIN "
            "      BEGIN EXECUTE IMMEDIATE 'DROP TABLE ' || v_name || ' PURGE'; "
            "      EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END; "
            "      EXECUTE IMMEDIATE 'CREATE TABLE ' || v_name || ' (' "
            "        || 'id NUMBER(10) NOT NULL, ' "
            "        || 'code VARCHAR2(32) NOT NULL, ' "
            "        || 'amount NUMBER(12,2), ' "
            "        || 'rate BINARY_DOUBLE, ' "
            "        || 'created_dt DATE NOT NULL, ' "
            "        || 'updated_ts TIMESTAMP(6))'; "
            "    END; "
            "  END LOOP; "
            "END;"
        )
        session.execute(oracle_exec_sql(conn, setup_meta))

        drop_part = (
            "BEGIN EXECUTE IMMEDIATE 'DROP TABLE bench_part PURGE'; "
            "EXCEPTION WHEN OTHERS THEN IF SQLCODE != -942 THEN RAISE; END IF; END;"
        )
        session.execute(oracle_exec_sql(parallel_conn, drop_part))
        create_part = (
            "CREATE TABLE bench_part ("
            "  id NUMBER(10),"
            "  grp NUMBER(5),"
            "  val_num NUMBER(12,2)"
            ") PARTITION BY HASH (id) PARTITIONS 4"
        )
        session.execute(oracle_exec_sql(parallel_conn, create_part))

        populate_part = (
            "INSERT /*+ APPEND */ INTO bench_part (id, grp, val_num) "
            "SELECT "
            "  id, "
            "  MOD(id, 100), "
            "  ROUND(MOD(id * 37, 100000) / 100, 2) "
            "FROM ("
            "  SELECT (b.m - 1) * 1000 + a.n AS id "
            "  FROM (SELECT LEVEL n FROM DUAL CONNECT BY LEVEL <= 1000) a "
            f"  CROSS JOIN (SELECT LEVEL m FROM DUAL CONNECT BY LEVEL <= {outer_n}) b"
            f") WHERE id <= {rows}"
        )
        session.execute(oracle_exec_sql(parallel_conn, populate_part))
        session.execute(
            oracle_exec_sql(
                parallel_conn,
                "BEGIN DBMS_STATS.GATHER_TABLE_STATS(USER, 'BENCH_PART', estimate_percent => 100); END;",
            )
        )
        session.execute(
            oracle_exec_sql(
                parallel_conn,
                "BEGIN DBMS_SESSION.SLEEP(5); END;",
            )
        )


def summarize_metric(
    samples_ms: list[float],
    throughput_value: float,
    throughput_unit: str,
    metric_kind: str,
    notes: str,
    extra: dict[str, object] | None = None,
) -> dict[str, object]:
    median_ms = statistics.median(samples_ms)
    p95_ms = percentile(samples_ms, 95.0)
    entry: dict[str, object] = {
        "median_ms": round(median_ms, 3),
        "p95_ms": round(p95_ms, 3),
        "samples_ms": [round(s, 3) for s in samples_ms],
        "throughput": round(throughput_value, 2),
        "throughput_unit": throughput_unit,
        metric_kind: round(throughput_value, 2),
        "notes": notes,
    }
    if extra:
        entry.update(extra)
    return entry


def bench_warm_point_lookups(
    duckdb_bin: str,
    conn: str,
    warmup: int,
    iterations: int,
    rows: int,
    secrets: list[str],
) -> dict[str, object]:
    """Workload 1: 50 sequential point lookups inside one warm attached session."""
    step = max(1, rows // 50)
    keys = [1 + ((j * step) % rows) for j in range(50)]
    batch_sql = "\n".join(
        f"SELECT id, val_num, val_str FROM ora.bench_bulk WHERE id = {k};" for k in keys
    )

    with DuckDBSession(duckdb_bin, secrets) as session:
        session.execute(f"ATTACH '{sql_quote(conn)}' AS ora (TYPE ORACLE);")
        for _ in range(warmup):
            session.execute(batch_sql)
        samples: list[float] = []
        for _ in range(iterations):
            elapsed_ms, _ = session.execute(batch_sql)
            samples.append(elapsed_ms)

    median_ms = statistics.median(samples)
    lookups_per_sec = 50.0 / (median_ms / 1000.0) if median_ms > 0 else 0.0
    notes = f"50 lookups/iter ({median_ms / 50.0:.2f} ms/lookup)"
    return summarize_metric(samples, lookups_per_sec, "lookups/s", "ops_per_sec", notes)


def bench_bulk_single_stream_scan(
    duckdb_bin: str,
    conn: str,
    warmup: int,
    iterations: int,
    rows: int,
    secrets: list[str],
) -> dict[str, object]:
    """Workload 2: Full single-stream scan across all column types with SUM blocking agg pushdown."""
    query = (
        "SELECT SUM(id), SUM(val_num), COUNT(val_dt), COUNT(val_ts), "
        "COUNT(val_tstz), COUNT(val_str) FROM ora.bench_bulk;"
    )

    with DuckDBSession(duckdb_bin, secrets) as session:
        session.execute(f"ATTACH '{sql_quote(conn)}' AS ora (TYPE ORACLE);")
        session.execute("SET oracle_connection_limit = 1;")
        for _ in range(warmup):
            session.execute(query)
        samples: list[float] = []
        for _ in range(iterations):
            elapsed_ms, _ = session.execute(query)
            samples.append(elapsed_ms)

    median_ms = statistics.median(samples)
    rows_per_sec = rows / (median_ms / 1000.0) if median_ms > 0 else 0.0
    return summarize_metric(samples, rows_per_sec, "rows/s", "rows_per_sec", f"1 thread, {rows} rows")


def bench_parallel_large_table_scan(
    duckdb_bin: str,
    parallel_conn: str,
    warmup: int,
    iterations: int,
    rows: int,
    secrets: list[str],
) -> tuple[dict[str, object], dict[str, object]]:
    """Workload 3: Parallel AS OF SCN partitioned scan (4 threads) vs 1-thread baseline."""
    query = "SELECT SUM(id), SUM(val_num) FROM ora_par.bench_part;"

    with DuckDBSession(duckdb_bin, secrets) as session:
        session.execute(f"ATTACH '{sql_quote(parallel_conn)}' AS ora_par (TYPE ORACLE);")

        session.execute("SET oracle_connection_limit = 1;")
        for _ in range(warmup):
            session.execute(query)
        samples_1t: list[float] = []
        for _ in range(iterations):
            elapsed_ms, _ = session.execute(query)
            samples_1t.append(elapsed_ms)

        session.execute("SET oracle_connection_limit = 4;")
        for _ in range(warmup):
            session.execute(query)
        samples_4t: list[float] = []
        for _ in range(iterations):
            elapsed_ms, _ = session.execute(query)
            samples_4t.append(elapsed_ms)

        _, debug_rows = session.execute("SELECT oracle_debug_last_query();")
        last_sql = "\n".join(debug_rows)
        mode_tag = "AS OF SCN" if "AS OF SCN" in last_sql else "single-thread fallback"

    median_1t = statistics.median(samples_1t)
    median_4t = statistics.median(samples_4t)
    speedup = median_1t / median_4t if median_4t > 0 else 0.0
    rows_per_sec_4t = rows / (median_4t / 1000.0) if median_4t > 0 else 0.0
    rows_per_sec_1t = rows / (median_1t / 1000.0) if median_1t > 0 else 0.0

    parallel_metric = summarize_metric(
        samples_4t,
        rows_per_sec_4t,
        "rows/s",
        "rows_per_sec",
        f"4t vs 1t: {speedup:.2f}x ({mode_tag})",
        {"parallel_speedup": round(speedup, 3)},
    )
    baseline_1t_metric = summarize_metric(
        samples_1t,
        rows_per_sec_1t,
        "rows/s",
        "rows_per_sec",
        f"1 thread baseline, {rows} rows",
    )
    return parallel_metric, baseline_1t_metric


def bench_analytical_pushdown_and_join(
    duckdb_bin: str,
    conn: str,
    warmup: int,
    iterations: int,
    rows: int,
    secrets: list[str],
) -> tuple[dict[str, object], dict[str, object]]:
    """Workload 4: Pushdown suite (LIMIT, TopN, agg, DISTINCT, complex filter, JOIN) on vs off."""
    step_in = max(1, rows // 150)
    in_ids: list[int] = []
    seen_ids: set[int] = set()
    for j in range(150):
        candidate = 1 + ((j * step_in) % rows)
        if candidate not in seen_ids:
            seen_ids.add(candidate)
            in_ids.append(candidate)
    next_id = rows + 1
    while len(in_ids) < 150:
        in_ids.append(next_id)
        next_id += 1
    in_clause = ", ".join(str(v) for v in in_ids)

    probe_count = min(50, rows)
    probe_base = max(1, rows // 2)
    probe_end = min(rows, probe_base + probe_count - 1)
    probe_start = max(1, probe_end - probe_count + 1)

    suite_sql = "\n".join(
        [
            "SELECT id, category, val_num FROM ora.bench_bulk LIMIT 50 OFFSET 100;",
            "SELECT id, val_num, category FROM ora.bench_bulk ORDER BY val_num DESC NULLS LAST LIMIT 50;",
            "SELECT category, COUNT(*), MIN(val_num), MAX(val_num) FROM ora.bench_bulk GROUP BY category ORDER BY category;",
            "SELECT DISTINCT category FROM ora.bench_bulk ORDER BY category;",
            (
                "SELECT COUNT(*) FROM ora.bench_bulk "
                "WHERE ((category = 'cat_01' OR category = 'cat_02') "
                "  OR (category = 'cat_03' AND val_num > 500)) "
                "AND category NOT IN ('cat_18', 'cat_19') "
                f"AND id IN ({in_clause}) "
                "AND val_tstz >= TIMESTAMP '2024-06-01 00:00:00';"
            ),
            (
                "SELECT b.id, b.category, b.val_num FROM ora.bench_bulk b "
                "INNER JOIN bench_probe_keys k ON b.id = k.k;"
            ),
        ]
    )

    def run_variant(pushdown_enabled: bool) -> list[float]:
        flag = "true" if pushdown_enabled else "false"
        with DuckDBSession(duckdb_bin, secrets) as session:
            session.execute(f"SET oracle_enable_pushdown = {flag};")
            session.execute(f"ATTACH '{sql_quote(conn)}' AS ora (TYPE ORACLE);")
            session.execute(
                "CREATE TEMP TABLE bench_probe_keys (k DECIMAL(10,0));\n"
                f"INSERT INTO bench_probe_keys SELECT i::DECIMAL(10,0) FROM range({probe_start}, {probe_end + 1}) t(i);"
            )
            for _ in range(warmup):
                session.execute(suite_sql)
            samples: list[float] = []
            for _ in range(iterations):
                elapsed_ms, _ = session.execute(suite_sql)
                samples.append(elapsed_ms)
            return samples

    samples_on = run_variant(True)
    samples_off = run_variant(False)

    median_on = statistics.median(samples_on)
    median_off = statistics.median(samples_off)
    speedup = median_off / median_on if median_on > 0 else 0.0
    qps_on = 6.0 / (median_on / 1000.0) if median_on > 0 else 0.0
    qps_off = 6.0 / (median_off / 1000.0) if median_off > 0 else 0.0

    pushdown_on_metric = summarize_metric(
        samples_on,
        qps_on,
        "queries/s",
        "ops_per_sec",
        f"6 queries/iter, vs off: {speedup:.2f}x",
        {"pushdown_speedup": round(speedup, 3)},
    )
    pushdown_off_metric = summarize_metric(
        samples_off,
        qps_off,
        "queries/s",
        "ops_per_sec",
        "6 queries/iter, pushdown=off baseline",
    )
    return pushdown_on_metric, pushdown_off_metric


def bench_batched_insert_write(
    duckdb_bin: str,
    conn: str,
    warmup: int,
    iterations: int,
    write_rows: int,
    secrets: list[str],
) -> dict[str, object]:
    """Workload 5: Truncate before each iteration and time batched INSERT INTO ora.bench_write."""
    truncate_sql = oracle_exec_sql(conn, "TRUNCATE TABLE bench_write")
    insert_sql = (
        "INSERT INTO ora.bench_write "
        "SELECT i, (i % 1000) + 0.25, i * 1.5, DATE '2024-01-01', "
        "TIMESTAMP '2024-06-15 12:34:56.123456', 'bench-row-' || i::VARCHAR "
        f"FROM range(1, {write_rows} + 1) t(i);"
    )

    with DuckDBSession(duckdb_bin, secrets) as session:
        session.execute(f"ATTACH '{sql_quote(conn)}' AS ora (TYPE ORACLE);")
        for _ in range(warmup):
            session.execute(truncate_sql)
            session.execute(insert_sql)
        samples: list[float] = []
        for _ in range(iterations):
            session.execute(truncate_sql)
            elapsed_ms, _ = session.execute(insert_sql)
            samples.append(elapsed_ms)

    median_ms = statistics.median(samples)
    rows_per_sec = write_rows / (median_ms / 1000.0) if median_ms > 0 else 0.0
    return summarize_metric(samples, rows_per_sec, "rows/s", "rows_per_sec", f"{write_rows} rows/iter")


def bench_catalog_attach_and_show_tables(
    duckdb_bin: str,
    conn: str,
    warmup: int,
    iterations: int,
    secrets: list[str],
) -> dict[str, object]:
    """Workload 6: Clear cache, ATTACH, enumerate duckdb_tables and duckdb_columns, DETACH."""
    catalog_sql = "\n".join(
        [
            "SELECT oracle_clear_cache();",
            f"ATTACH '{sql_quote(conn)}' AS ora_meta (TYPE ORACLE);",
            "SELECT COUNT(*) FROM duckdb_tables() WHERE database_name = 'ora_meta';",
            "SELECT COUNT(*) FROM duckdb_columns() WHERE database_name = 'ora_meta';",
            "DETACH ora_meta;",
        ]
    )

    table_count = "?"
    col_count = "?"
    with DuckDBSession(duckdb_bin, secrets) as session:
        for _ in range(warmup):
            session.execute(catalog_sql)
        samples: list[float] = []
        for _ in range(iterations):
            elapsed_ms, out_rows = session.execute(catalog_sql)
            samples.append(elapsed_ms)
            if len(out_rows) >= 2:
                table_count = out_rows[-2]
                col_count = out_rows[-1]

    median_ms = statistics.median(samples)
    ops_per_sec = 1000.0 / median_ms if median_ms > 0 else 0.0
    notes = f"{table_count} tables, {col_count} columns"
    return summarize_metric(samples, ops_per_sec, "ops/s", "ops_per_sec", notes)


def format_throughput(value: float, unit: str) -> str:
    if value >= 1000.0:
        return f"{value:,.0f} {unit}"
    return f"{value:,.2f} {unit}"


def render_markdown_table(
    workloads: dict[str, dict[str, object]],
    baseline_workloads: dict[str, dict[str, object]] | None,
) -> str:
    lines: list[str] = []
    if baseline_workloads is not None:
        lines.append("| Workload | Median (ms) | P95 (ms) | Throughput | Notes | Baseline (ms) | Speedup |")
        lines.append("| --- | ---: | ---: | ---: | --- | ---: | ---: |")
    else:
        lines.append("| Workload | Median (ms) | P95 (ms) | Throughput | Notes |")
        lines.append("| --- | ---: | ---: | ---: | --- |")

    for name, metric in workloads.items():
        median_ms = float(metric["median_ms"])
        p95_ms = float(metric["p95_ms"])
        throughput = format_throughput(float(metric["throughput"]), str(metric["throughput_unit"]))
        notes = str(metric["notes"])

        if baseline_workloads is not None:
            base_entry = baseline_workloads.get(name)
            if isinstance(base_entry, dict) and "median_ms" in base_entry:
                base_ms = float(base_entry["median_ms"])
                base_str = f"{base_ms:.2f}"
                speedup_str = f"{(base_ms / median_ms):.2f}x" if median_ms > 0 else "n/a"
            else:
                base_str = "n/a"
                speedup_str = "n/a"
            lines.append(
                f"| `{name}` | {median_ms:.2f} | {p95_ms:.2f} | {throughput} | {notes} | {base_str} | {speedup_str} |"
            )
        else:
            lines.append(
                f"| `{name}` | {median_ms:.2f} | {p95_ms:.2f} | {throughput} | {notes} |"
            )

    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--duckdb-bin", required=True)
    parser.add_argument("--iterations", type=int, required=True)
    parser.add_argument("--warmup", type=int, required=True)
    parser.add_argument("--rows", type=int, required=True)
    parser.add_argument("--write-rows", type=int, required=True)
    parser.add_argument("--mode", required=True)
    parser.add_argument("--git-head", required=True)
    parser.add_argument("--json-out", default="")
    parser.add_argument("--compare", default="")
    args = parser.parse_args()

    conn = os.environ["BENCH_ORACLE_CONN"]
    parallel_conn = os.environ["BENCH_ORACLE_PARALLEL_CONN"]
    secrets = build_redaction_tokens(conn, parallel_conn)

    baseline_workloads: dict[str, dict[str, object]] | None = None
    if args.compare:
        baseline_path = Path(args.compare)
        with baseline_path.open("r", encoding="utf-8") as handle:
            baseline_data = json.load(handle)
        raw_workloads = baseline_data.get("workloads")
        if not isinstance(raw_workloads, dict):
            raise ValueError("Baseline JSON missing 'workloads' object")
        baseline_workloads = raw_workloads

    try:
        setup_fixtures(args.duckdb_bin, conn, parallel_conn, args.rows, secrets)

        workloads: dict[str, dict[str, object]] = {}
        print("Running workload 1/6: warm_point_lookups...", flush=True)
        workloads["warm_point_lookups"] = bench_warm_point_lookups(
            args.duckdb_bin, conn, args.warmup, args.iterations, args.rows, secrets
        )

        print("Running workload 2/6: bulk_single_stream_scan...", flush=True)
        workloads["bulk_single_stream_scan"] = bench_bulk_single_stream_scan(
            args.duckdb_bin, conn, args.warmup, args.iterations, args.rows, secrets
        )

        print("Running workload 3/6: parallel_large_table_scan...", flush=True)
        par_4t, par_1t = bench_parallel_large_table_scan(
            args.duckdb_bin, parallel_conn, args.warmup, args.iterations, args.rows, secrets
        )
        workloads["parallel_large_table_scan"] = par_4t
        workloads["parallel_large_table_scan_1t"] = par_1t

        print("Running workload 4/6: analytical_pushdown_and_join...", flush=True)
        ana_on, ana_off = bench_analytical_pushdown_and_join(
            args.duckdb_bin, conn, args.warmup, args.iterations, args.rows, secrets
        )
        workloads["analytical_pushdown_and_join"] = ana_on
        workloads["analytical_pushdown_off"] = ana_off

        print("Running workload 5/6: batched_insert_write...", flush=True)
        workloads["batched_insert_write"] = bench_batched_insert_write(
            args.duckdb_bin, conn, args.warmup, args.iterations, args.write_rows, secrets
        )

        print("Running workload 6/6: catalog_attach_and_show_tables...", flush=True)
        workloads["catalog_attach_and_show_tables"] = bench_catalog_attach_and_show_tables(
            args.duckdb_bin, conn, args.warmup, args.iterations, secrets
        )
    except Exception as exc:
        print(f"Benchmark error: {redact(str(exc), secrets)}", file=sys.stderr)
        sys.exit(1)

    timestamp_utc = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    report = {
        "git_head": args.git_head,
        "timestamp_utc": timestamp_utc,
        "config": {
            "mode": args.mode,
            "iterations": args.iterations,
            "warmup": args.warmup,
            "rows": args.rows,
            "write_rows": args.write_rows,
        },
        "workloads": workloads,
    }

    if args.json_out:
        out_path = Path(args.json_out)
        if out_path.parent:
            out_path.parent.mkdir(parents=True, exist_ok=True)
        with out_path.open("w", encoding="utf-8") as handle:
            json.dump(report, handle, indent=2)
            handle.write("\n")

    print("")
    print(
        f"Benchmark Summary (git={args.git_head}, mode={args.mode}, "
        f"rows={args.rows}, write_rows={args.write_rows}, "
        f"warmup={args.warmup}, iterations={args.iterations})"
    )
    print("")
    print(render_markdown_table(workloads, baseline_workloads))
    if args.json_out:
        print("")
        print(f"Wrote JSON metrics to {args.json_out}")


main()
PY
}

#######################################
# Main entrypoint.
# Arguments:
#   CLI arguments
#######################################
main() {
  parse_args "$@"

  if ! command -v python3 >/dev/null 2>&1; then
    err "python3 is required to run benchmarks."
    exit 1
  fi

  if [[ -n "${COMPARE_JSON}" ]]; then
    if [[ ! -r "${COMPARE_JSON}" ]]; then
      err "Baseline JSON file not found or not readable: ${COMPARE_JSON}"
      exit 1
    fi
    python3 - "${COMPARE_JSON}" <<'PY'
from __future__ import annotations

import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as handle:
    data = json.load(handle)
if not isinstance(data, dict) or not isinstance(data.get("workloads"), dict):
    print("Error: --compare file must be a JSON object containing 'workloads'.", file=sys.stderr)
    sys.exit(1)
PY
  fi

  ensure_duckdb_bin

  trap cleanup EXIT

  local mode="external"
  if [[ -z "${ORACLE_CONN}" ]]; then
    mode="container"
    detect_runtime

    local oracle_image="${ORACLE_IMAGE:-${DEFAULT_ORACLE_IMAGE}}"
    echo "Finding available port in ${PORT_START}..${PORT_END}..."
    DB_PORT=$(get_free_port "${PORT_START}" "${PORT_END}") || {
      err "No free port found between ${PORT_START} and ${PORT_END}."
      exit 1
    }
    echo "Using port: ${DB_PORT}"
    echo "Starting Oracle container '${CONTAINER_NAME}' using ${RUNTIME} (${oracle_image})..."

    remove_stale_container

    INIT_STAGE_DIR=$(mktemp -d)
    chmod 0755 "${INIT_STAGE_DIR}"
    cp "${SETUP_DIR}"/*.sql "${INIT_STAGE_DIR}/"
    chmod 0644 "${INIT_STAGE_DIR}"/*.sql

    ${RUNTIME} run -d \
      --name "${CONTAINER_NAME}" \
      -p "${DB_PORT}:1521" \
      -e ORACLE_PASSWORD="${DB_PASSWORD}" \
      -e APP_USER="${DB_USER}" \
      -e APP_USER_PASSWORD="${DB_USER_PWD}" \
      -v "${INIT_STAGE_DIR}:/container-entrypoint-initdb.d:ro" \
      "${oracle_image}" >/dev/null
    STARTED_CONTAINER=1

    wait_for_db "${CONTAINER_NAME}"

    ORACLE_CONN="${DB_USER}/${DB_USER_PWD}@//localhost:${DB_PORT}/FREEPDB1"
    if [[ -z "${PARALLEL_CONN}" ]]; then
      PARALLEL_CONN="${PARALLEL_USER}/${PARALLEL_USER_PWD}@//localhost:${DB_PORT}/FREEPDB1"
    fi
  else
    if [[ -z "${PARALLEL_CONN}" ]]; then
      PARALLEL_CONN="${ORACLE_CONN}"
    fi
  fi

  wait_for_connections
  TABLES_CREATED=1
  run_benchmarks "${mode}"
}

main "$@"
