-- POST /v1/linked takes a console's GitHub user token from now on, checked with GitHub, and no
-- longer a bare hash anyone could send: the hashes kept before that weren't checked, so they go.
-- A console linked in an updated PC5 tells the server again within a day (or at once when it links).
-- Run once after 0005, before deploying the worker that checks tokens
-- (npx wrangler d1 execute pc5-results --remote --file migrations/0006_linked_verified.sql).
DELETE FROM linked_accounts;
