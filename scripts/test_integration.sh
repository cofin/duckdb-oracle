#!/bin/bash
#
# Copyright 2025 DuckDB-Oracle Extension Authors
#
# Script to run integration tests against an Oracle Database container.
# Follows Google Shell Style Guide.
#
# Usage:
#   ./scripts/test_integration.sh [--keep-container] [--no-cleanup]
#
# Options:
#   --keep-container  Keep container running after tests (for debugging)
#   --no-cleanup      Alias for --keep-container
#
# Environment Variables:
#   ORACLE_IMAGE      Oracle container image (default: gvenzl/oracle-free:23-slim)
#   SKIP_BUILD        Skip build step if set to 1
#   CI                Set to true in CI environments (auto-cleanup disabled)

set -euo pipefail

# Constants
readonly DEFAULT_ORACLE_IMAGE="gvenzl/oracle-free:23-slim"
readonly CONTAINER_NAME="duckdb-oracle-test-db"
readonly DB_PASSWORD="password"
readonly DB_USER="duckdb_test"
readonly DB_USER_PWD="duckdb_test"
readonly SETUP_DIR="$(pwd)/test/integration_tests/init_sql"
readonly INTEGRATION_TEMP_TEST_FILE="test/integration_temp.test"

# Flags
CLEANUP_ENABLED=1
SHOW_LOGS=0
INIT_STAGE_DIR=""
# Per-test timeout (seconds) to avoid indefinite hangs when something goes wrong
: "${INTEGRATION_TEST_TIMEOUT:=120}"

#######################################
# Remove any stale test container using the same name to avoid conflicts.
# Runs before starting a new container. Cleans both running and exited states.
#######################################
remove_stale_container() {
  if ${RUNTIME} ps -a --format '{{.Names}}' | grep -Fxq "${CONTAINER_NAME}"; then
    echo "Found existing container '${CONTAINER_NAME}', removing to avoid name conflict..."
    ${RUNTIME} stop "${CONTAINER_NAME}" >/dev/null 2>&1 || true
    ${RUNTIME} rm "${CONTAINER_NAME}" >/dev/null 2>&1 || true
  fi
}

# Parse command line arguments
while [[ $# -gt 0 ]]; do
  case "$1" in
    --keep-container|--no-cleanup)
      CLEANUP_ENABLED=0
      shift
      ;;
    --show-logs)
      SHOW_LOGS=1
      shift
      ;;
    --help|-h)
      echo "Usage: $0 [--keep-container] [--no-cleanup] [--show-logs]"
      echo ""
      echo "Options:"
      echo "  --keep-container  Keep container running after tests"
      echo "  --no-cleanup      Alias for --keep-container"
      echo "  --show-logs       Show container logs on failure"
      echo ""
      echo "Environment Variables:"
      echo "  ORACLE_IMAGE      Oracle container image"
      echo "  SKIP_BUILD        Skip build if set to 1"
      echo "  CI                Set to true in CI environments"
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      echo "Use --help for usage information" >&2
      exit 1
      ;;
  esac
done

# In CI, default to cleanup unless explicitly disabled
if [[ "${CI:-false}" == "true" && "$CLEANUP_ENABLED" -eq 1 ]]; then
  echo "Running in CI mode with cleanup enabled"
fi

# Detect container runtime
if command -v podman >/dev/null 2>&1; then
  readonly RUNTIME="podman"
elif command -v docker >/dev/null 2>&1; then
  readonly RUNTIME="docker"
else
  echo "Error: Neither docker nor podman found." >&2
  exit 1
fi

#######################################
# Print error message to stderr.
# Arguments:
#   Message string
#######################################
err() {
  echo "[$(date +'%Y-%m-%dT%H:%M:%S%z')]: $*" >&2
}

#######################################
# Find a free port in a given range.
# Arguments:
#   Start port (default 1521)
#   End port (default 1550)
# Returns:
#   Available port number to stdout
#######################################
get_free_port() {
  local start_port="${1:-1521}"
  local end_port="${2:-1550}"
  
  if command -v nc >/dev/null 2>&1; then
    for ((port=start_port; port<=end_port; port++)); do
      if ! nc -z localhost "$port" 2>/dev/null; then
        echo "$port"
        return 0
      fi
    done
  elif command -v python3 >/dev/null 2>&1; then
    python3 -c 'import socket; s=socket.socket(); s.bind(("", 0)); print(s.getsockname()[1]); s.close()'
    return 0
  fi
  
  err "No free port found between $start_port and $end_port"
  return 1
}

