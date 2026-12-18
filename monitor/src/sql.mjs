// Every fixed SQL statement the monitor sends. Values only ever arrive through $n parameters, never through text joins.

export const SQL_BEGIN = `BEGIN`
export const SQL_COMMIT = `COMMIT`
export const SQL_ROLLBACK = `ROLLBACK`

export const SQL_CREATE_SOURCE_TABLE = `
CREATE TABLE IF NOT EXISTS monitor_source (
  name text PRIMARY KEY,
  kind text NOT NULL CHECK (kind IN ('strata', 'postgres')),
  first_seen timestamptz NOT NULL,
  last_seen timestamptz
)`

export const SQL_CREATE_SAMPLE_TABLE = `
CREATE TABLE IF NOT EXISTS monitor_sample (
  id bigserial PRIMARY KEY,
  source text NOT NULL REFERENCES monitor_source(name) ON DELETE CASCADE,
  kind text NOT NULL CHECK (kind IN ('strata', 'postgres')),
  taken_at timestamptz NOT NULL,
  data jsonb NOT NULL
)`

export const SQL_CREATE_SAMPLE_INDEX = `
CREATE INDEX IF NOT EXISTS monitor_sample_lookup
ON monitor_sample (source, kind, taken_at)`

export const SQL_REGISTER_SOURCE = `
INSERT INTO monitor_source (name, kind, first_seen, last_seen)
VALUES ($1, $2, $3, NULL)
ON CONFLICT (name) DO UPDATE
SET kind = EXCLUDED.kind
WHERE monitor_source.kind = EXCLUDED.kind
RETURNING name`

export const SQL_TOUCH_SOURCE = `
INSERT INTO monitor_source (name, kind, first_seen, last_seen)
VALUES ($1, $2, $3, $3)
ON CONFLICT (name) DO UPDATE
SET last_seen = EXCLUDED.last_seen
WHERE monitor_source.kind = EXCLUDED.kind
RETURNING name`

export const SQL_INSERT_SAMPLE = `
INSERT INTO monitor_sample (source, kind, taken_at, data)
VALUES ($1, $2, $3, $4::jsonb)`

export const SQL_DELETE_SOURCE = `
DELETE FROM monitor_source
WHERE name = $1
RETURNING name`

export const SQL_LIST_SOURCES = `
SELECT
  monitored_source.name,
  monitored_source.kind,
  monitored_source.first_seen,
  monitored_source.last_seen,
  latest.taken_at AS latest_at,
  latest.data AS latest_data
FROM monitor_source AS monitored_source
LEFT JOIN LATERAL (
  SELECT sample.taken_at, sample.data
  FROM monitor_sample AS sample
  WHERE sample.source = monitored_source.name
    AND sample.kind = monitored_source.kind
  ORDER BY sample.taken_at DESC, sample.id DESC
  LIMIT 1
) AS latest ON TRUE
ORDER BY monitored_source.name`

// Buckets the window in time and keeps the earliest sample of every bucket, or the latest of the final bucket.
export const SQL_LIST_SAMPLES = `
WITH windowed AS (
  SELECT
    taken_at,
    data,
    id,
    LEAST(
      floor(EXTRACT(EPOCH FROM (taken_at - $3::timestamptz)) * 1000 / $4::numeric)::bigint,
      $5::bigint - 1
    ) AS bucket
  FROM monitor_sample
  WHERE source = $1
    AND kind = $2
    AND taken_at >= $3
    AND taken_at <= $6
),
ranked AS (
  SELECT
    taken_at,
    data,
    bucket,
    row_number() OVER (PARTITION BY bucket ORDER BY taken_at ASC, id ASC) AS first_in_bucket,
    row_number() OVER (PARTITION BY bucket ORDER BY taken_at DESC, id DESC) AS last_in_bucket,
    max(bucket) OVER () AS last_bucket
  FROM windowed
)
SELECT taken_at, data
FROM ranked
WHERE (bucket < last_bucket AND first_in_bucket = 1)
   OR (bucket = last_bucket AND last_in_bucket = 1)
ORDER BY taken_at ASC
LIMIT $5`

