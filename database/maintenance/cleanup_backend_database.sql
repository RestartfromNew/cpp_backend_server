-- Stop execution immediately on SQL errors.
\set ON_ERROR_STOP on

-- Set common database maintenance limits.
SET lock_timeout = '3s';
SET statement_timeout = '30s';

\echo '========== Database maintenance started =========='

\echo '[1] Cleaning refresh tokens'
\ir tasks/cleanup_refresh_tokens.sql

\echo '[2] Cleaning obsolete key bundles and revoked devices'
\ir tasks/cleanup_revoked_devices.sql

\echo '[3] Cleaning claimed one-time prekeys'
\ir tasks/cleanup_claimed_prekeys.sql
\echo '[4] Cleaning expired email verification codes'
\ir tasks/cleanup_email_verification_codes.sql

\echo '[5] Cleaning accepted and rejected friend requests'
\ir tasks/cleanup_friend_requests.sql

\echo '[6] Cleaning expired login tickets'
\ir tasks/cleanup_login_tickets.sql

\echo '[7] Cleaning acknowledged message envelopes'
\ir tasks/cleanup_received_envelopes.sql

\echo '========== Database maintenance finished =========='