#######################################
# Cleanup container on exit.
#######################################
cleanup() {
  local exit_code=$?

  rm -f "${INTEGRATION_TEMP_TEST_FILE}"
  if [[ -n "${INIT_STAGE_DIR}" && -d "${INIT_STAGE_DIR}" ]]; then
    rm -rf "${INIT_STAGE_DIR}"
  fi

  if [[ "$CLEANUP_ENABLED" -eq 0 ]]; then
    echo ""
    echo "Container cleanup disabled (--keep-container flag)"
    echo "Container '${CONTAINER_NAME}' is still running on port ${db_port:-unknown}"
    echo "Connection string: ${DB_USER}/${DB_USER_PWD}@//localhost:${db_port:-11521}/FREEPDB1"
    echo ""
    echo "To stop and remove manually:"
    echo "  ${RUNTIME} stop ${CONTAINER_NAME}"
    echo "  ${RUNTIME} rm ${CONTAINER_NAME}"
    return 0
  fi

  if [[ $exit_code -ne 0 && $SHOW_LOGS -eq 1 ]]; then
    echo "Test failed (exit code: $exit_code). Container logs:"
    ${RUNTIME} logs "${CONTAINER_NAME}" 2>&1 | tail -n 100 || true
  fi

  echo "Cleaning up container ${CONTAINER_NAME}..."
  ${RUNTIME} stop "${CONTAINER_NAME}" >/dev/null 2>&1 || true
  ${RUNTIME} rm "${CONTAINER_NAME}" >/dev/null 2>&1 || true
}

#######################################
# Wait for Oracle to be ready.
# Arguments:
#   Container name
#######################################
wait_for_db() {
  local container="$1"
  echo "Waiting for Oracle Database to be ready..."
  
  # Loop until the logs show the database is ready. We intentionally wait for the
  # explicit "DATABASE IS READY TO USE!" marker that is printed *after* init scripts run
  # to avoid racing before APP_USER is created.
  local retries=200   # 200 * 2s = 400s max wait
  local count=0
  
  set +o pipefail
  while [[ "${count}" -lt "${retries}" ]]; do
    if ${RUNTIME} logs "${container}" 2>&1 | grep -Eq "DATABASE IS READY TO USE!"; then
      echo "Oracle Database signalled ready."
      set -o pipefail
      return 0
    fi
    
    # Check if container is still running
    if [[ -z "$(${RUNTIME} ps -q -f name="${container}")" ]]; then
       echo "Container died unexpectedly."
       set -o pipefail
       return 1
    fi

    sleep 2
    ((++count))
    echo -n "$count "
  done
  set -o pipefail
  
  echo "" # Newline
  err "Timeout waiting for database to start. Check container logs above."
  return 1
}

#######################################
# Render connection placeholders and execute a single integration test file.
# Arguments:
#   Test file path
#   Optional NLS_LANG mode: "inherit" (default), "unset", or explicit locale
#######################################
run_integration_test_file() {
  local test_file="$1"
  local nls_lang_mode="${2:-inherit}"

  echo "Running test: ${test_file} (NLS_LANG=${nls_lang_mode})"

  python3 -c '
import os, pathlib, sys
src, dst = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
content = src.read_text(encoding="utf-8")
for var in ("ORACLE_HOST", "ORACLE_PORT", "ORACLE_SERVICE", "ORACLE_USER", "ORACLE_PASSWORD", "ORACLE_CONNECTION_STRING"):
    content = content.replace(f"${{{var}}}", os.environ.get(var, ""))
dst.write_text(content, encoding="utf-8")
' "${test_file}" "${INTEGRATION_TEMP_TEST_FILE}"

  local cmd=()
  if [[ "${nls_lang_mode}" == "unset" ]]; then
    cmd+=(env -u NLS_LANG)
  elif [[ "${nls_lang_mode}" != "inherit" ]]; then
    cmd+=(env "NLS_LANG=${nls_lang_mode}")
  fi

  if command -v timeout >/dev/null 2>&1; then
    cmd+=(timeout "${INTEGRATION_TEST_TIMEOUT}")
  fi
  cmd+=(./build/release/test/unittest "${INTEGRATION_TEMP_TEST_FILE}")

  "${cmd[@]}"
  rm -f "${INTEGRATION_TEMP_TEST_FILE}"
}

