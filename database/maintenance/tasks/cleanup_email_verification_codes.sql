WITH expired AS (
    SELECT id
    FROM app.email_verification_codes
    WHERE expires_at < NOW() - INTERVAL '7 days'
ORDER BY expires_at, id
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
            ),
            deleted AS (
        DELETE FROM app.email_verification_codes AS evc
            USING expired AS e
        WHERE evc.id = e.id
            RETURNING 1
            )
SELECT
    NOW() AS executed_at,
    'email_verification_codes' AS table_name,
    COUNT(*) AS deleted_count
FROM deleted;