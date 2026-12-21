-- Consoles linked to a GitHub account in PC5 (POST /v1/linked): the account's name's SHA-256 (in
-- lower case), never the name. GET /v1/linked/<sha256> says whether any console has it, for the
-- check on issues opened on GitHub's site (.github/scripts/linked_check.py). Run once after 0004
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0005_linked_accounts.sql).
CREATE TABLE IF NOT EXISTS linked_accounts (
    console TEXT PRIMARY KEY,
    account TEXT NOT NULL,
    ip TEXT NOT NULL,
    at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS linked_accounts_account ON linked_accounts (account);
CREATE INDEX IF NOT EXISTS linked_accounts_ip ON linked_accounts (ip, at);
