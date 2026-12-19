-- PC5's automatic issues (.github/scripts/auto_issues.py): run once on a database made before them
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0001_auto_issues.sql).
ALTER TABLE reports ADD COLUMN report_kind TEXT NOT NULL DEFAULT '';
ALTER TABLE reports ADD COLUMN report_text TEXT NOT NULL DEFAULT '';
ALTER TABLE reports ADD COLUMN signature TEXT NOT NULL DEFAULT '';
CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS wanted (game TEXT NOT NULL, build TEXT NOT NULL, issue INTEGER NOT NULL, at INTEGER NOT NULL,
    PRIMARY KEY (game, build));
CREATE TABLE IF NOT EXISTS full_logs (id INTEGER PRIMARY KEY, at INTEGER NOT NULL, console TEXT NOT NULL, game TEXT NOT NULL,
    build TEXT NOT NULL, pc5 TEXT NOT NULL, issue INTEGER NOT NULL, log TEXT NOT NULL, taken INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS full_logs_game ON full_logs (game, build, issue);