#######################################
# Main execution.
#######################################
main() {
  local oracle_image="${1:-${ORACLE_IMAGE:-${DEFAULT_ORACLE_IMAGE}}}"
  
  trap cleanup EXIT

  echo "Finding available port..."
  # Start looking from 11521 to avoid standard 1521 conflicts
  local db_port
  db_port=$(get_free_port 11521 11600)
  echo "Using port: ${db_port}"

  echo "Starting Oracle container using ${RUNTIME}..."
  echo "Image: ${oracle_image}"

  # Ensure no name conflicts from previous runs
  remove_stale_container
  
  # Stage init SQL into a world-readable temp dir so container uid 54321 (oracle)
  # can read /container-entrypoint-initdb.d even when host checkouts use 0750 dirs.
  INIT_STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/duckdb-oracle-init.XXXXXX")"
  chmod 0755 "${INIT_STAGE_DIR}"
  cp -a "${SETUP_DIR}/." "${INIT_STAGE_DIR}/"
  chmod -R a+rX "${INIT_STAGE_DIR}"

  # Start container
  # We map the setup scripts to /container-entrypoint-initdb.d which gvenzl images run on startup
  ${RUNTIME} run -d \
    --name "${CONTAINER_NAME}" \
    -p "${db_port}:1521" \
    -e ORACLE_PASSWORD="${DB_PASSWORD}" \
    -e APP_USER="${DB_USER}" \
    -e APP_USER_PASSWORD="${DB_USER_PWD}" \
    -v "${INIT_STAGE_DIR}:/container-entrypoint-initdb.d:ro" \
    "${oracle_image}"

  wait_for_db "${CONTAINER_NAME}"
  # Small grace period to ensure init scripts (user creation) are fully committed
  sleep 15

  echo "Running DuckDB integration tests..."

  # Values rendered into temporary sqllogictest files.
  export ORACLE_HOST="localhost"
  export ORACLE_PORT="${db_port}"
  export ORACLE_SERVICE="FREEPDB1"
  export ORACLE_USER="${DB_USER}"
  export ORACLE_PASSWORD="${DB_USER_PWD}"

  # Legacy connection string format (for simple smoke tests)
  export ORACLE_CONNECTION_STRING="${DB_USER}/${DB_USER_PWD}@//localhost:${db_port}/FREEPDB1"
  
  # Run the tests (assuming 'make test' or specific test runner)
  # For now, we just verify connection via the manual script or run specific tests
  # Ideally, we pass a flag to the test runner to run integration tests
  
  # Example: Verify connection with a simple DuckDB query
  # We need to ensure the extension is built first
  if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
    echo "Building extension..."
    make release

    echo "Building unittest runner..."
    cmake --build build/release --target unittest
  else
    echo "SKIP_BUILD=1 set; assuming build artifacts already present."
  fi
  
  # Run integration tests from test/integration_tests directory
  local TEST_DIR="test/integration_tests"
  if [[ -d "$TEST_DIR" && $(find "$TEST_DIR" -name "*.test" | wc -l) -gt 0 ]]; then
    echo "Running integration test suite from ${TEST_DIR}/..."
    # Run tests sequentially in deterministic sorted order to avoid OCI connection/resource exhaustion issues
    while IFS= read -r -d '' test_file; do
      run_integration_test_file "${test_file}" "inherit"
    done < <(find "$TEST_DIR" -name "*.test" -print0 | sort -z)

    # Verify UTF-8 / NCHAR encoding, pushdown, and write fidelity under both unset and single-byte NLS_LANG
    local encoding_suites=(
      "test/integration_tests/oracle/type_conversion.test"
      "test/integration_tests/oracle/pushdown.test"
      "test/integration_tests/oracle/write.test"
    )
    for nls_mode in "unset" "POLISH_POLAND.EE8MSWIN1250"; do
      echo "Running dual NLS_LANG encoding verification (NLS_LANG=${nls_mode})..."
      for encoding_test in "${encoding_suites[@]}"; do
        run_integration_test_file "${encoding_test}" "${nls_mode}"
      done
    done
    echo "Integration tests completed successfully."
  else
    echo "No integration tests found in test/integration_tests/"
    echo "Creating basic smoke test to verify Oracle connection..."

    # Create a minimal smoke test to verify the integration script works
    cat <<EOF > "${INTEGRATION_TEMP_TEST_FILE}"
# name: test_oracle_integration_smoke
# description: Basic Oracle integration smoke test
# group: [oracle_integration]

# Verify basic connection and query
query I
SELECT * FROM oracle_query('${ORACLE_CONNECTION_STRING}', 'SELECT 1 FROM DUAL');
----
1

EOF

    echo "Executing smoke test..."
    ./build/release/test/unittest "${INTEGRATION_TEMP_TEST_FILE}"
    echo "Smoke test completed successfully."
  fi
}

main "$@"