export const SQL_DELETE_OLD_SAMPLES = `
DELETE FROM monitor_sample
WHERE id IN (
  SELECT id
  FROM monitor_sample
  WHERE taken_at < $1
  ORDER BY id
  LIMIT $2
)`

// Reads database-wide counters from pg_stat_database; the hit ratio is computed from the two raw block totals.
export const SQL_POSTGRES_DATABASE_STATS = `
SELECT
  COALESCE(sum(xact_commit), 0)::double precision AS commits,
  COALESCE(sum(xact_rollback), 0)::double precision AS rollbacks,
  COALESCE(sum(deadlocks), 0)::double precision AS deadlocks,
  COALESCE(sum(temp_bytes), 0)::double precision AS temp_bytes,
  COALESCE(sum(conflicts), 0)::double precision AS conflicts,
  COALESCE(sum(blks_hit), 0)::double precision AS blocks_hit,
  COALESCE(sum(blks_read), 0)::double precision AS blocks_read
FROM pg_stat_database
WHERE datname IS NOT NULL`

// Reads connection states, waits and ages from pg_stat_activity; it deliberately never selects client SQL text.
export const SQL_POSTGRES_ACTIVITY = `
SELECT
  COALESCE(state, $1) AS state,
  COALESCE(wait_event_type, $2) AS wait_event_type,
  count(*)::integer AS connections,
  (count(*) FILTER (WHERE state = $3))::integer AS idle_in_transaction,
  COALESCE(
    max((EXTRACT(EPOCH FROM (now() - xact_start)))::double precision),
    0
  ) AS oldest_transaction_seconds,
  COALESCE(
    max((EXTRACT(EPOCH FROM (now() - query_start)))::double precision)
      FILTER (WHERE state = $4),
    0
  ) AS longest_statement_seconds
FROM pg_stat_activity
WHERE backend_type = $5
  AND pid <> pg_backend_pid()
GROUP BY state, wait_event_type`

export const SQL_POSTGRES_WAITING_LOCKS = `
SELECT count(*)::integer AS waiting_locks
FROM pg_locks
WHERE NOT granted`

export const SQL_POSTGRES_DATABASES = `
SELECT
  COALESCE(sum(pg_database_size(oid)), 0)::double precision AS database_size_bytes,
  COALESCE(max(age(datfrozenxid)), 0)::double precision AS frozen_xid_age
FROM pg_database
WHERE datallowconn
  AND NOT datistemplate`

export const SQL_POSTGRES_RECOVERY = `
SELECT pg_is_in_recovery() AS in_recovery`

export const SQL_POSTGRES_REPLICATION = `
SELECT
  COALESCE(max(EXTRACT(EPOCH FROM replay_lag)), 0)::double precision AS replication_lag_seconds
FROM pg_stat_replication`

export const SQL_POSTGRES_SERVER = `
SELECT
  current_setting($1) AS server_version,
  current_setting($2)::integer AS server_version_number,
  pg_postmaster_start_time() AS postmaster_start_time`

export const SQL_POSTGRES_CHECKPOINTS_OLD = `
SELECT
  checkpoints_timed AS checkpoints_timed,
  checkpoints_req AS checkpoints_requested
FROM pg_stat_bgwriter`

export const SQL_POSTGRES_CHECKPOINTS_NEW = `
SELECT
  num_timed AS checkpoints_timed,
  num_requested AS checkpoints_requested
FROM pg_stat_checkpointer`

export const SQL_PG_STAT_STATEMENTS_AVAILABLE = `
SELECT EXISTS (
  SELECT 1
  FROM pg_extension
  WHERE extname = $1
) AS statements_available`

export const SQL_TOP_STATEMENTS = `
SELECT
  left(btrim(query), $2) AS statement_text,
  calls::double precision AS calls,
  mean_exec_time AS mean_time_ms,
  total_exec_time AS total_time_ms
FROM pg_stat_statements
WHERE btrim(query) ~* $3
ORDER BY total_exec_time DESC
LIMIT $1`

export const SCHEMA_STATEMENTS = Object.freeze([
  SQL_CREATE_SOURCE_TABLE,
  SQL_CREATE_SAMPLE_TABLE,
  SQL_CREATE_SAMPLE_INDEX,
])
