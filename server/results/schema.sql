-- PC5's results server's tables (wrangler.toml).

-- Every result a console sent. log: the end of the game's log, kept only for a crash, a failure or
-- a session the player reported, and deleted after 90 days (the nightly job).
CREATE TABLE IF NOT EXISTS reports (
    id INTEGER PRIMARY KEY,
    at INTEGER NOT NULL,            -- when it came (seconds since 1970)
    console TEXT NOT NULL,          -- the console's random id
    ip TEXT NOT NULL,               -- the sender's address, salted and hashed
    game TEXT NOT NULL,             -- the game (index.js's gameKey: its Steam or GOG id, else its program)
    pc5_id TEXT NOT NULL DEFAULT '',  -- PC5's id for it on that console (Report names it so)
    build TEXT NOT NULL,            -- the program's first 4 MiB's SHA-256 and size
    exe TEXT NOT NULL,
    pc5 TEXT NOT NULL,
    firmware TEXT NOT NULL,
    started INTEGER NOT NULL,
    seconds INTEGER NOT NULL,
    level TEXT NOT NULL,            -- none, boots, menu, playable
    ending TEXT NOT NULL,           -- closed, crashed, failed, unknown
    reported INTEGER NOT NULL,      -- the player asked for it to be looked at
    problem TEXT NOT NULL,
    cause TEXT NOT NULL DEFAULT '',  -- PC5's likely cause ("needs store app: ...")
    log_key TEXT NOT NULL DEFAULT '',   -- the log's public link's key (/v1/log/<id>/<key>.log)
    posted INTEGER NOT NULL DEFAULT 0,  -- on the game's issue: its log is kept while the issue is open
    detail TEXT NOT NULL,
    mode TEXT NOT NULL,
    settings TEXT NOT NULL,         -- JSON
    log TEXT,
    exit_code TEXT NOT NULL DEFAULT '',  -- the program's, when it ended with one ("0xc0000005")
    report_kind TEXT NOT NULL DEFAULT '',   -- a player's Report: crash, sound, picture, controls, performance, other
    report_text TEXT NOT NULL DEFAULT '',   -- and their words (500 characters at most)
    signature TEXT NOT NULL DEFAULT '',     -- the crash's signature (auto_issues.py works it out from the log)
    detailed INTEGER NOT NULL DEFAULT 0,    -- run again with more logging for a wanted entry: never counted
    linked INTEGER NOT NULL DEFAULT 0       -- from a console linked to GitHub: may change a game's status
);
CREATE INDEX IF NOT EXISTS reports_console ON reports (console, at);
CREATE INDEX IF NOT EXISTS reports_ip ON reports (ip, at);
CREATE INDEX IF NOT EXISTS reports_game ON reports (game, at);
CREATE UNIQUE INDEX IF NOT EXISTS reports_once ON reports (console, game, started);
CREATE INDEX IF NOT EXISTS reports_pc5_id ON reports (console, pc5_id, at);

-- A game, and its issue on GitHub (one per game).
CREATE TABLE IF NOT EXISTS games (
    id TEXT PRIMARY KEY,
    title TEXT NOT NULL,
    steam_appid INTEGER NOT NULL DEFAULT 0,
    gog_id INTEGER NOT NULL DEFAULT 0,
    product TEXT NOT NULL DEFAULT '',   -- the program's ProductName
    issue INTEGER,                  -- its issue's number, or NULL
    issue_open INTEGER NOT NULL DEFAULT 0,
    updated INTEGER NOT NULL
);

-- A console linked to a GitHub account through an older PC5 (the device flow here): not used any more,
-- emptied by /v1/link/forget.
CREATE TABLE IF NOT EXISTS accounts (
    console TEXT PRIMARY KEY,
    login TEXT NOT NULL,
    at INTEGER NOT NULL
);

-- A console linked to a GitHub account in PC5 (/v1/linked): the account's name's SHA-256 (in lower
-- case), never the name or its token, for the check on issues opened on GitHub's site
-- (linked_check.py). The name is GitHub's answer for the console's token (checked, not taken on trust).
CREATE TABLE IF NOT EXISTS linked_accounts (
    console TEXT PRIMARY KEY,
    account TEXT NOT NULL,          -- SHA-256 of the account's name in lower case, in hex
    ip TEXT NOT NULL,               -- the sender's address, salted and hashed (the hourly limit)
    at INTEGER NOT NULL             -- when the console last said so (once a day while linked)
);
CREATE INDEX IF NOT EXISTS linked_accounts_account ON linked_accounts (account);
CREATE INDEX IF NOT EXISTS linked_accounts_ip ON linked_accounts (ip, at);

-- A link being made: GitHub's device code, until it expires.
CREATE TABLE IF NOT EXISTS links (
    console TEXT PRIMARY KEY,
    device_code TEXT NOT NULL,
    expires INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS bans (
    console TEXT PRIMARY KEY,
    at INTEGER NOT NULL
);

-- A console's comment on a game's issue, once per PC5 version.
CREATE TABLE IF NOT EXISTS comments (
    game TEXT NOT NULL,
    console TEXT NOT NULL,
    pc5 TEXT NOT NULL,
    PRIMARY KEY (game, console, pc5)
);

-- Settings: "github" says who works on GitHub: worker (index.js), action (auto_issues.py) or none.
CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);

-- A game and build whose whole log is wanted for an issue (build '' for any build of it).
CREATE TABLE IF NOT EXISTS wanted (
    game TEXT NOT NULL,
    build TEXT NOT NULL,
    issue INTEGER NOT NULL,
    at INTEGER NOT NULL,
    sig TEXT NOT NULL DEFAULT '',           -- the signature it is wanted for
    debug TEXT NOT NULL DEFAULT '',         -- WINEDEBUG channels to run it with (index.js's DEBUG_CHANNELS)
    PRIMARY KEY (game, build)
);

-- Entries a full log came for: not wanted again for the same issue.
CREATE TABLE IF NOT EXISTS wanted_done (
    game TEXT NOT NULL,
    build TEXT NOT NULL,
    issue INTEGER NOT NULL,
    at INTEGER NOT NULL,
    PRIMARY KEY (game, build, issue)
);

-- Whole logs consoles sent for wanted games, private, until the Action put them on the issue.
CREATE TABLE IF NOT EXISTS full_logs (
    id INTEGER PRIMARY KEY,
    at INTEGER NOT NULL,
    console TEXT NOT NULL,
    game TEXT NOT NULL,
    build TEXT NOT NULL,
    pc5 TEXT NOT NULL,
    issue INTEGER NOT NULL,
    log TEXT NOT NULL,
    taken INTEGER NOT NULL DEFAULT 0,
    detailed INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS full_logs_game ON full_logs (game, build, issue);

-- Confirmed failures (auto_issues.py, each hour) and the consoles they are confirmed on (random ids
-- only): a console linked to GitHub opens or joins the issue as its player (/v1/status).
CREATE TABLE IF NOT EXISTS confirmed (
    key TEXT PRIMARY KEY,                   -- "<game>|<signature>"
    game TEXT NOT NULL,
    sig TEXT NOT NULL,
    words TEXT NOT NULL,
    debug TEXT NOT NULL,
    issue INTEGER NOT NULL,                 -- 0: none yet
    title TEXT NOT NULL,                    -- an issue to open, when there is none
    body TEXT NOT NULL,
    comment TEXT NOT NULL,                  -- the comment that joins the issue there is
    at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS confirmed_consoles (
    key TEXT NOT NULL,
    console TEXT NOT NULL,
    PRIMARY KEY (key, console)
);
CREATE INDEX IF NOT EXISTS confirmed_consoles_console ON confirmed_consoles (console);

-- Issues consoles said they opened (checked on GitHub), until the Action's run sees them.
CREATE TABLE IF NOT EXISTS opened_issues (
    key TEXT PRIMARY KEY,
    issue INTEGER NOT NULL,
    at INTEGER NOT NULL
);

-- PC5 open now (/v1/ping): a console's random id, its version, when it was last seen (90 days).
CREATE TABLE IF NOT EXISTS pings (console TEXT PRIMARY KEY, pc5 TEXT NOT NULL, first_seen INTEGER NOT NULL,
    last_seen INTEGER NOT NULL);
CREATE INDEX IF NOT EXISTS pings_last_seen ON pings (last_seen);
