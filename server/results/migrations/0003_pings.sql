-- PC5 open now (/v1/ping): run once after 0002
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0003_pings.sql).
CREATE TABLE IF NOT EXISTS pings (console TEXT PRIMARY KEY, pc5 TEXT NOT NULL, first_seen INTEGER NOT NULL,
    last_seen INTEGER NOT NULL);
CREATE INDEX IF NOT EXISTS pings_last_seen ON pings (last_seen);
