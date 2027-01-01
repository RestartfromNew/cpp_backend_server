WITH expired_tokens AS (
    SELECT id
    FROM app.refresh_tokens
    WHERE expires_at <= NOW() - INTERVAL '7 days'
    OR revoked_at <= NOW() - INTERVAL '7 days'
ORDER BY id
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
            ),
            deleted AS (
        DELETE FROM app.refresh_tokens AS rt
            USING expired_tokens AS et
        WHERE rt.id = et.id
            RETURNING rt.id
            )
SELECT
    NOW() AS executed_at,
    COUNT(*) AS deleted_count
FROM deleted;
