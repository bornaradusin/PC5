-- Detailed logs for wanted entries (auto_issues.py): run once after 0001
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0002_detailed_logs.sql).
ALTER TABLE reports ADD COLUMN detailed INTEGER NOT NULL DEFAULT 0;
ALTER TABLE wanted ADD COLUMN sig TEXT NOT NULL DEFAULT '';
ALTER TABLE wanted ADD COLUMN debug TEXT NOT NULL DEFAULT '';
ALTER TABLE full_logs ADD COLUMN detailed INTEGER NOT NULL DEFAULT 0;
CREATE TABLE IF NOT EXISTS wanted_done (game TEXT NOT NULL, build TEXT NOT NULL, issue INTEGER NOT NULL, at INTEGER NOT NULL,
    PRIMARY KEY (game, build, issue));
CREATE TABLE IF NOT EXISTS confirmed (key TEXT PRIMARY KEY, game TEXT NOT NULL, sig TEXT NOT NULL, words TEXT NOT NULL,
    debug TEXT NOT NULL, issue INTEGER NOT NULL, title TEXT NOT NULL, body TEXT NOT NULL, comment TEXT NOT NULL, at INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS confirmed_consoles (key TEXT NOT NULL, console TEXT NOT NULL, PRIMARY KEY (key, console));
CREATE INDEX IF NOT EXISTS confirmed_consoles_console ON confirmed_consoles (console);
CREATE TABLE IF NOT EXISTS opened_issues (key TEXT PRIMARY KEY, issue INTEGER NOT NULL, at INTEGER NOT NULL);
