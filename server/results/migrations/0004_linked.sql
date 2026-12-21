-- Reports from consoles linked to GitHub (PC5 sends "linked": true): only those may change a game's
-- status beyond "needs testing". Run once after 0003
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0004_linked.sql).
ALTER TABLE reports ADD COLUMN linked INTEGER NOT NULL DEFAULT 0;
